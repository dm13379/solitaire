#include <cstdio>

#include "solver.hpp"

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);      \
            return 1;                                                \
        }                                                            \
    } while (0)

static bool play(Game& game, Move decision) {
    if (!game.apply(decision)) return false;
    while (auto move = game.nextAuto())
        if (!game.apply(*move)) return false;
    return true;
}

int main() {
    Game opening, drawn;
    opening.dealSeeded(16);
    drawn.dealSeeded(8);
    Game blocked = opening;
    // Both openings are winnable. Drawing straight through the stock
    // leaves a winning line on 8 but loses it on 16.
    for (int i = 0; i < 8; ++i) {
        CHECK(play(drawn, Move::draw()));
        CHECK(play(blocked, Move::draw()));
    }

    Game occupied = drawn;
    CHECK(play(occupied, {{PileKind::Waste}, {PileKind::FreeCell}}));
    for (const Game& start : {opening, drawn, occupied}) {
        Game replay = start;
        Solver solver(start);
        while (solver.status() == SolveStatus::Searching) solver.step(1);
        CHECK(solver.status() == SolveStatus::Solved);
        for (Move move : solver.solution()) CHECK(play(replay, move));
        CHECK(replay.won());
    }

    Solver limited(opening, 1);
    CHECK(limited.step(0) == SolveStatus::Undetermined);
    CHECK(limited.solution().empty());

    Solver exhausted(blocked);
    CHECK(exhausted.step(0) == SolveStatus::Unsolvable);
    CHECK(exhausted.solution().empty());
}
