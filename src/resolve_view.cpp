#include "resolve_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>

namespace resolve {
namespace {

using Phase = Playback::Phase;

bool playingOrPaused(const Playback* p) {
    return p && p->phase() != Phase::Finished && p->phase() != Phase::Invalid;
}

int drawCount(const Playback& p) {
    return (int)(p.after().waste.size() - p.before().waste.size());
}

struct Controls {
    SDL_FRect play, slower, speed, faster, exit;
};

Controls controls(SDL_FRect panel, bool playable) {
    const float pad = panel.h * 0.06f;
    const float x = panel.x + pad, y = panel.y + panel.h * 0.49f;
    const float w = panel.w - 2 * pad, h = panel.h * 0.27f;
    Controls c{};
    if (!playable) {
        c.exit = {x + w * 0.28f, y, w * 0.44f, h};
        return c;
    }
    const float gap = pad * 0.64f;
    const float side = std::min(h, w * 0.14f);
    const float btnW = (w * 0.83f - 2 * side - 4 * gap) * 0.5f;
    c.play = {x, y, btnW, h};
    c.slower = {x + btnW + gap, y, side, h};
    c.speed = {c.slower.x + side + gap, y, w * 0.17f, h};
    c.faster = {x + w - btnW - gap - side, y, side, h};
    c.exit = {x + w - btnW, y, btnW, h};
    return c;
}

SDL_FColor sourceColor() { return rgba(255, 230, 130); }
SDL_FColor targetColor() { return rgba(126, 250, 203); }

// Mark just the corners, leaving the receiving card's rank and suit visible.
void mark(Renderer& rr, SDL_FRect rc, SDL_FColor color) {
    float stroke = std::max(2.0f, rc.w * 0.045f);
    float length = rc.w * 0.24f;
    for (float x : {rc.x - stroke, rc.x + rc.w})
        for (float y : {rc.y - stroke, rc.y + rc.h}) {
            rr.fillRect({x, y < rc.y ? y : y - length + stroke, stroke, length}, color);
            rr.fillRect({x < rc.x ? x : x - length + stroke, y, length, stroke}, color);
        }
}

// On a narrow landscape board, a straight flight from the waste to a
// right-hand column can cover the controls. Pass below the panel instead.
SDL_FRect flight(const Layout& L, SDL_FRect a, SDL_FRect b, float t) {
    float x = L.resolvePanel.x - L.cardW;
    float y = L.resolvePanel.y + L.resolvePanel.h;
    if (!L.vertical && std::max(a.x, b.x) > x && std::min(a.y, b.y) < y &&
        lerp(a.y, b.y, (x - a.x) / (b.x - a.x)) < y) {
        float first = std::hypot(a.x - x, a.y - y);
        float turn = first / (first + std::hypot(b.x - x, b.y - y));
        if (t < turn) {
            b.x = x;
            b.y = y;
            t /= turn;
        } else {
            a.x = x;
            a.y = y;
            t = (t - turn) / (1 - turn);
        }
    }
    return {lerp(a.x, b.x, t), lerp(a.y, b.y, t), L.cardW, L.cardH};
}

void drawMove(Renderer& rr, const Layout& L, const Playback& p) {
    const Move m = p.move();
    const Game& from = p.before();
    const Game& to = p.after();
    const bool draw = m.from.kind == PileKind::Stock;
    const int count = draw ? drawCount(p) : m.count;
    const auto cards = draw ? std::span<const Card>(to.waste).last(count)
                            : from.movable(m.from, count);
    auto place = [&](const Game& g, Pile pile) {
        switch (pile.kind) {
            case PileKind::Tableau:
                return tableauCardRect(L, pile.col, (int)g.tableau[pile.col].size() - count);
            case PileKind::Waste: return wasteCardRect(L, (int)g.waste.size() - 1);
            case PileKind::Foundation: return L.foundations[(int)cards.front().suit];
            default: return L.stock;
        }
    };
    SDL_FRect src = place(from, m.from), dst = place(to, m.to);
    if (!draw) {
        src.h += (count - 1) * L.fanY;
        dst.h += (count - 1) * L.fanY;
    }
    if (p.phase() == Phase::Preview) mark(rr, src, sourceColor());
    mark(rr, dst, targetColor());
    if (p.phase() != Phase::Flight) return;

    // The entire run shares a trajectory. Only a draw has staggered departures,
    // with the same spacing as a real stock click, on the playback clock.
    for (int i = 0; i < count; ++i) {
        float t = p.progress();
        if (draw) {
            t = (t * (kDealDur + (count - 1) * kDealStagger) - i * kDealStagger) / kDealDur;
            if (t < 0) continue;
            dst = wasteCardRect(L, (int)from.waste.size() + i);
        }
        SDL_FRect rc = flight(L, src, dst, smoothstep(t));
        if (!draw) rc.y += i * L.fanY;
        rr.drawCard(rc, cards[i], true);
    }
}

std::string name(Pile pile) {
    switch (pile.kind) {
        case PileKind::Tableau: return "Column " + std::to_string(pile.col + 1);
        case PileKind::Waste: return "Waste";
        case PileKind::Stock: return "Stock";
        case PileKind::Foundation: return "Foundation";
        case PileKind::FreeCell: return "Free cell";
    }
    return {};
}

void drawStep(Renderer& rr, SDL_FRect panel, const Playback& p) {
    auto src = name(p.move().from), dst = name(p.move().to);
    float px = panel.h * 0.18f;
    float width = rr.textWidth(px, src.c_str()) + rr.textWidth(px, " to ") + rr.textWidth(px, dst.c_str());
    if (width > panel.w * 0.90f) {
        px *= panel.w * 0.90f / width;
        width = panel.w * 0.90f;
    }
    float x = panel.x + (panel.w - width) * 0.5f;
    float y = panel.y + panel.h * 0.365f - rr.textHeight(px) * 0.5f;
    rr.drawText(x, y, px, sourceColor(), src.c_str());
    x += rr.textWidth(px, src.c_str());
    rr.drawText(x, y, px, rgba(220, 235, 230), " to ");
    rr.drawText(x + rr.textWidth(px, " to "), y, px, targetColor(), dst.c_str());
}

}  // namespace

Layout layout(float w, float h, const Playback& p) {
    // Use one geometry for the whole motion, even when the new waste wraps.
    int tallest = 0;
    for (const Game* board : {&p.before(), &p.after()})
        for (const auto& col : board->tableau) tallest = std::max(tallest, (int)col.size());
    int waste = (int)p.board().waste.size();
    if (playingOrPaused(&p) && p.move().from.kind == PileKind::Stock)
        waste = (int)p.after().waste.size();
    return computeLayout(w, h, waste, true, tallest);
}

int hidden(const Playback* p, Pile pile) {
    if (!p || p->phase() != Phase::Flight || p->move().from != pile) return 0;
    return pile.kind == PileKind::Stock ? drawCount(*p) : p->move().count;
}

Control hit(const Layout& L, float x, float y, const Playback* p) {
    const auto c = controls(L.resolvePanel, playingOrPaused(p));
    if (inRect(x, y, c.exit)) return Control::Exit;
    if (!playingOrPaused(p)) return Control::None;
    if (inRect(x, y, c.play)) return Control::Toggle;
    if (inRect(x, y, c.slower) && p->speed() > 0.5f) return Control::Slower;
    if (inRect(x, y, c.faster) && p->speed() < 2.0f) return Control::Faster;
    return Control::None;
}

void draw(Renderer& rr, const Layout& L, SolveStatus status, size_t nodes, const Playback* p) {
    const auto panel = L.resolvePanel;
    const bool playable = playingOrPaused(p);
    const auto c = controls(panel, playable);
    rr.fillRoundedRect(panel, panel.h * 0.09f, rgba(22, 48, 40));
    auto line = [&](SDL_FRect box, float cy, float px, SDL_FColor color, const char* s) {
        float width = rr.textWidth(px, s);
        if (width > box.w * 0.91f) px *= box.w * 0.91f / width;
        rr.drawText(box.x + (box.w - rr.textWidth(px, s)) * 0.5f,
                    box.y + box.h * cy - rr.textHeight(px) * 0.5f, px, color, s);
    };
    const float px = panel.h * 0.21f;
    const SDL_FColor text = rgba(240, 248, 244);
    char buf[64];
    if (playable) {
        drawMove(rr, L, *p);
        const char* state = p->paused() ? "Paused" : "Step";
        if (p->paused() && p->decision() <= 1 && p->phase() == Phase::Preview && p->progress() == 0)
            state = "Solution ready";
        char action[24] = {};
        if (p->automatic()) std::snprintf(action, sizeof(action), "   Auto");
        else if (p->move().from.kind == PileKind::Stock)
            std::snprintf(action, sizeof(action), "   Draw %d", drawCount(*p));
        else if (p->move().count > 1)
            std::snprintf(action, sizeof(action), "   Run of %d", p->move().count);
        else if (p->move().to.kind == PileKind::Foundation)
            std::snprintf(action, sizeof(action), "   Manual");
        std::snprintf(buf, sizeof(buf), "%s   %zu / %zu%s", state, p->decision(), p->total(), action);
        line(panel, 0.15f, px, text, buf);
        drawStep(rr, panel, *p);
        rr.drawButton(c.play, px, p->paused() ? "Play" : "Pause");
        rr.drawButton(c.slower, px, "-", p->speed() > 0.5f);
        std::snprintf(buf, sizeof(buf), "%gx", p->speed());
        line(c.speed, 0.5f, px, text, buf);
        rr.drawButton(c.faster, px, "+", p->speed() < 2.0f);
    } else {
        const char* title;
        const char* detail;
        if (status == SolveStatus::Searching) {
            title = "Searching...";
            std::snprintf(buf, sizeof(buf), "%zu positions tried", nodes);
            detail = buf;
        } else if (status == SolveStatus::Unsolvable) {
            title = "No solution";
            detail = "Try Restart, then Resolve.";
        } else if (p && p->phase() == Phase::Finished) {
            title = "Solution complete";
            detail = "Your game is unchanged.";
        } else {
            title = "Result unknown";
            detail = p ? "Solution check failed." : "No winning line verified.";
        }
        line(panel, 0.15f, px, sourceColor(), title);
        line(panel, 0.365f, px * 0.84f, text, detail);
    }
    rr.drawButton(c.exit, px, status == SolveStatus::Searching ? "Cancel" : "Exit");
    line(panel, 0.875f, panel.h * 0.155f, rgba(186, 212, 200), "Uses the hidden stock order.");
}

}  // namespace resolve
