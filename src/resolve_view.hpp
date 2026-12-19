#pragma once

#include "playback.hpp"
#include "render.hpp"
#include "solver.hpp"

namespace resolve {

enum class Control { None, Exit, Toggle, Slower, Faster };

Layout layout(float w, float h, const Playback& playback);
// Number of cards in flight to omit when drawing this pile.
int hidden(const Playback* playback, Pile pile);
Control hit(const Layout& L, float x, float y, const Playback* playback);
void draw(Renderer& rr, const Layout& L, SolveStatus status, size_t nodes, const Playback* playback);

}  // namespace resolve
