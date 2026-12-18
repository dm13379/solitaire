#include "controls.hpp"

#include <algorithm>
#include <cstdio>

namespace {
bool inside(SDL_FRect box, float x, float y) {
    SDL_FPoint point{x, y};
    return SDL_PointInRectFloat(&point, &box);
}

// The same row determines both hit targets and labels. Keep transport controls
// in place when a step is in flight or the last decision cannot be taken over.
struct Row {
    SDL_FRect panel{}, buttons{};
    std::array<Control, 5> actions{};
    int count = 0;

    Row(const Layout& L, Mode mode) {
        if (mode == Mode::Demo) {
            buttons = L.toolbar;
            actions = {Control::PlayPause, Control::Step, Control::Speed, Control::TakeOver, Control::Exit};
            count = 5;
            return;
        }

        const auto& b = L.bounds;
        float w = std::min(b.w * 0.94f, b.h * 1.24f);
        float h = std::min(b.h * 0.82f, w * (L.vertical ? 0.82f : 0.48f));
        panel = {b.x + (b.w - w) / 2, b.y + (b.h - h) / 2, w, h};
        float pad = std::min(w, h) * 0.07f;
        float btnH = h * 0.15f;
        buttons = {panel.x + pad, panel.y + h - pad - btnH, w - 2 * pad, btnH};
        if (mode == Mode::Choose) {
            actions = {Control::Clear, Control::Short, Control::Exit};
            count = 3;
        } else if (mode == Mode::Review) {
            actions = {Control::PlayPause, Control::Step, Control::TakeOver, Control::Exit};
            count = 4;
        } else if (mode == Mode::ConfirmTakeOver) {
            actions = {Control::Exit, Control::TakeOver};
            count = 2;
        } else {
            actions = {Control::Exit};
            count = 1;
            buttons.x += buttons.w / 3;
            buttons.w /= 3;
        }
    }

    SDL_FRect at(int i) const {
        float gap = buttons.h * 0.14f;
        float pitch = (buttons.w + gap) / count;
        return {buttons.x + i * pitch, buttons.y, pitch - gap, buttons.h};
    }
};

bool enabled(const Controls& c, Control action) {
    if (action == Control::Step) return c.canStep;
    if (action == Control::TakeOver) return c.canTakeOver || c.mode == Mode::ConfirmTakeOver;
    return true;
}

// Wrap the explanation first so long decisions stay readable on portrait displays.
void paragraph(Renderer& r, SDL_FRect box, float px, SDL_FColor color, const char* text) {
    if (!*text) return;
    auto lines = r.wrapText(px, box.w, text);
    if (lines.size() * px * 1.2f > box.h) {
        px = box.h / (lines.size() * 1.2f);
        lines = r.wrapText(px, box.w, text);
    }
    float lineH = px * 1.2f;
    float y = box.y + (box.h - lines.size() * lineH) / 2;
    for (const auto& line : lines) {
        r.drawLabel({box.x, y, box.w, lineH}, px, color, line.c_str());
        y += lineH;
    }
}
}  // namespace

Control hitControl(const Layout& L, const Controls& c, float x, float y) {
    if (c.mode == Mode::Play) {
        if (inside(L.helpBtn, x, y)) return Control::Help;
        if (inside(L.muteBtn, x, y)) return Control::Mute;
        if (inside(L.restartBtn, x, y)) return Control::Restart;
        if (inside(L.redealBtn, x, y)) return Control::Redeal;
        if (inside(L.resolveBtn, x, y)) return Control::Resolve;
        if (inside(L.seedBtn, x, y)) return Control::Seed;
    } else {
        Row row(L, c.mode);
        for (int i = 0; i < row.count; ++i)
            if (inside(row.at(i), x, y) && enabled(c, row.actions[i])) return row.actions[i];
    }
    return Control::None;
}

void drawControls(Renderer& r, const Layout& L, const Game& game, const Controls& c, int wins, bool muted) {
    const SDL_FColor gold = rgba(255, 230, 130), white = rgba(240, 248, 244);
    const float px = L.uiTextPx;
    char buf[40];
    if (c.mode == Mode::Play) {
        std::snprintf(buf, sizeof(buf), "%d wins", wins);
        r.drawLabel(L.wins, px, white, buf);
        std::snprintf(buf, sizeof(buf), "Seed %u", (unsigned)game.seed);
        r.drawButton(L.seedBtn, px, game.hasSeed ? buf : "Enter seed");
        r.drawButton(L.helpBtn, px, "?");
        r.fillRoundedRect(L.muteBtn, L.muteBtn.h * 0.25f, rgba(34, 120, 92));
        r.drawSpeaker(L.muteBtn, muted, white);
        r.drawButton(L.restartBtn, px, "Restart");
        r.drawButton(L.redealBtn, px, "Re-deal");
        r.drawButton(L.resolveBtn, px, "Resolve");
        return;
    }

    Row row(L, c.mode);
    const bool confirm = c.mode == Mode::ConfirmTakeOver;
    if (c.mode == Mode::Demo) {
        SDL_FRect title = L.captions;
        if (!c.detail.empty()) title.h *= 0.5f;
        paragraph(r, title, px * 0.92f, gold, c.title.c_str());
        title.y += title.h;
        paragraph(r, title, px * 0.83f, white, c.detail.c_str());
    } else {
        const char* title = c.title.c_str();
        const char* detail = c.detail.c_str();
        if (c.mode == Mode::Choose) {
            title = "Resolve from here";
            detail = "Clear favors easier steps to follow. Short aims for fewer moves. "
                     "Both use the hidden stock order. Your game stays saved unless you take over.";
        } else if (confirm) {
            title = "Take over?";
            detail = "This will replace your saved game with the demonstration position.";
        }
        const auto& p = row.panel;
        r.fillRect(L.bounds, rgba(0, 0, 0, 150));
        r.fillRoundedRect(p, p.h * 0.045f, rgba(22, 48, 40));
        float inset = p.w * 0.05f;
        float size = std::min(p.w * 0.049f, p.h * 0.076f);
        paragraph(r, {p.x + inset, p.y + p.h * 0.04f, p.w - inset * 2, p.h * 0.22f},
                  size * 1.3f, gold, title);
        paragraph(r, {p.x + inset, p.y + p.h * 0.27f, p.w - inset * 2, p.h * 0.44f},
                  size, white, detail);
    }
    for (int i = 0; i < row.count; ++i) {
        const auto action = row.actions[i];
        const char* label;
        switch (action) {
            case Control::Clear: label = "Clear"; break;
            case Control::Short: label = "Short"; break;
            case Control::PlayPause: label = c.paused ? "Play" : "Pause"; break;
            case Control::Step: label = "Step"; break;
            case Control::Speed:
                std::snprintf(buf, sizeof(buf), "%gx", c.speed);
                label = buf;
                break;
            case Control::TakeOver: label = confirm ? "Replace" : "Take over"; break;
            case Control::Exit: label = confirm ? "Cancel" : "Exit"; break;
            default: continue;
        }
        r.drawButton(row.at(i), row.buttons.h * 0.55f, label, enabled(c, action), action == Control::PlayPause);
    }
}
