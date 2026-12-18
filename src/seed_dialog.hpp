#pragma once

#include "render.hpp"

class SeedDialog {
public:
    void open(SDL_Window* window, const Game& game);
    bool active() const { return open_; }
    std::optional<uint32_t> handle(SDL_Window* window, const SDL_Event& event, const Layout& layout);
    void draw(Renderer& renderer, const Layout& layout) const;

private:
    bool open_ = false;
    std::optional<uint32_t> current_;
    std::string input_;
    const char* copyLabel_ = "Copy";
};
