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
#include <string>

#include "audio.hpp"
#include "game.hpp"
#include "playback.hpp"
#include "render.hpp"
#include "resolve_view.hpp"
#include "seed.hpp"
#include "solver.hpp"
#include "storage.hpp"
#include "tutorial.hpp"

#ifndef APP_VERSION
#define APP_VERSION "dev"  // overridden by the build (see CMakeLists.txt)
#endif

namespace {
constexpr Uint64 kDoubleClickMs = 350;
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

// A lift only hides the source cards. Game stays intact until a legal drop
// or a flight to the foundations completes.
struct Lift {
    enum Phase { Rest, Press, Drag, SnapBack, SendUp } phase = Rest;
    Pile from{};
    int count = 1;
    float px = 0, py = 0;
    float grabDX = 0, grabDY = 0;
    float t = 0;

    bool flying() const { return phase == SnapBack || phase == SendUp; }
    bool raised() const { return phase == Drag || flying(); }
    float duration() const { return phase == SnapBack ? 0.16f : 0.18f; }
};

struct App {
    SDL_Window* window = nullptr;
    SDL_Renderer* sdl = nullptr;
    SDL_Cursor* curArrow = nullptr;
    SDL_Cursor* curHand = nullptr;
    Renderer rr;
    Audio audio;
    Game game;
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

    SeedDialog seedDialog;
    std::optional<Solver> solver;
    std::optional<Playback> playback;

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
    float drawStart = 0, drawEnd = 0;
    int drawFrom = 0;  // first waste index that is animating in

    float nowSec() const { return SDL_GetTicks() / 1000.0f; }

    // Something is moving on its own and needs a frame every vsync.
    bool animating() const {
        return dealing || drawing || lift.flying() ||
               (solver && solver->status() == SolveStatus::Searching) ||
               (playback && !playback->paused()) ||
               (tutOpen ? tutT < 1 : tutT > 0);
    }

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
        layout = playback ? resolve::layout(outW, outH, *playback)
                          : computeLayout(outW, outH, (int)game.waste.size(), solver.has_value());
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
        saveGame(game.serialize());
        gameDirty = false;
    }

    // --- tutorial modal -------------------------------------------------
    void openTutorial() {
        if (!lift.flying()) lift = {};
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
        won = false;
        drawing = false;
        lift = {};
        lastClickTime = 0;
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
        drawStart = nowSec();
        drawFrom = (int)game.waste.size() - n;  // the n newest waste cards animate in
        drawEnd = (n - 1) * kDealStagger + kDealDur;
    }

    Lift hitBoard(float x, float y) const {
        if (game.freecellUnlocked && game.freecell && inRect(x, y, layout.stock))
            return {Lift::Press, {PileKind::FreeCell}, 1, x, y};
        if (!game.waste.empty() && inRect(x, y, wasteTopRect()))
            return {Lift::Press, {PileKind::Waste}, 1, x, y};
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
            return {Lift::Press, {PileKind::Tableau, col}, n - i, x, y};
        }
        return {};
    }

    SDL_FRect liftSource() const {
        if (lift.from.kind == PileKind::Waste) return wasteTopRect();
        if (lift.from.kind == PileKind::FreeCell) return layout.stock;
        int col = lift.from.col;
        return tableauCardRect(layout, col, (int)game.tableau[col].size() - lift.count);
    }

    void resolveDrop() {
        float lx = lift.px - lift.grabDX, ly = lift.py - lift.grabDY;
        float cx = lx + layout.cardW * 0.5f, cy = ly + layout.cardH * 0.5f;

        auto drop = [&](Pile to) { return game.apply({lift.from, to, lift.count}); };
        bool valid = false;
        for (const auto& slot : layout.foundations)
            if (inRect(cx, cy, slot)) valid = drop({PileKind::Foundation});
        if (!valid && inRect(cx, cy, layout.stock)) valid = drop({PileKind::FreeCell});
        for (int col = 0; col < 7 && !valid; ++col)
            if (cx >= layout.tableau[col].x && cx < layout.tableau[col].x + layout.cardW)
                valid = drop({PileKind::Tableau, col});

        if (valid) {
            audio.play(Sfx::Drop);
            lift = {};
            gameDirty = true;
            maybeAutoMove();
            checkWin();
        } else {
            lift.phase = Lift::SnapBack;
        }
    }

    void startFlight(Pile from) {
        lift = {Lift::SendUp, from};
        audio.play(Sfx::Swoosh);
    }

    void maybeAutoMove() {
        if (lift.raised() || dealing || drawing) return;
        if (auto move = game.nextAuto()) startFlight(move->from);
    }

    void checkWin() {
        if (game.won() && !won) {
            won = true;
            stats.wins++;
            audio.play(Sfx::Win);  // victory ditty as the win screen appears
            saveStats(stats);
            clearGame();  // a finished game shouldn't be resumed
            gameDirty = false;
        }
    }

    const Playback* demo() const { return playback ? &*playback : nullptr; }

    void control(resolve::Control button) {
        using resolve::Control;
        if (button == Control::Exit) {
            playback.reset();
            solver.reset();
        } else if (playback) {
            if (button == Control::Toggle) playback->setPaused(!playback->paused());
            if (button == Control::Slower) playback->setSpeed(std::max(0.5f, playback->speed() * 0.5f));
            if (button == Control::Faster) playback->setSpeed(std::min(2.0f, playback->speed() * 2.0f));
        }
    }

    // At deal time all the cards are already in place. In contrast, a draw
    // or a flight may still trigger a whole sequence of foundation moves.
    bool canOpenPanel() const { return !drawing && !lift.raised(); }

    void onPointerDown(float x, float y) {
        if (solver) {
            control(resolve::hit(layout, x, y, demo()));
            return;
        }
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
        if (inRect(x, y, layout.helpBtn)) {
            openTutorial();
            return;
        }
        if (inRect(x, y, layout.redealBtn)) {
            redeal();
            return;
        }
        if (inRect(x, y, layout.restartBtn)) {
            restart();
            return;
        }
        if (inRect(x, y, layout.muteBtn)) {
            setMuted(!stats.muted);
            return;
        }
        if (!canOpenPanel()) return;
        if (inRect(x, y, layout.resolveBtn) || inRect(x, y, layout.seedBtn)) {
            dealing = false;
            lift = {};
            lastClickTime = 0;
            if (gameDirty) persist();
            setHoverCursor(false);
            if (inRect(x, y, layout.resolveBtn)) solver.emplace(game);
            else seedDialog.open(game);
            return;
        }
        if (dealing) return;

        if (!game.stock.empty() && inRect(x, y, layout.stock)) {
            int before = (int)game.stock.size();
            if (game.apply(Move::draw())) {
                audio.play(Sfx::Flip);
                startDrawAnim(before - (int)game.stock.size());
                gameDirty = true;
            }
            return;
        }

        lift = hitBoard(x, y);
    }

    void setHoverCursor(bool hand) {
#ifdef __EMSCRIPTEN__
        EM_ASM({ Module.canvas.style.cursor = $0 ? 'pointer' : 'default'; }, hand);
#else
        if (SDL_Cursor* w = hand ? curHand : curArrow) SDL_SetCursor(w);
#endif
    }

    void onPointerMove(float x, float y) {
        if (solver) {
            setHoverCursor(resolve::hit(layout, x, y, demo()) != resolve::Control::None);
            return;
        }
        if (tutOpen) {  // panel controls, plus the scrim which dismisses
            setHoverCursor(inRect(x, y, layout.tutClose) || inRect(x, y, layout.tutNext) ||
                           (tutPage > 0 && inRect(x, y, layout.tutBack)) ||
                           !inRect(x, y, layout.tutPanel));
            return;
        }
        // Hand cursor over the buttons (or anywhere while the win modal is up).
        bool overBtn = inRect(x, y, layout.redealBtn) || inRect(x, y, layout.restartBtn) ||
                       inRect(x, y, layout.muteBtn) || inRect(x, y, layout.helpBtn) ||
                       (canOpenPanel() && (inRect(x, y, layout.resolveBtn) || inRect(x, y, layout.seedBtn)));
        setHoverCursor(won || (overBtn && !lift.raised()));

        if (lift.phase == Lift::Press && std::hypot(x - lift.px, y - lift.py) > layout.cardW * 0.12f) {
            auto source = liftSource();
            lift.grabDX = lift.px - source.x;
            lift.grabDY = lift.py - source.y;
            lift.phase = Lift::Drag;
            audio.play(Sfx::Pickup);
        }
        if (lift.phase == Lift::Drag) {
            lift.px = x;
            lift.py = y;
            dirty = true;
        }
    }

    void onPointerUp(float x, float y) {
        if (tutOpen || solver) return;
        if (lift.phase == Lift::Drag) {
            lift.px = x;
            lift.py = y;
            resolveDrop();
            return;
        }
        if (lift.phase == Lift::Press) {  // a tap, not a drag
            Uint64 now = SDL_GetTicks();
            bool dbl = lastClickTime && (now - lastClickTime < kDoubleClickMs) &&
                       std::hypot(x - lastClickX, y - lastClickY) < layout.cardW;
            if (dbl) {
                lastClickTime = 0;
                if (lift.count == 1 && game.foundationReady(game.movable(lift.from).front())) {
                    startFlight(lift.from);
                    return;
                }
            } else {
                lastClickTime = now;
                lastClickX = x;
                lastClickY = y;
            }
            lift = {};
        }
    }

    // --- drawing ---
    void draw() {
        rr.clear(rgba(11, 84, 62));
        const Game& board = playback ? playback->board() : game;
        auto hidden = [&](Pile source) {
            return lift.raised() && lift.from == source ? lift.count : resolve::hidden(demo(), source);
        };

        // Foundations (with a faint suit watermark when empty).
        for (int i = 0; i < 4; ++i) {
            if (board.foundation[i] > 0) {
                rr.drawCard(layout.foundations[i], Card{(Suit)i, board.foundation[i]});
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
        int stock = (int)board.stock.size() - hidden({PileKind::Stock});
        if (stock > 0) {
            rr.drawDeck(layout.stock, stock);
        } else if (board.freecellUnlocked) {
            rr.drawSlot(layout.stock, true);
            if (board.freecell && !hidden({PileKind::FreeCell})) rr.drawCard(layout.stock, *board.freecell);
        } else {
            rr.drawSlot(layout.stock);
        }
        // Waste: the entire pile spills rightward (wrapping to a 2nd row) so every
        // card can be read.
        rr.drawSlot(layout.waste);
        const float drawEl = nowSec() - drawStart;
        int waste = (int)board.waste.size() - hidden({PileKind::Waste});
        for (int k = 0; k < waste; ++k) {
            SDL_FRect dst = wasteCardRect(layout, k);
            if (drawing && k >= drawFrom) {
                float reveal = (k - drawFrom) * kDealStagger;
                if (drawEl < reveal) continue;  // still in the stock
                if (drawEl < reveal + kDealDur) {
                    float u = smoothstep((drawEl - reveal) / kDealDur);
                    dst.x = lerp(layout.stock.x, dst.x, u);
                    dst.y = lerp(layout.stock.y, dst.y, u);
                }
            }
            rr.drawCard(dst, board.waste[k]);
        }

        // Tableau (during the deal each card flies in from the stock).
        const float el = nowSec() - dealStart;
        for (int col = 0; col < 7; ++col) {
            int n = (int)board.tableau[col].size() - hidden({PileKind::Tableau, col});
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
                rr.drawCard(slot, board.tableau[col][i]);
            }
        }

        if (solver) {
            resolve::draw(rr, layout, solver->status(), solver->nodes(), demo());
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d wins", stats.wins);
            float ws = layout.uiTextPx;
            rr.drawText(layout.winsAnchor.x - rr.textWidth(ws, buf), layout.winsAnchor.y, ws,
                        rgba(245, 245, 235), buf);
            rr.drawButton(layout.redealBtn, ws, "Re-deal");
            rr.drawButton(layout.restartBtn, ws, "Restart");
            rr.drawButton(layout.resolveBtn, ws, "Resolve", canOpenPanel());
            rr.drawButton(layout.seedBtn, ws, "Seed", canOpenPanel());
            rr.drawButton(layout.helpBtn, ws, "?");
            rr.fillRoundedRect(layout.muteBtn, layout.muteBtn.h * 0.25f, rgba(34, 120, 92));
            rr.drawSpeaker(layout.muteBtn, stats.muted, rgba(240, 248, 244));

            // Faint build version, anchored to the bottom-right corner.
            float vs = layout.uiTextPx * 0.3f;
            rr.drawText(layout.versionAnchor.x - rr.textWidth(vs, APP_VERSION),
                        layout.versionAnchor.y - rr.textHeight(vs), vs, rgba(255, 255, 255, 110), APP_VERSION);
        }

        // Lift (dragged or in-flight cards) on top.
        if (lift.raised()) {
            auto cards = game.movable(lift.from, lift.count);
            SDL_FRect rect{lift.px - lift.grabDX, lift.py - lift.grabDY, layout.cardW, layout.cardH};
            if (lift.flying()) {
                SDL_FRect dst = liftSource();
                if (lift.phase == Lift::SendUp) {
                    rect = dst;
                    dst = layout.foundations[(int)cards.front().suit];
                }
                float u = smoothstep(lift.t / lift.duration());
                rect.x = lerp(rect.x, dst.x, u);
                rect.y = lerp(rect.y, dst.y, u);
            }
            for (auto c : cards) {
                rr.drawCard(rect, c);
                rect.y += layout.fanY;
            }
        }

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
        if (seedDialog.visible()) seedDialog.draw(rr, outW, outH);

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

        if (playback) {
            auto prev = playback->phase();
            playback->tick(dt);
            if (prev == Playback::Phase::Preview && playback->phase() == Playback::Phase::Flight)
                audio.play(playback->move().from.kind == PileKind::Stock ? Sfx::Flip : Sfx::Swoosh);
        } else if (solver) {
            if (solver->status() == SolveStatus::Searching) solver->step(4.0);
            if (solver->status() == SolveStatus::Solved) playback.emplace(game, solver->solution());
        } else {
            tickGame(dt);
        }
        if (dirty) {
            refreshLayout();  // the waste count or the active view may have changed
            draw();
            dirty = false;
        }
        idle = !animating();
    }

    void tickGame(float dt) {
        if (dealing && nowSec() - dealStart > dealEnd) {
            dealing = false;
            maybeAutoMove();  // nothing eligible at deal time, but stay consistent
        }
        if (drawing && nowSec() - drawStart > drawEnd) {
            drawing = false;
            maybeAutoMove();  // a newly drawn top card may now auto-advance
            checkWin();
        }

        if (lift.flying()) {
            lift.t += dt;
            if (lift.t >= lift.duration()) {
                if (lift.phase == Lift::SendUp && game.apply({lift.from, {PileKind::Foundation}}))
                    gameDirty = true;
                lift = {};
                maybeAutoMove();
                checkWin();
            }
        }

        // Persist the game once it settles (no drag/animation/deal in flight).
        if (gameDirty && canOpenPanel() && !dealing && !won) persist();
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
    bool resumed = !saved.empty() && app->game.deserialize(saved) && !app->game.won();
    if (resumed) {
        app->dealing = false;
    } else {
        app->game.dealWinnable();  // fresh, proven-winnable opening
        app->startDealAnim();
        app->persist();  // save the opening deal so a refresh resumes it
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
    if (event->type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_KEY_DOWN && event->key.repeat && event->key.key == SDLK_ESCAPE)
        return SDL_APP_CONTINUE;
    if (app->seedDialog.visible()) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
            if (event->button.button != SDL_BUTTON_LEFT) return SDL_APP_CONTINUE;
            SDL_ConvertEventToRenderCoordinates(app->sdl, event);
            app->refreshLayout();
        } else if (event->type != SDL_EVENT_KEY_DOWN && event->type < SDL_EVENT_USER) {
            return SDL_APP_CONTINUE;
        }
        if (auto seed = app->seedDialog.event(*event, app->outW, app->outH)) {
            app->game.dealSeeded(*seed);
            app->beginNewDeal();
        }
        return SDL_APP_CONTINUE;
    }
    switch (event->type) {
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
            if (app->solver) {
                using resolve::Control;
                switch (event->key.key) {
                    case SDLK_ESCAPE: app->control(Control::Exit); break;
                    case SDLK_SPACE: if (!event->key.repeat) app->control(Control::Toggle); break;
                    case SDLK_LEFT: app->control(Control::Slower); break;
                    case SDLK_RIGHT: app->control(Control::Faster); break;
                }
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
