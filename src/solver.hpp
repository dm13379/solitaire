// A search owns a copy of the position. Discarding it cancels the search.
#pragma once

#include <cstddef>
#include <memory>

#include "game.hpp"

enum class SolveStatus { Searching, Solved, Unsolvable, Undetermined };

struct Search;

class Solver {
public:
    explicit Solver(const Game& start, size_t budget = 2000000);
    ~Solver();

    // Yield to the event loop after this many milliseconds. Zero runs to completion.
    SolveStatus step(double milliseconds);
    SolveStatus status() const { return result; }
    size_t nodes() const { return visited; }

    // Player decisions only, verified by replay from the supplied position.
    // Run Game::nextAuto() to exhaustion before the first and after each decision.
    const std::vector<Move>& solution() const { return moves; }

private:
    std::unique_ptr<Search> search;
    SolveStatus result = SolveStatus::Searching;
    size_t visited = 0;
    std::vector<Move> moves;
};
