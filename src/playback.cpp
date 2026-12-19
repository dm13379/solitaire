#include "playback.hpp"

#include <algorithm>
#include <utility>

Playback::Playback(const Game& start, std::vector<Move> decisions)
    : before_(start), after_(start), decisions_(std::move(decisions)) {
    prepare();
}

void Playback::prepare() {
    auto next = before_.nextAuto();
    automatic_ = next.has_value();
    if (next) {
        move_ = *next;
    } else if (index_ < decisions_.size()) {
        move_ = decisions_[index_++];
    } else {
        phase_ = before_.won() ? Phase::Finished : Phase::Invalid;
        return;
    }
    phase_ = after_.apply(move_) ? Phase::Preview : Phase::Invalid;
}

double Playback::duration() const {
    return (phase_ == Phase::Flight ? 0.40 : 0.30) * (automatic_ ? 0.5 : 1);
}

float Playback::progress() const {
    return static_cast<float>(elapsed_ / duration());
}

void Playback::tick(float seconds) {
    if (paused()) return;
    elapsed_ += seconds * speed_;
    if (elapsed_ < duration()) return;

    // Carry fractional frames forward, but always show each phase at least once.
    elapsed_ -= duration();
    if (phase_ == Phase::Preview) {
        phase_ = Phase::Flight;
    } else if (phase_ == Phase::Flight) {
        phase_ = Phase::Landed;
    } else {
        before_ = after_;
        prepare();
    }
    elapsed_ = std::min(elapsed_, duration());
}
