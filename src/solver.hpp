#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "game.hpp"

enum class Outcome { Solved, Unsolvable, Undetermined };
enum class Style { Clear, Short };

// An owned snapshot. Settle the starting position and each returned action
// before playing the next one. Only a verified win exposes a path.
class Solver {
public:
    Solver(const Game&, Style, size_t budget);
    ~Solver();

    // Returns true on completion. Zero runs synchronously for batch tools.
    bool step(int milliseconds);
    Outcome outcome() const;
    const std::vector<Action>& path() const;
    size_t nodes() const;

private:
    struct Search;
    std::unique_ptr<Search> search;
};
