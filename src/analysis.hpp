#pragma once

#include "game.hpp"
#include "solver.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// Each entry is one accepted player action. Automatic flights are deterministic.
class History {
public:
    void reset(const Game& game);
    bool record(Action action);
    size_t size() const { return moves_.size(); }
    Game position(size_t prefix) const;
    void truncate(size_t prefix);

    std::string serialize(const Game& current) const;
    bool deserialize(const std::string& blob, Game& current);

private:
    friend class Analysis;
    struct Decision {
        Action action;
        Game before;
    };
    Game current_;
    std::vector<Decision> moves_;
};

std::string describeAction(const Game& before, Action action);

// Leave the attempt untouched until the review closes. A path is either a win
// from the current board or a verified alternative from just before mistake().
class Analysis {
public:
    Analysis(const Game& current, const History& history, Style style, size_t budget);
    bool step(int milliseconds);

    Outcome outcome() const { return outcome_; }  // always refers to current
    bool inconclusive() const { return inconclusive_; }
    const std::string& message() const { return message_; }
    std::optional<size_t> mistake() const { return mistake_; }  // zero-based
    size_t prefix() const { return mistake_.value_or(history_.size()); }
    const Game& start() const { return start_; }
    const std::vector<Action>& path() const { return path_; }

private:
    const History& history_;
    Style style_;
    size_t budget_;
    size_t probe_;
    std::optional<Solver> solver_;
    Outcome outcome_ = Outcome::Undetermined;
    bool inconclusive_ = false;
    std::string message_;
    std::optional<size_t> mistake_;
    Game start_;
    std::vector<Action> path_;
};
