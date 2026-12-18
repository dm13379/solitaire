#include "seed_dialog.hpp"

#include <algorithm>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <cstdlib>

// SDL's web backend has no system clipboard. Only report success once the
// browser confirms the write, waking the idle loop to repaint the button.
extern "C" void webWake();
static Uint32 copiedEvent;
extern "C" EMSCRIPTEN_KEEPALIVE void seedCopied() {
    SDL_Event event{};
    event.type = copiedEvent;
    SDL_PushEvent(&event);
    webWake();
}

EM_JS(void, copySeed, (const char* seed), {
    var text = UTF8ToString(seed);
    var manual = function() { window.prompt("Copy this opening seed", text); };
    if (navigator.clipboard && navigator.clipboard.writeText)
        navigator.clipboard.writeText(text).then(_seedCopied, manual);
    else manual();
});

EM_JS(char*, pasteSeed, (), {
    var text = window.prompt("Paste an opening seed");
    if (text === null) return 0;
    var size = lengthBytesUTF8(text) + 1;
    var ptr = _malloc(size);
    stringToUTF8(text, ptr, size);
    return ptr;
});
#endif

namespace {
constexpr const char* keys[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "Back"};

struct DialogLayout {
    SDL_FRect panel, current, copy, info, input, paste, status, keypad[12], cancel, deal, warning;
    float unit;

    explicit DialogLayout(SDL_FRect bounds) {
        const bool wide = bounds.w > bounds.h * 1.25f;
        const int cols = wide ? 6 : 3;
        const float width = wide ? 11 : 7;
        const float height = 5.6f + 12 / cols;
        unit = 0.92f * std::min(bounds.w / width, bounds.h / height);
        panel = {bounds.x + (bounds.w - width * unit) / 2, bounds.y + (bounds.h - height * unit) / 2,
                 width * unit, height * unit};
        auto box = [&](float x, float y, float w, float h) {
            return SDL_FRect{panel.x + x * unit, panel.y + y * unit, w * unit, h * unit};
        };
        current = box(0.3f, 0.3f, width - 2.5f, 0.8f);
        copy = box(width - 2.1f, 0.3f, 1.8f, 0.8f);
        info = box(0.3f, 1.1f, width - 0.6f, 0.7f);
        input = box(0.3f, 1.9f, width - 2.5f, 0.9f);
        paste = box(width - 2.1f, 1.9f, 1.8f, 0.9f);
        status = box(0.3f, 2.8f, width - 0.6f, 0.75f);
        const float pitch = (width - 0.5f) / cols;
        for (int i = 0; i < 12; ++i)
            keypad[i] = box(0.3f + i % cols * pitch, 3.6f + i / cols, pitch - 0.1f, 0.9f);
        cancel = box(0.3f, height - 1.9f, 2.2f, 0.95f);
        deal = box(2.6f, height - 1.9f, width - 2.9f, 0.95f);
        warning = box(0.3f, height - 0.9f, width - 0.6f, 0.7f);
    }
};
}  // namespace

void SeedDialog::open(SDL_Window* window, const Game& game) {
    open_ = true;
    current_ = game.hasSeed ? std::optional(game.seed) : std::nullopt;
    copyLabel_ = "Copy";
    input_.clear();
#ifdef __EMSCRIPTEN__
    if (!copiedEvent) copiedEvent = SDL_RegisterEvents(1);
#endif
    SDL_StartTextInput(window);
}

std::optional<uint32_t> SeedDialog::handle(SDL_Window* window, const SDL_Event& event, const Layout& layout) {
    const DialogLayout d(layout.bounds);
    auto clicked = [&](SDL_FRect r) {
        if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button != SDL_BUTTON_LEFT)
            return false;
        const SDL_FPoint point{event.button.x, event.button.y};
        return SDL_PointInRectFloat(&point, &r);
    };
    const auto key = event.type == SDL_EVENT_KEY_DOWN ? event.key.key : SDLK_UNKNOWN;
    const bool shortcut = event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI));
    const bool cancel = key == SDLK_ESCAPE || clicked(d.cancel);
    const auto seed = Game::parseSeed(input_);
    if (cancel || (seed && (key == SDLK_RETURN || key == SDLK_KP_ENTER || clicked(d.deal)))) {
        open_ = false;
        SDL_StopTextInput(window);
        return cancel ? std::nullopt : seed;
    }
#ifdef __EMSCRIPTEN__
    if (event.type == copiedEvent) copyLabel_ = "Copied";
#endif
    if (current_ && (clicked(d.copy) || (shortcut && key == SDLK_C))) {
        const auto text = std::to_string(*current_);
#ifdef __EMSCRIPTEN__
        copySeed(text.c_str());
#else
        copyLabel_ = SDL_SetClipboardText(text.c_str()) ? "Copied" : "Failed";
#endif
    } else if (clicked(d.paste) || (shortcut && key == SDLK_V)) {
#ifdef __EMSCRIPTEN__
        char* text = pasteSeed();
        if (text) input_ = text;
        std::free(text);
#else
        char* text = SDL_GetClipboardText();
        if (text) input_ = text;
        SDL_free(text);
#endif
    } else if (key == SDLK_DELETE || clicked(d.keypad[9])) {
        input_.clear();
    } else if (key == SDLK_BACKSPACE || clicked(d.keypad[11])) {
        if (!input_.empty()) input_.pop_back();
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
        input_ += event.text.text;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        for (int i = 0; i <= 10; ++i)
            if (clicked(d.keypad[i])) input_ += keys[i];
    }
    return std::nullopt;
}

void SeedDialog::draw(Renderer& rr, const Layout& layout) const {
    const DialogLayout d(layout.bounds);
    const float px = d.unit * 0.43f;
    const auto gold = rgba(255, 230, 130);
    const auto body = rgba(230, 234, 232);
    const auto current = current_ ? "Seed " + std::to_string(*current_) : "Seed unavailable";
    const bool outside = current_ && !Game::inPool(*current_);
    const auto seed = Game::parseSeed(input_);
    rr.fillRect(layout.bounds, rgba(0, 0, 0, 150));
    rr.fillRoundedRect(d.panel, d.unit * 0.32f, rgba(22, 48, 40));
    rr.drawLabel(d.current, px * 1.2f, gold, current.c_str());
    rr.drawButton(d.copy, px, copyLabel_, current_.has_value());
    rr.drawLabel(d.info, px * 0.82f, outside ? gold : body,
                 outside ? "Opening only. No win guaranteed." : "Seeds share the opening only.");
    rr.fillRoundedRect(d.input, d.unit * 0.16f, rgba(240, 248, 244));
    const bool numeric = input_.find_first_not_of("0123456789") == std::string::npos;
    rr.drawLabel(d.input, px, rgba(22, 48, 40),
                 input_.empty() ? "Enter a seed" : numeric ? input_.c_str() : "Invalid seed");
    rr.drawButton(d.paste, px, "Paste");
    rr.drawLabel(d.status, px * 0.85f, seed && Game::inPool(*seed) ? body : gold,
                 !seed ? "Use digits from 0 to 4294967295."
                 : Game::inPool(*seed) ? "Verified winnable opening."
                 : "Outside the pool. No win guaranteed.");
    for (int i = 0; i < 12; ++i) rr.drawButton(d.keypad[i], px, keys[i]);
    rr.drawButton(d.cancel, px, "Cancel");
    rr.drawButton(d.deal, px, "Deal opening", seed.has_value(), true);
    rr.drawLabel(d.warning, px * 0.82f, body, "Dealing replaces your progress.");
}
