#pragma once

#include "render.hpp"

class SeedDialog {
public:
    void open(const Game& game);
    bool visible() const { return state_ != State::Closed; }
    std::optional<uint32_t> event(const SDL_Event& e, float w, float h);
    void draw(Renderer& rr, float w, float h) const;

private:
    enum class State { Closed, Editing, Confirm, Invalid, Copying, Copied, CopyFailed, Pasting, PasteFailed };
    State state_ = State::Closed;
    std::string current_, input_;
    SDL_Keycode pressed_ = 0;

    void paste(const char* text);
};
