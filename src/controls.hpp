#pragma once

#include "render.hpp"
#include "seed_dialog.hpp"

enum class Control {
    None, Restart, Redeal, Resolve, Seed, Help, Mute,
    Clear, Short, PlayPause, Step, Speed, TakeOver, Exit
};

enum class Mode { Play, Choose, Searching, Review, Demo, Finished, ConfirmTakeOver };

struct Controls {
    Mode mode = Mode::Play;
    std::string title, detail;
    bool paused = true;
    float speed = 1;
    bool canTakeOver = false;
    bool canStep = true;
};

Control hitControl(const Layout&, const Controls&, float x, float y);
void drawControls(Renderer&, const Layout&, const Game&, const Controls&, int wins, bool muted);
