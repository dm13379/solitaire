// Adaptive layout + asset-free procedural drawing (rounded-rect cards, geometric
// suit pips, SDL debug-font text). The scene is composed by main.cpp from these
// primitives so this file stays free of interaction state.
#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>
#include <vector>

#include "game.hpp"

inline constexpr float kDealStagger = 0.035f;  // delay between successive dealt cards
inline constexpr float kDealDur = 0.16f;       // flight time of one dealt card

inline float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline bool inRect(float x, float y, const SDL_FRect& r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

struct Layout {
    bool vertical = false;
    float cardW = 0, cardH = 0;
    float fanY = 0;      // vertical offset between fanned tableau cards
    float wasteFan = 0;  // horizontal offset between fanned waste cards

    SDL_FRect stock{};       // doubles as the free-cell slot once unlocked
    SDL_FRect waste{};       // origin (card 0) of the waste fan
    int wastePerRow = 1;     // cards per row before wrapping
    float wasteRowStep = 0;  // vertical offset between wrapped waste rows
    SDL_FRect foundations[4]{};
    SDL_FRect tableau[7]{};  // top-card rect of each column

    SDL_FRect redealBtn{};
    SDL_FRect restartBtn{};  // replays the current deal from its opening
    SDL_FRect resolveBtn{};
    SDL_FRect seedBtn{};
    SDL_FRect resolvePanel{};  // occupies the controls' space while watching
    SDL_FRect muteBtn{};
    SDL_FRect helpBtn{};  // "?" square, same size as muteBtn: opens the tutorial

    // Tutorial overlay: a centred modal, laid out independently of the board.
    SDL_FRect tutPanel{};
    SDL_FRect tutTitle{};    // band the page title shrinks to fit
    SDL_FRect tutDiagram{};  // card diagram area (painted with the table green)
    SDL_FRect tutText{};     // wrapped body copy
    SDL_FRect tutDots{};     // page dots, centred in this band
    SDL_FRect tutBack{};
    SDL_FRect tutNext{};     // reads "Play" on the last page
    SDL_FRect tutClose{};    // "X" square, top-right inside the panel
    float tutTextPx = 14.0f;  // body text size before the fit-to-box shrink
    SDL_FRect winsAnchor{};     // top-right point for the wins text (w=h=0)
    SDL_FRect versionAnchor{};  // bottom-right point for the faint version text
    float uiTextPx = 16.0f;     // UI text pixel height
};

Layout computeLayout(float w, float h, int wasteCount, bool resolving = false, int tallest = 7);

// Rect of the card at depth `i` (0 = bottom) in tableau column `col`.
SDL_FRect tableauCardRect(const Layout& L, int col, int i);

// Rect of waste card `k` (0 = first drawn), accounting for rightward fan + wrap.
SDL_FRect wasteCardRect(const Layout& L, int k);

inline SDL_FColor rgba(int r, int g, int b, int a = 255) {
    return SDL_FColor{r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}

const char* rankString(int rank);

class GlyphFont;  // antialiased TrueType font, defined in render.cpp

class Renderer {
public:
    bool init(SDL_Renderer* r);
    void shutdown();  // free the font atlas before the SDL renderer is destroyed

    void clear(SDL_FColor c);
    void fillRect(SDL_FRect rc, SDL_FColor c);
    void fillRoundedRect(SDL_FRect rc, float radius, SDL_FColor c);

    void drawCard(SDL_FRect rc, Card card, bool highlight = false);
    void drawCardBack(SDL_FRect rc);
    void drawDeck(SDL_FRect rc, int cardsLeft);  // card back with a thickness proportional to draws left
    void drawSlot(SDL_FRect rc, bool freecell = false);
    void drawSuit(Suit s, float cx, float cy, float size);
    void drawSuit(Suit s, float cx, float cy, float size, SDL_FColor color);

    // Text. `px` is the cap/line pixel height; glyphs are antialiased and smooth
    // at any size. (x, y) is the top-left of the text box.
    void drawText(float x, float y, float px, SDL_FColor c, const char* str);
    float textWidth(float px, const char* str) const;
    float textHeight(float px) const;

    // Greedy word wrap into a column `maxW` wide. Splits on spaces only; a single
    // word wider than the column gets its own (overlong) line rather than being cut.
    std::vector<std::string> wrapText(float px, float maxW, const char* str) const;

    void drawSpeaker(SDL_FRect rc, bool muted, SDL_FColor c);
    void drawButton(const SDL_FRect& rc, float px, const char* label, bool enabled = true);

    SDL_Renderer* sdl() const { return r_; }

private:
    void drawCircle(float cx, float cy, float radius, SDL_FColor c);
    void fillConvex(const SDL_FPoint* pts, int n, SDL_FColor c);

    GlyphFont* font_ = nullptr;
    SDL_Renderer* r_ = nullptr;
};
