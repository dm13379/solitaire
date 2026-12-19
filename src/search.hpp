// Internal DFS cursor shared by Solver and the path recording experiment.
#pragma once

#include "solver.hpp"

// Exact position comparison, with blocks to avoid rehashing and per-position
// allocations during a frame.
class Positions {
    using Key = std::array<char, 53>;
    struct Entry {
        Key key;
        uint32_t previous;
    };
    static constexpr size_t blockSize = 4096;
    std::array<uint32_t, 1 << 17> heads{};
    std::vector<std::unique_ptr<Entry[]>> blocks;
    uint32_t count = 0;

public:
    bool insert(const Game& g);
    void clear();
    size_t size() const { return count; }
};

struct Search {
    struct Frame {
        Game state;
        std::vector<Move> moves;
        size_t next = 0;
        bool rearranged = false;
    };

    Game start, board;
    size_t budget, nodes = 0;
    SolveStatus status = SolveStatus::Searching;
    bool restricted = true;
    std::vector<Frame> stack;
    Positions seen;

    Search(const Game& g, size_t limit);
    void advance();
    std::vector<Move> path() const;
    bool verify(const std::vector<Move>& moves) const;
};
