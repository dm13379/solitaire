// A demonstration owns its board. Only a landing changes the visible position.
#pragma once

#include <cstddef>

#include "game.hpp"

class Playback {
public:
    enum class Phase { Preview, Flight, Landed, Finished, Invalid };

    Playback(const Game& start, std::vector<Move> decisions);

    void tick(float seconds);
    void setPaused(bool value) { paused_ = value; }
    bool paused() const { return paused_ || phase_ == Phase::Finished || phase_ == Phase::Invalid; }
    void setSpeed(float rate) { speed_ = rate; }
    float speed() const { return speed_; }

    Phase phase() const { return phase_; }
    float progress() const;  // linear, within the current phase
    Move move() const { return move_; }
    bool automatic() const { return automatic_; }
    size_t decision() const { return index_; }  // one-based, zero during initial automatic moves
    size_t total() const { return decisions_.size(); }

    const Game& before() const { return before_; }
    const Game& after() const { return after_; }
    const Game& board() const { return phase_ == Phase::Landed ? after_ : before_; }

private:
    void prepare();
    double duration() const;

    Game before_, after_;
    std::vector<Move> decisions_;
    size_t index_ = 0;
    Move move_{};
    bool automatic_ = false;
    bool paused_ = true;
    Phase phase_ = Phase::Preview;
    float speed_ = 1;
    double elapsed_ = 0;
};
