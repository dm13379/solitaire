#include "seed.hpp"

#include <algorithm>
#include <cstdlib>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

// SDL queues input while the web loop sleeps. Wake it when the browser answers,
// including after a clipboard permission dialog has been dismissed.
static Uint32 clipboardEvent() {
    static const Uint32 type = SDL_RegisterEvents(1);
    return type;
}

extern "C" EMSCRIPTEN_KEEPALIVE void seedClipboardReady(int directPaste) {
    SDL_Event e{};
    e.type = clipboardEvent();
    e.user.code = directPaste;
    SDL_PushEvent(&e);
}

// SDL normally prevents the browser's Ctrl+V default action. Let this one
// shortcut reach the browser's paste event without a read permission prompt.
EM_JS(void, webPasteShortcut, (int active), {
    if (!active) {
        Module.seedListener.abort();
        Module.seedClipboard = null;
        return;
    }
    const listener = Module.seedListener = new AbortController();
    const options = {capture: true, signal: listener.signal};
    window.addEventListener("keydown", e => {
        if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "v") e.stopImmediatePropagation();
    }, options);
    window.addEventListener("paste", e => {
        e.preventDefault();
        Module.seedClipboard = {text: e.clipboardData.getData("text/plain")};
        _seedClipboardReady(1);
        _webWake();
    }, options);
});

EM_JS(void, webClipboard, (const char* source), {
    const seed = source ? UTF8ToString(source) : null;
    const request = Module.seedClipboard = {};
    const run = async () => {
        try {
            if (seed !== null) {
                await navigator.clipboard.writeText(seed);
                request.text = "";
            } else {
                request.text = await navigator.clipboard.readText();
            }
        } catch (error) {
            if (Module.seedClipboard !== request) return;
            if (seed !== null) {
                window.prompt("Automatic copy failed. Copy this seed manually:", seed);
            } else {
                request.text = window.prompt("Paste the deal seed:");
            }
        }
        if (Module.seedClipboard === request) {
            _seedClipboardReady(0);
            _webWake();
        }
    };
    run();
});

EM_JS(char*, webClipboardText, (), {
    const text = Module.seedClipboard && Module.seedClipboard.text;
    Module.seedClipboard = null;
    if (text == null || text.includes(String.fromCharCode(0))) return 0;
    const size = lengthBytesUTF8(text) + 1;
    const buffer = _malloc(size);
    stringToUTF8(text, buffer, size);
    return buffer;
});
#endif

namespace {
constexpr const char* labels[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "Del"};

struct DialogLayout {
    float scale;
    SDL_FRect panel, current, copy, input, paste, keys[12], cancel, deal;

    SDL_FRect box(float x, float y, float w, float h) const {
        return {panel.x + x * scale, panel.y + y * scale, w * scale, h * scale};
    }

    DialogLayout(float w, float h) {
        scale = std::min(w * 0.94f / 360, h * 0.90f / 488);
        panel = {(w - 360 * scale) / 2, (h - 488 * scale) / 2, 360 * scale, 488 * scale};
        current = box(18, 82, 214, 42);
        copy = box(240, 82, 102, 42);
        input = box(18, 150, 214, 42);
        paste = box(240, 150, 102, 42);
        for (int i = 0; i < 12; ++i)
            keys[i] = box(18 + (i % 3) * 110, 202 + (i / 3) * 47, 104, 41);
        cancel = box(18, 426, 158, 44);
        deal = box(184, 426, 158, 44);
    }

    SDL_Keycode hit(float x, float y) const {
        if (!inRect(x, y, panel) || inRect(x, y, cancel)) return SDLK_ESCAPE;
        if (inRect(x, y, copy)) return SDLK_COPY;
        if (inRect(x, y, paste)) return SDLK_PASTE;
        if (inRect(x, y, deal)) return SDLK_RETURN;
        for (int i = 0; i < 12; ++i) {
            if (!inRect(x, y, keys[i])) continue;
            if (i == 9) return SDLK_DELETE;
            if (i == 11) return SDLK_BACKSPACE;
            return labels[i][0];
        }
        return 0;
    }
};
}  // namespace

void SeedDialog::open(const Game& game) {
    current_ = game.hasSeed ? std::to_string(game.seed) : "";
    input_.clear();
    pressed_ = 0;
    state_ = State::Editing;
#ifdef __EMSCRIPTEN__
    webPasteShortcut(true);
#endif
}

void SeedDialog::paste(const char* text) {
    input_.clear();
    state_ = State::PasteFailed;
    if (text && *text) {
        if (auto seed = parseSeed(text)) {
            input_ = std::to_string(*seed);
            state_ = State::Editing;
        } else {
            state_ = State::Invalid;
        }
    }
}

std::optional<uint32_t> SeedDialog::event(const SDL_Event& e, float w, float h) {
#ifdef __EMSCRIPTEN__
    if (e.type == clipboardEvent()) {
        if (e.user.code) state_ = State::Pasting;
        if (state_ == State::Copying || state_ == State::Pasting) {
            char* text = webClipboardText();
            if (state_ == State::Copying) state_ = text ? State::Copied : State::CopyFailed;
            else paste(text);
            std::free(text);
        }
        return {};
    }
#endif
    SDL_Keycode key;
    if (e.type == SDL_EVENT_KEY_DOWN) {
        key = e.key.key;
        if (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
            if (key == SDLK_C) key = SDLK_COPY;
            else if (key == SDLK_V) key = SDLK_PASTE;
            else return {};
        }
        if (key >= SDLK_KP_1 && key <= SDLK_KP_9) key = SDLK_1 + key - SDLK_KP_1;
        if (key == SDLK_KP_0) key = SDLK_0;
        if (key == SDLK_KP_ENTER) key = SDLK_RETURN;
        if (key >= SDLK_KP_DIVIDE && key <= SDLK_KP_PLUS) key = "/*-+"[key - SDLK_KP_DIVIDE];
        if (key == SDLK_KP_PERIOD) key = SDLK_PERIOD;
        if (e.key.repeat && key != SDLK_BACKSPACE) return {};
    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        key = DialogLayout(w, h).hit(e.button.x, e.button.y);
        // A touch activates browser clipboard access on release.
        if (key == SDLK_COPY || key == SDLK_PASTE) {
            pressed_ = key;
            return {};
        }
    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        key = pressed_;
        pressed_ = 0;
        if (!key || key != DialogLayout(w, h).hit(e.button.x, e.button.y)) return {};
    } else {
        return {};
    }

    if (key == SDLK_COPY && current_.empty()) return {};
    if (key == SDLK_COPY || key == SDLK_PASTE) {
#ifdef __EMSCRIPTEN__
        state_ = key == SDLK_COPY ? State::Copying : State::Pasting;
        webClipboard(key == SDLK_COPY ? current_.c_str() : nullptr);
#else
        if (key == SDLK_COPY) {
            state_ = SDL_SetClipboardText(current_.c_str()) ? State::Copied : State::CopyFailed;
        } else {
            char* text = SDL_GetClipboardText();
            paste(text);
            SDL_free(text);
        }
#endif
        return {};
    }

    if (key == SDLK_RETURN || key == SDLK_ESCAPE) {
        std::optional<uint32_t> seed;
        if (key == SDLK_RETURN) {
            if (state_ == State::Pasting) return {};
            seed = parseSeed(input_);
            if (!seed) {
                state_ = State::Invalid;
                return {};
            }
            if (!Game::inPool(*seed) && state_ != State::Confirm) {
                state_ = State::Confirm;
                return {};
            }
        }
#ifdef __EMSCRIPTEN__
        webPasteShortcut(false);
#endif
        state_ = State::Closed;
        return seed;
    }
    if (key == SDLK_BACKSPACE || key == SDLK_DELETE || (key >= 32 && key < 127)) {
#ifdef __EMSCRIPTEN__
        EM_ASM({ Module.seedClipboard = null; });
#endif
        if (key == SDLK_DELETE) input_.clear();
        else if (key == SDLK_BACKSPACE) {
            if (!input_.empty()) input_.pop_back();
        } else {
            input_ += static_cast<char>(key);
        }
        state_ = !input_.empty() && !parseSeed(input_) ? State::Invalid : State::Editing;
    }
    return {};
}

void SeedDialog::draw(Renderer& rr, float w, float h) const {
    const DialogLayout l(w, h);
    const float s = l.scale;
    const auto white = rgba(240, 248, 244), gold = rgba(255, 230, 130), muted = rgba(182, 207, 195);
    auto label = [&](SDL_FRect r, float px, SDL_FColor color, const char* text) {
        px *= s;
        const float width = rr.textWidth(px, text);
        if (width > r.w) px *= r.w / width;
        rr.drawText(r.x + (r.w - rr.textWidth(px, text)) / 2, r.y + (r.h - rr.textHeight(px)) / 2,
                    px, color, text);
    };
    rr.fillRect({0, 0, w, h}, rgba(0, 0, 0, 150));
    rr.fillRoundedRect(l.panel, 16 * s, rgba(22, 48, 40));
    label(l.box(18, 12, 324, 36), 31, gold, "Deal seed");
    label(l.box(18, 48, 324, 24), 19, muted, "Share the opening only.");
    if (current_.empty()) {
        label(l.box(18, 82, 324, 42), 21, muted, "This save has no seed.");
    } else {
        label(l.current, 31, white, current_.c_str());
        rr.drawButton(l.copy, 22 * s, state_ == State::Copied ? "Copied" : "Copy");
    }
    rr.fillRect(l.box(18, 136, 324, 1), rgba(255, 255, 255, 45));
    rr.fillRoundedRect(l.input, 8 * s, rgba(11, 84, 62));
    if (input_.empty()) label(l.input, 21, muted, "Enter a seed");
    else label(l.box(26, 150, 198, 42), 28, white, input_.c_str());
    rr.drawButton(l.paste, 22 * s, "Paste");
    for (int i = 0; i < 12; ++i) rr.drawButton(l.keys[i], 23 * s, labels[i]);

    const char* message = "A new deal replaces your progress.";
    switch (state_) {
        case State::Invalid: message = "Enter digits from 0 to 4294967295."; break;
        case State::Confirm: message = "Unverified seed. It may have no solution."; break;
        case State::CopyFailed: message = "Copy failed. Note the seed above."; break;
        case State::PasteFailed: message = "Paste failed. Type the seed instead."; break;
        case State::Copying: message = "Copying..."; break;
        case State::Pasting: message = "Pasting..."; break;
        default: break;
    }
    label(l.box(18, 388, 324, 32), 19, state_ == State::Editing ? muted : gold, message);
    rr.drawButton(l.cancel, 23 * s, "Cancel");
    rr.drawButton(l.deal, 23 * s, state_ == State::Confirm ? "Deal anyway" : "Deal");
}
