// Compare the two production search orders and the cost of yielding to the UI.
// Build with src/game.cpp and src/solver.cpp, C++20, -O3 -Isrc.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#endif

#include "game.hpp"
#include "solver.hpp"

using Clock = std::chrono::steady_clock;

static double ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static void measure(const Game& start, int draws, Style style, size_t budget, int slice) {
    const auto begin = Clock::now();
    std::optional<Solver> solver(std::in_place, start, style, budget);
    double init = ms(begin);
    std::vector<double> calls;
    bool done;
    do {
        const auto tick = Clock::now();
        done = solver->step(slice);
        calls.push_back(ms(tick));
    } while (!done);
    const double elapsed = ms(begin);
    const auto result = solver->outcome();
    const auto nodes = solver->nodes();
    const auto path = solver->path();
    const auto release = Clock::now();
    solver.reset();
    const double cleanup = ms(release);

    int splits = 0, streak = 0, longest = 0;
    Game g = start;
    for (Action a : path) {
        if (a.from == PileKind::Tableau && a.to != PileKind::Foundation) {
            const auto& col = g.tableau[a.col];
            const int i = (int)col.size() - a.count;
            if (i > 0 && Game::canStackOn(col[i], col[i - 1])) ++splits;
        }
        const auto before = g.foundation;
        if (!g.apply(a)) {
            std::fprintf(stderr, "Illegal action on seed %u after %d draws\n", start.seed, draws);
            std::exit(1);
        }
        g.settle();
        if (a.from == PileKind::Stock || a.from == PileKind::Waste || before != g.foundation)
            streak = 0;
        else
            longest = std::max(longest, ++streak);
    }
    if (result == Outcome::Solved ? !g.won() : !path.empty()) {
        std::fprintf(stderr, "Invalid solution on seed %u after %d draws\n", start.seed, draws);
        std::exit(1);
    }

    std::sort(calls.begin(), calls.end());
    std::printf("%u,%d,%s,%zu,%d,%s,%zu,%zu,%d,%d,%.3f,%.3f,%zu,%.3f,%.3f,%.3f\n",
                start.seed, draws, style == Style::Clear ? "clear" : "short", budget, slice,
                result == Outcome::Solved ? "solved" :
                result == Outcome::Unsolvable ? "unsolvable" : "undetermined",
                nodes, path.size(), splits, longest, init, elapsed, calls.size(),
                calls[(calls.size() * 95 - 1) / 100], calls.back(), cleanup);
}

int main() {
    std::puts("seed,draws,style,budget,slice_ms,result,nodes,actions,splits,longest_shuffle,"
              "init_ms,total_ms,calls,p95_ms,max_ms,release_ms");
    Game g;
    for (unsigned seed = 0, n = 0; n < 64; ++seed) {
        if (!Game::inPool(seed)) continue;
        ++n;
        g.dealSeeded(seed);
        for (auto style : {Style::Clear, Style::Short})
            measure(g, 0, style, 100000, 0);
    }
    // Consecutive draws. Compare the positions immediately before and after the loss.
    for (auto [seed, loss] : {std::pair{136, 7}, {254, 6}, {674, 3}, {692, 8}, {783, 5}, {943, 2}}) {
        g.dealSeeded(seed);
        for (int i = 1; i <= loss; ++i) {
            if (!g.draw3()) return 1;
            g.settle();
            if (i >= loss - 1)
                for (auto style : {Style::Clear, Style::Short})
                    measure(g, i, style, 100000, 0);
        }
    }
    // The ordering prototype exhausted 100k nodes on seed 21 for every variant.
    g.dealSeeded(21);
    for (auto budget : {100000, 2000000})
        for (auto slice : {0, 3})
            measure(g, 0, Style::Clear, budget, slice);
#ifdef __EMSCRIPTEN__
    std::fprintf(stderr, "Wasm linear memory: %zu bytes\n", emscripten_get_heap_size());
#endif
}
