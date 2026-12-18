#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include "icon_data.h"  // embedded window icon (native only)
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "analysis.hpp"
#include "audio.hpp"
#include "controls.hpp"
#include "game.hpp"
#include "render.hpp"
#include "storage.hpp"
#include "tutorial.hpp"

#ifndef APP_VERSION
#define APP_VERSION "dev"  // overridden by the build (see CMakeLists.txt)
#endif

namespace {
constexpr Uint64 kDoubleClickMs = 350;
constexpr float kDealStagger = 0.035f;  // delay between successive dealt cards
constexpr float kDealDur = 0.16f;        // flight time of one dealt card

float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float lerp(float a, float b, float t) { return a + (b - a) * t; }
bool inRect(float x, float y, const SDL_FRect& r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
}  // namespace

#ifdef __EMSCRIPTEN__
// On the web an idle main loop is paused outright: even a tick that draws
// nothing wakes the page, and the browser's frame pipeline, every vsync. SDL
// still queues input while paused; these listeners resume the loop to handle
// it, and to pick up viewport changes.
static bool webPaused = false;

EM_JS(void, webListenForWake, (), {
    var wake = function() { _webWake(); };
    ['pointerdown', 'pointermove', 'pointerup', 'pointercancel',
     'touchstart', 'touchmove', 'touchend', 'touchcancel', 'keydown', 'keyup', 'wheel']
        .forEach(function(t) { window.addEventListener(t, wake, {capture: true, passive: true}); });
    window.addEventListener('resize', wake);
    // A rotation can move the safe-area insets without changing the size.
    if (window.screen && screen.orientation) screen.orientation.addEventListener('change', wake);
    window.addEventListener('orientationchange', wake);
    document.addEventListener('visibilitychange', wake);
});

extern "C" EMSCRIPTEN_KEEPALIVE void webWake() {
    if (webPaused) {
        webPaused = false;
        emscripten_resume_main_loop();
    }
}
#endif

// Cards visually detached from the board: a drag-in-progress (follows the
// pointer) or a card/run in flight (snap-back, auto-move, forced foundation).
struct Lift {
    bool active = false;
    bool followPointer = false;
    PileKind pile = PileKind::Tableau;
    int col = -1;
    std::vector<Card> cards;  // cards[0] is the grabbed/leading card
    float fanY = 0;
    float grabDX = 0, grabDY = 0;
    float px = 0, py = 0;                  // pointer position while dragging
    float fromX = 0, fromY = 0, toX = 0, toY = 0;  // flight endpoints (leading card)
    float t = 0, dur = 0.18f;

    int hidden(PileKind kind, int index = -1) const {
        return active && kind == pile && index == col ? (int)cards.size() : 0;
    }
};

struct App {
    SDL_Window* window = nullptr;
    SDL_Renderer* sdl = nullptr;
    SDL_Cursor* curArrow = nullptr;
    SDL_Cursor* curHand = nullptr;
    Renderer rr;
    Audio audio;
    Game game;
    History history;
    SeedDialog seeds;

    Controls controls;
    std::optional<Analysis> analysis;
    std::optional<Game> demo;
    size_t nextAction = 0;
    int autoCount = 0;
    bool singleStep = false;
    float wait = 0;

    Game& board() { return demo ? *demo : game; }
    bool playing() const { return controls.mode == Mode::Demo && !controls.paused; }

    Stats stats;
    Layout layout;
    float outW = 0, outH = 0;  // render-target size used for the current layout
    bool vsync = false;        // web only: vsync is requested from the first iterate

    // The board is static between inputs and animations, so frames are drawn
    // only on demand: redrawing an unchanged board every vsync drains batteries.
    bool dirty = true;      // something on screen changed since the last frame
    bool idle = false;      // nothing was animating as of the last tick
    bool blocking = false;  // native only: the loop waits for events between ticks

    Lift lift;
    bool won = false;
    bool gameDirty = false;  // game changed since last save; persisted once settled

    // Tutorial modal: open state, current page, and the eased 0..1 pop-in.
    bool tutOpen = false;
    int tutPage = 0;
    float tutT = 0;
    Uint64 lastTick = 0;

    // Deal animation: cards fly from the stock to their tableau slots, staggered.
    bool dealing = false;
    float dealStart = 0, dealEnd = 0;
    float dealRevealAt[7][7]{};  // [col][row] = seconds after dealStart to begin

    // Draw animation: the newly drawn cards fly from the stock into the waste.
    bool drawing = false;
    float drawElapsed = 0, drawEnd = 0;
    int drawFrom = 0;  // first waste index that is animating in

    float nowSec() const { return SDL_GetTicks() / 1000.0f; }

    // Something is moving on its own and needs a frame every vsync.
    bool animating() const {
        return controls.mode == Mode::Searching || playing() ||
               (!demo && (dealing || drawing || (lift.active && !lift.followPointer))) ||
               (tutOpen ? tutT < 1 : tutT > 0);
    }

    // pending pointer interaction
    bool havePress = false;
    PileKind pressKind = PileKind::Tableau;
    int pressCol = -1;
    int pressIdx = -1;
    float pressX = 0, pressY = 0;
    Uint64 lastClickTime = 0;
    float lastClickX = 0, lastClickY = 0;

    // --- helpers ---
    // On the web the canvas follows the viewport via CSS, but SDL only learns
    // the new drawable size if we resize the window to match. Keep them synced
    // each frame (a resize wakes an idle loop) so the layout adapts to
    // browser/orientation changes.
    void syncWindow() {
#ifdef __EMSCRIPTEN__
        int w = EM_ASM_INT({ return Math.floor(window.innerWidth); });
        int h = EM_ASM_INT({ return Math.floor(window.innerHeight); });
        int ww = 0, wh = 0;
        SDL_GetWindowSize(window, &ww, &wh);
        if (w > 0 && h > 0 && (w != ww || h != wh)) SDL_SetWindowSize(window, w, h);
#endif
    }

    void refreshLayout() {
        int w = 0, h = 0;
        SDL_GetCurrentRenderOutputSize(sdl, &w, &h);
        if (w != outW || h != outH) dirty = true;
        outW = (float)w;
        outH = (float)h;
        int depth = 0;
        for (const auto& pile : board().tableau) depth = std::max(depth, (int)pile.size());
        layout = computeLayout(outW, outH, (int)board().waste.size(), controls.mode != Mode::Play, depth);
    }

    SDL_FRect wasteTopRect() const {
        return wasteCardRect(layout, std::max(0, (int)game.waste.size() - 1));
    }

    void setMuted(bool m) {
        stats.muted = m;
        audio.setMuted(m);
        saveStats(stats);
    }

    void persist() {
        saveGame(history.serialize(game));
        gameDirty = false;
    }

    // --- tutorial modal -------------------------------------------------
    void openTutorial() {
        tutOpen = true;
        tutPage = 0;
    }
    void closeTutorial() {
        if (!tutOpen) return;
        tutOpen = false;
        if (!stats.tutorialSeen) {  // the only writer of the persisted flag
            stats.tutorialSeen = true;
            saveStats(stats);
        }
    }
    void toggleTutorial() {
        if (tutOpen) closeTutorial();
        else openTutorial();
    }

    void redeal() {
        game.dealWinnable();
        beginNewDeal();
    }

    // Replay the current deal from its opening. Saves written before seeds were
    // recorded have no opening to return to, so those fall back to a fresh deal.
    void restart() {
        if (game.hasSeed) game.dealSeeded(game.seed);
        else game.dealWinnable();
        beginNewDeal();
    }

    void beginNewDeal() {
        history.reset(game);
        lastClickTime = 0;
        won = false;
        drawing = false;
        lift = Lift{};
        havePress = false;
        startDealAnim();
        persist();  // save the new deal immediately so a refresh resumes it
    }

    void startDealAnim() {
        audio.play(Sfx::Shuffle);  // every deal (initial + re-deal) gets the shuffle
        dealing = true;
        dealStart = nowSec();
        int k = 0;
        // Reveal in row-major order for a staggered diagonal cascade.
        for (int row = 0; row < 7; ++row)
            for (int col = row; col < 7; ++col) dealRevealAt[col][row] = (k++) * kDealStagger;
        dealEnd = (k - 1) * kDealStagger + kDealDur;
    }

    void startDrawAnim(int n) {
        drawing = true;
        drawElapsed = 0;
        drawFrom = (int)board().waste.size() - n;  // the n newest waste cards animate in
        drawEnd = (n - 1) * kDealStagger + kDealDur;
    }

    // Hit-test the board (not UI). Fills press* and returns true on a grabbable card.
    bool hitBoard(float x, float y) {
        if (game.freecellUnlocked && game.freecell && inRect(x, y, layout.stock)) {
            pressKind = PileKind::FreeCell;
            pressCol = -1;
            pressIdx = 0;
            return true;
        }
        if (!game.waste.empty() && inRect(x, y, wasteTopRect())) {
            pressKind = PileKind::Waste;
            pressCol = -1;
            pressIdx = (int)game.waste.size() - 1;
            return true;
        }
        for (int col = 0; col < 7; ++col) {
            const SDL_FRect& rc = layout.tableau[col];
            int n = (int)game.tableau[col].size();
            if (n == 0) continue;
            if (x < rc.x || x >= rc.x + layout.cardW) continue;
            float lastBottom = rc.y + (n - 1) * layout.fanY + layout.cardH;
            if (y < rc.y || y > lastBottom) continue;
            int i = (int)std::floor((y - rc.y) / layout.fanY);
            i = std::clamp(i, 0, n - 1);
            if (!game.grabbable(col, i)) continue;
            pressKind = PileKind::Tableau;
            pressCol = col;
            pressIdx = i;
            return true;
        }
        return false;
    }

    void beginDrag() {
        SDL_FRect cardRect;
        if (pressKind == PileKind::Tableau) {
            if (!game.grabbable(pressCol, pressIdx)) return;
            cardRect = tableauCardRect(layout, pressCol, pressIdx);
            auto& pile = game.tableau[pressCol];
            lift.cards.assign(pile.begin() + pressIdx, pile.end());
            lift.fanY = layout.fanY;
        } else if (pressKind == PileKind::Waste) {
            cardRect = wasteTopRect();
            lift.cards = {game.waste.back()};
            lift.fanY = 0;
        } else {  // FreeCell
            cardRect = layout.stock;
            lift.cards = {*game.freecell};
            lift.fanY = 0;
        }
        lift.active = true;
        lift.followPointer = true;
        lift.pile = pressKind;
        lift.fromX = cardRect.x;
        lift.fromY = cardRect.y;
        lift.col = pressCol;
        lift.grabDX = pressX - cardRect.x;
        lift.grabDY = pressY - cardRect.y;
        lift.px = pressX;
        lift.py = pressY;
        audio.play(Sfx::Pickup);
    }

    // The engine commits a move once. Rendering hides the arrival cards until
    // they land, so a drag or a flight never leaves a half-mutated position.
    enum class Motion { Drop, Flight, Automatic };

    bool perform(Action action, Motion motion) {
        Game& g = board();
        int oldWaste = (int)g.waste.size();
        Lift flight;
        if (motion != Motion::Drop && action.from != PileKind::Stock) {
            SDL_FRect from;
            if (action.from == PileKind::Tableau) {
                const auto& pile = g.tableau[action.col];
                from = tableauCardRect(layout, action.col, (int)pile.size() - action.count);
                flight.cards.assign(pile.end() - action.count, pile.end());
                flight.fanY = layout.fanY;
            } else if (action.from == PileKind::Waste) {
                from = wasteCardRect(layout, oldWaste - 1);
                flight.cards = {g.waste.back()};
            } else {
                from = layout.stock;
                flight.cards = {*g.freecell};
            }
            flight.fromX = from.x;
            flight.fromY = from.y;
        }

        bool automatic = motion == Motion::Automatic;
        if (!g.apply(action)) return false;
        if (!demo) {
            if (!automatic) history.record(action);
            gameDirty = true;
        }

        if (action.from == PileKind::Stock) {
            audio.play(Sfx::Flip);
            startDrawAnim((int)g.waste.size() - oldWaste);
        } else if (motion == Motion::Drop) {
            lift = Lift{};
            audio.play(Sfx::Drop);
            finishMotion();
        } else {
            flight.active = true;
            flight.pile = action.to;
            flight.col = action.dest;
            SDL_FRect to = layout.stock;
            if (action.to == PileKind::Tableau) {
                int row = (int)g.tableau[action.dest].size() - action.count;
                to = tableauCardRect(layout, action.dest, row);
            } else if (action.to == PileKind::Foundation) {
                flight.col = (int)flight.cards.front().suit;
                to = layout.foundations[flight.col];
            }
            flight.toX = to.x;
            flight.toY = to.y;
            lift = std::move(flight);
            audio.play(Sfx::Swoosh);
        }
        return true;
    }

    void resolveDrop() {
        float cx = lift.px - lift.grabDX + layout.cardW * 0.5f;
        float cy = lift.py - lift.grabDY + layout.cardH * 0.5f;
        Action action{lift.pile, lift.col, (int)lift.cards.size(), PileKind::Tableau, -1};
        if (inRect(cx, cy, layout.stock)) {
            action.to = PileKind::FreeCell;
        }
        for (auto r : layout.foundations)
            if (inRect(cx, cy, r)) action.to = PileKind::Foundation;

        if (action.to != PileKind::Tableau && perform(action, Motion::Drop)) return;
        action.to = PileKind::Tableau;
        for (int col = 0; col < 7; ++col) {
            auto r = layout.tableau[col];
            if (cx >= r.x && cx < r.x + layout.cardW) {
                action.dest = col;
                if (perform(action, Motion::Drop)) return;
            }
        }

        lift.followPointer = false;
        lift.toX = lift.fromX;
        lift.toY = lift.fromY;
        lift.fromX = lift.px - lift.grabDX;
        lift.fromY = lift.py - lift.grabDY;
        lift.t = 0;
        lift.dur = 0.16f;
    }

    void tryForce() {
        if (pressKind == PileKind::Tableau && pressIdx != (int)game.tableau[pressCol].size() - 1)
            return;
        perform({pressKind, pressCol, 1, PileKind::Foundation, -1}, Motion::Flight);
    }

    void finishMotion() {
        Game& g = board();
        if (auto mv = g.findAutoMove()) {
            Action automatic{mv->kind, mv->col, 1, PileKind::Foundation, -1};
            if (demo)
                controls.detail = "Auto " + std::to_string(++autoCount) + "  " +
                                  describeAction(g, automatic);
            perform(automatic, Motion::Automatic);
        } else if (demo) {
            if (g.won()) {
                controls.mode = Mode::Finished;
                controls.title = "Solution complete";
                controls.detail = std::to_string(nextAction) +
                                  " decisions. Your game and win count are unchanged.";
            } else if (singleStep) {
                controls.paused = true;
            }
            wait = 0.55f;
        } else if (g.won() && !won) {
            won = true;
            stats.wins++;
            audio.play(Sfx::Win);
            saveStats(stats);
            clearGame();
            gameDirty = false;
        }
    }

    void finishSearch() {
        controls.detail = analysis->message();
        if (analysis->path().empty()) {
            controls.mode = Mode::Finished;
            controls.title = analysis->outcome() == Outcome::Undetermined
                ? "Search inconclusive" : "No winning continuation";
            return;
        }
        demo = analysis->start();
        nextAction = 0;
        controls.mode = Mode::Review;
        controls.canTakeOver = true;
        auto mistake = analysis->mistake();
        controls.title = mistake
            ? "Recorded decision " + std::to_string(*mistake + 1) + ": try another way"
            : "Winning continuation";
    }

    void leaveResolve(bool takeOver) {
        if (takeOver) {
            // A move commits before its animation. Finish just that decision,
            // including the rest of the automatic chain, before handing over.
            game = std::move(*demo);
            game.settle();
            history.truncate(analysis->prefix());
            for (size_t i = 0; i < nextAction; ++i) history.record(analysis->path()[i]);
            persist();
        }
        analysis.reset();
        demo.reset();
        controls = Controls{};
        lift = Lift{};
        drawing = false;
    }

    void handleControl(Control c) {
        switch (c) {
            case Control::Restart: restart(); break;
            case Control::Redeal: redeal(); break;
            case Control::Help: openTutorial(); break;
            case Control::Mute: setMuted(!stats.muted); break;
            case Control::Seed:
            case Control::Resolve:
                if (drawing || lift.active) break;
                dealing = false;
                havePress = false;
                lastClickTime = 0;
                if (gameDirty) persist();
                if (c == Control::Seed) seeds.open(window, game);
                else controls.mode = Mode::Choose;
                break;
            case Control::Clear:
            case Control::Short:
                analysis.emplace(game, history, c == Control::Clear ? Style::Clear : Style::Short,
                                 2000000);
                controls.mode = Mode::Searching;
                controls.title = "Searching...";
                controls.detail = "Checking possible moves and verifying the solution.";
                break;
            case Control::PlayPause:
            case Control::Step:
                if (controls.mode != Mode::Review && controls.mode != Mode::Demo) break;
                controls.mode = Mode::Demo;
                singleStep = c == Control::Step;
                controls.paused = !singleStep && !controls.paused;
                if (singleStep || !nextAction) wait = 0;
                break;
            case Control::Speed:
                controls.speed = controls.speed == 4 ? 0.5f : controls.speed * 2;
                break;
            case Control::TakeOver:
                if (!controls.canTakeOver) break;
                if (controls.mode == Mode::ConfirmTakeOver) {
                    leaveResolve(true);
                } else {
                    controls.paused = true;
                    controls.mode = Mode::ConfirmTakeOver;
                }
                break;
            case Control::Exit:
                if (controls.mode == Mode::ConfirmTakeOver)
                    controls.mode = nextAction ? Mode::Demo : Mode::Review;
                else
                    leaveResolve(false);
                break;
            case Control::None: break;
        }
    }

    void playNext() {
        Action action = analysis->path()[nextAction];
        autoCount = 0;
        std::string number = std::to_string(nextAction + 1) + "/" +
                             std::to_string(analysis->path().size());
        controls.title = number + "  " + describeAction(*demo, action);
        controls.detail.clear();
        if (!perform(action, Motion::Flight)) {
            controls.mode = Mode::Finished;
            controls.title = "Playback stopped";
            controls.detail = "The move could not be applied. Your game is unchanged.";
            return;
        }
        ++nextAction;
        controls.canTakeOver = nextAction < analysis->path().size();
    }

    void onPointerDown(float x, float y) {
        if (tutOpen) {  // topmost modal: it swallows every click
            if (inRect(x, y, layout.tutClose)) {
                closeTutorial();
            } else if (tutPage > 0 && inRect(x, y, layout.tutBack)) {
                --tutPage;
            } else if (inRect(x, y, layout.tutNext)) {
                if (tutPage + 1 < tutorial::pageCount()) ++tutPage;
                else closeTutorial();
            } else if (inRect(x, y, layout.helpBtn) || !inRect(x, y, layout.tutPanel)) {
                closeTutorial();  // the ? button toggles; the scrim just dismisses
            }
            return;
        }
        if (won) {  // win overlay is a full-screen modal: tap anywhere to play again
            redeal();
            return;
        }
        Control control = hitControl(layout, controls, x, y);
        if (control != Control::None) {
            handleControl(control);
            return;
        }
        if (controls.mode != Mode::Play || dealing || drawing || lift.active) return;

        if (!game.stock.empty() && inRect(x, y, layout.stock)) {
            perform({PileKind::Stock, -1, 0, PileKind::Waste, -1}, Motion::Flight);
            return;
        }

        pressX = x;
        pressY = y;
        havePress = hitBoard(x, y);
    }

    void setHoverCursor(bool hand) {
#ifdef __EMSCRIPTEN__
        EM_ASM({ Module.canvas.style.cursor = $0 ? 'pointer' : 'default'; }, hand);
#else
        if (SDL_Cursor* w = hand ? curHand : curArrow) SDL_SetCursor(w);
#endif
    }

    void onPointerMove(float x, float y) {
        if (tutOpen) {  // panel controls, plus the scrim which dismisses
            setHoverCursor(inRect(x, y, layout.tutClose) || inRect(x, y, layout.tutNext) ||
                           (tutPage > 0 && inRect(x, y, layout.tutBack)) ||
                           !inRect(x, y, layout.tutPanel));
            return;
        }
        // Hand cursor over the buttons (or anywhere while the win modal is up).
        bool overBtn = hitControl(layout, controls, x, y) != Control::None;
        setHoverCursor(won || (overBtn && (!lift.active || demo)));
        if (controls.mode != Mode::Play) return;

        if (lift.active && lift.followPointer) {
            lift.px = x;
            lift.py = y;
            dirty = true;
            return;
        }
        if (havePress && !lift.active) {
            float d = std::hypot(x - pressX, y - pressY);
            if (d > layout.cardW * 0.12f) {
                beginDrag();
                dirty = true;
            }
        }
    }

    void onPointerUp(float x, float y) {
        if (tutOpen || controls.mode != Mode::Play) {
            havePress = false;
            return;
        }
        if (lift.active && lift.followPointer) {
            resolveDrop();
            havePress = false;
            return;
        }
        if (havePress) {  // a tap, not a drag
            Uint64 now = SDL_GetTicks();
            bool dbl = (now - lastClickTime < kDoubleClickMs) &&
                       std::hypot(x - lastClickX, y - lastClickY) < layout.cardW;
            if (dbl) {
                tryForce();
                lastClickTime = 0;
            } else {
                lastClickTime = now;
                lastClickX = x;
                lastClickY = y;
            }
        }
        havePress = false;
    }

    // --- drawing ---
    void draw() {
        const Game& view = board();
        rr.clear(rgba(11, 84, 62));

        // Foundations (with a faint suit watermark when empty).
        for (int i = 0; i < 4; ++i) {
            int rank = view.foundation[i] - lift.hidden(PileKind::Foundation, i);
            if (rank > 0) {
                rr.drawCard(layout.foundations[i], Card{(Suit)i, rank});
            } else {
                // Distinct dark panel (not the table green) with a muted suit mark.
                // The mark is opaque: a translucent suit would double-blend where
                // its sub-shapes (circles/stem) overlap and reveal internal seams.
                SDL_FRect f = layout.foundations[i];
                rr.fillRoundedRect(f, f.w * 0.12f, rgba(22, 48, 40));
                rr.drawSuit((Suit)i, f.x + f.w * 0.5f, f.y + f.h * 0.5f, f.h * 0.24f,
                            rgba(79, 99, 91));
            }
        }

        // Stock (with thickness for draws left) / waste / free cell.
        if (!view.stock.empty()) {
            rr.drawDeck(layout.stock, (int)view.stock.size());
        } else if (view.freecellUnlocked) {
            rr.drawSlot(layout.stock, true);
            if (view.freecell && !lift.hidden(PileKind::FreeCell)) rr.drawCard(layout.stock, *view.freecell);
        } else {
            rr.drawSlot(layout.stock);
        }
        // Waste: the entire pile spills rightward (wrapping to a 2nd row) so every
        // card can be read.
        rr.drawSlot(layout.waste);
        int wasteCount = (int)view.waste.size() - lift.hidden(PileKind::Waste);
        for (int k = 0; k < wasteCount; ++k) {
            SDL_FRect dst = wasteCardRect(layout, k);
            if (drawing && k >= drawFrom) {
                float reveal = (k - drawFrom) * kDealStagger;
                if (drawElapsed < reveal) continue;  // still in the stock
                if (drawElapsed < reveal + kDealDur) {
                    float u = smoothstep((drawElapsed - reveal) / kDealDur);
                    dst.x = lerp(layout.stock.x, dst.x, u);
                    dst.y = lerp(layout.stock.y, dst.y, u);
                }
            }
            rr.drawCard(dst, view.waste[k]);
        }

        // Tableau (during the deal each card flies in from the stock).
        const float el = nowSec() - dealStart;
        for (int col = 0; col < 7; ++col) {
            int n = (int)view.tableau[col].size() - lift.hidden(PileKind::Tableau, col);
            if (n == 0) rr.drawSlot(layout.tableau[col]);
            for (int i = 0; i < n; ++i) {
                SDL_FRect slot = tableauCardRect(layout, col, i);
                if (dealing && i <= col) {
                    float reveal = dealRevealAt[col][i];
                    if (el < reveal) continue;  // not dealt yet
                    if (el < reveal + kDealDur) {
                        float u = smoothstep((el - reveal) / kDealDur);
                        slot.x = lerp(layout.stock.x, slot.x, u);
                        slot.y = lerp(layout.stock.y, slot.y, u);
                    }
                }
                rr.drawCard(slot, view.tableau[col][i]);
            }
        }

        // Faint build version, anchored to the bottom-right corner.
        float vs = layout.uiTextPx * 0.3f;
        rr.drawText(layout.versionAnchor.x - rr.textWidth(vs, APP_VERSION),
                    layout.versionAnchor.y - rr.textHeight(vs), vs, rgba(255, 255, 255, 110), APP_VERSION);

        // Lift (dragged or in-flight cards) on top.
        if (lift.active) {
            float bx, by;
            if (lift.followPointer) {
                bx = lift.px - lift.grabDX;
                by = lift.py - lift.grabDY;
            } else {
                float u = smoothstep(lift.t / lift.dur);
                bx = lerp(lift.fromX, lift.toX, u);
                by = lerp(lift.fromY, lift.toY, u);
            }
            for (size_t k = 0; k < lift.cards.size(); ++k)
                rr.drawCard(SDL_FRect{bx, by + k * lift.fanY, layout.cardW, layout.cardH}, lift.cards[k]);
        }

        drawControls(rr, layout, view, controls, stats.wins, stats.muted);
        if (seeds.active()) seeds.draw(rr, layout);

        // Win overlay.
        if (won) {
            float w = outW, h = outH;
            rr.fillRect(SDL_FRect{0, 0, w, h}, rgba(0, 0, 0, 150));
            float s = std::max(24.0f, layout.cardH * 0.42f);
            const char* msg = "You win!";
            rr.drawText((w - rr.textWidth(s, msg)) * 0.5f, h * 0.5f - rr.textHeight(s),
                        s, rgba(255, 230, 130), msg);
            const char* sub = "Tap to play again";
            float s2 = std::max(12.0f, layout.cardH * 0.20f);
            rr.drawText((w - rr.textWidth(s2, sub)) * 0.5f, h * 0.5f + rr.textHeight(s) * 0.6f,
                        s2, rgba(230, 230, 230), sub);
        }

        // Tutorial on top of everything, scrim sized to the full canvas like the win
        // overlay so it covers the safe-area margins too.
        if (tutT > 0.001f)
            tutorial::draw(rr, layout, outW, outH, tutPage, smoothstep(tutT));

        SDL_RenderPresent(sdl);
    }

    void tick() {
        Uint64 now = SDL_GetTicks();
        // After an idle stretch (natively, possibly a long block on events), an
        // animation starts from where it was rather than leaping ahead.
        float dt = idle ? 0.0f : (now - lastTick) / 1000.0f;
        lastTick = now;
        if (dt > 0.1f) dt = 0.1f;

        // Checked before stepping, so an animation's final frame is drawn too.
        if (animating()) dirty = true;

        // Tutorial pop-in/out. Input gates on tutOpen so dismissal is instant; drawing
        // gates on tutT so the close-out still animates.
        const float tutStep = dt / 0.14f;
        tutT = std::clamp(tutT + (tutOpen ? tutStep : -tutStep), 0.0f, 1.0f);

        if (controls.mode == Mode::Searching && analysis->step(3)) finishSearch();
        if (playing() && !drawing && !lift.active) {
            wait -= dt * controls.speed;
            if (wait <= 0) playNext();
        }

        // All flights, including draws and automatic moves, share the same
        // pausable clock. Normal play keeps the original animation speed.
        float motionDt = demo ? (playing() ? dt * controls.speed * 0.35f : 0) : dt;
        if (dealing && nowSec() - dealStart > dealEnd) {
            dealing = false;
            finishMotion();
        } else if (drawing) {
            drawElapsed += motionDt;
            if (drawElapsed >= drawEnd) {
                drawing = false;
                finishMotion();
            }
        } else if (lift.active && !lift.followPointer) {
            lift.t += motionDt;
            if (lift.t >= lift.dur) {
                lift = Lift{};
                finishMotion();
            }
        }

        // Persist the game once it settles (no drag/animation/deal in flight).
        if (gameDirty && !demo && !lift.active && !dealing && !drawing && !won) {
            persist();
        }
        if (dirty) {
            refreshLayout();  // completions above (e.g. a snap-back) may change the waste count
            draw();
            dirty = false;
        }
        idle = !animating();
    }
};

// --- SDL callback entry points ---
SDL_AppResult SDL_AppInit(void** appstate, int, char**) {
#ifndef __EMSCRIPTEN__
    // SDL's SIGINT/SIGTERM handlers only flag a quit for the next event pump,
    // which never comes while an idle loop is blocked waiting (macOS). Keep
    // the default action instead: SDL_AppQuit merely frees resources.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    App* app = new App();
    *appstate = app;

    if (!SDL_CreateWindowAndRenderer("Sawayama Solitaire", 1000, 720,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                     &app->window, &app->sdl)) {
        SDL_Log("CreateWindowAndRenderer: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
#ifndef __EMSCRIPTEN__
    SDL_SetRenderVSync(app->sdl, 1);  // on the web this waits for SDL_AppIterate
    if (SDL_Surface* ic = SDL_CreateSurfaceFrom(kIconW, kIconH, SDL_PIXELFORMAT_RGBA32,
                                                (void*)kIconRGBA, kIconW * 4)) {
        SDL_SetWindowIcon(app->window, ic);
        SDL_DestroySurface(ic);
    }
#endif
    app->rr.init(app->sdl);
    app->curArrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    app->curHand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    app->audio.init();
    app->stats = loadStats();
    app->audio.setMuted(app->stats.muted);
    app->lastTick = SDL_GetTicks();
    app->syncWindow();
#ifdef __EMSCRIPTEN__
    webListenForWake();
#endif
    // Resume a saved in-progress game if there is one; otherwise deal a fresh
    // game with the opening cascade.
    std::string saved = loadGame();
    bool resumed = !saved.empty() && app->history.deserialize(saved, app->game) && !app->game.won();
    if (resumed) {
        app->dealing = false;
    } else {
        app->game.dealWinnable();  // fresh, proven-winnable opening
        app->beginNewDeal();
    }
    app->refreshLayout();
    // Teach the rules on a genuinely first launch only: flag unset and no history,
    // so a player whose stored flag was lost isn't taught all over again.
    if (!app->stats.tutorialSeen && app->stats.wins == 0 && !resumed) app->openTutorial();
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    App* app = static_cast<App*>(appstate);
    // Any event may change what's on screen (input, window and render-target
    // events alike) except the continuous streams below. Pointer motion
    // matters only while dragging, which onPointerMove handles; the rest the
    // game ignores (pen input arrives again as mouse events).
    switch (event->type) {
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_PEN_MOTION:
        case SDL_EVENT_PEN_AXIS:
        case SDL_EVENT_PINCH_BEGIN:
        case SDL_EVENT_PINCH_UPDATE:
        case SDL_EVENT_PINCH_END:
            break;
        default:
            app->dirty = true;
    }
    if (app->seeds.active() && event->type != SDL_EVENT_QUIT) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            SDL_ConvertEventToRenderCoordinates(app->sdl, event);
            app->refreshLayout();
        }
        if (auto seed = app->seeds.handle(app->window, *event, app->layout)) {
            app->game.dealSeeded(*seed);
            app->beginNewDeal();
        }
        return SDL_APP_CONTINUE;
    }
    switch (event->type) {
        case SDL_EVENT_QUIT:
            return SDL_APP_SUCCESS;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event->button.button == SDL_BUTTON_LEFT) {
                SDL_ConvertEventToRenderCoordinates(app->sdl, event);
                app->refreshLayout();
                app->onPointerDown(event->button.x, event->button.y);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event->button.button == SDL_BUTTON_LEFT) {
                SDL_ConvertEventToRenderCoordinates(app->sdl, event);
                app->onPointerUp(event->button.x, event->button.y);
            }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            SDL_ConvertEventToRenderCoordinates(app->sdl, event);
            app->onPointerMove(event->motion.x, event->motion.y);
            break;
        case SDL_EVENT_KEY_DOWN:
            if (app->controls.mode != Mode::Play) {
                if (event->key.repeat) break;
                if (event->key.key == SDLK_ESCAPE) app->handleControl(Control::Exit);
                if (event->key.key == SDLK_SPACE) app->handleControl(Control::PlayPause);
                if (event->key.key == SDLK_RIGHT) app->handleControl(Control::Step);
                break;
            }
            if (event->key.key == SDLK_H || event->key.key == SDLK_SLASH ||
                event->key.key == SDLK_QUESTION) {
                app->toggleTutorial();
            } else if (event->key.key == SDLK_ESCAPE) {
                // Escape still quits, except while the tutorial modal is up.
                if (app->tutOpen) app->closeTutorial();
                else return SDL_APP_SUCCESS;
            } else if (app->tutOpen) {
                // Board keys are inert behind the modal; the arrows page instead.
                if (event->key.key == SDLK_LEFT && app->tutPage > 0) --app->tutPage;
                else if (event->key.key == SDLK_RIGHT &&
                         app->tutPage + 1 < tutorial::pageCount()) ++app->tutPage;
            } else if (event->key.key == SDLK_R) {
                app->redeal();
            } else if (event->key.key == SDLK_S) {
                app->restart();
            } else if (event->key.key == SDLK_M) {
                app->setMuted(!app->stats.muted);
            }
            break;
        default:
            break;
    }
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    App* app = static_cast<App*>(appstate);
#ifdef __EMSCRIPTEN__
    // On the web, vsync means driving the loop from requestAnimationFrame,
    // which SDL can only set up and confirm once the loop is running. Asked
    // from SDL_AppInit, the check fails and SDL falls back to simulated vsync,
    // busy-waiting out the rest of every frame on the main thread. Never
    // asked, the loop runs unthrottled on setTimeout(0).
    if (!app->vsync) app->vsync = SDL_SetRenderVSync(app->sdl, 1);
#endif
    app->syncWindow();
    app->refreshLayout();
    app->tick();
    // Idle (nothing animating, latest state on screen): stop ticking until
    // something happens.
#ifdef __EMSCRIPTEN__
    if (app->idle) {
        webPaused = true;
        emscripten_pause_main_loop();
    }
#else
    // Natively, with nothing presented there's no vsync to wait on, so an idle
    // loop would spin: block on events instead.
    if (app->idle != app->blocking) {
        app->blocking = app->idle;
        SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, app->blocking ? "waitevent" : "0");
    }
#endif
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult) {
    App* app = static_cast<App*>(appstate);
    if (app) {
        app->audio.shutdown();
        app->rr.shutdown();  // free the font atlas before destroying the renderer
        if (app->curArrow) SDL_DestroyCursor(app->curArrow);
        if (app->curHand) SDL_DestroyCursor(app->curHand);
        if (app->sdl) SDL_DestroyRenderer(app->sdl);
        if (app->window) SDL_DestroyWindow(app->window);
        delete app;
    }
}
