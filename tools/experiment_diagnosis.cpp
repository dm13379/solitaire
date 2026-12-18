// Compare the cost of locating a loss once the current position is proven lost.
// Build with src/game.cpp, src/solver.cpp, -Isrc and C++20.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "solver.hpp"

enum class Order { Forward, Backward, Binary, Exponential };
constexpr size_t budget = 2000000;

struct Cost {
    size_t calls = 0;
    size_t nodes = 0;
};

static std::optional<size_t> locate(const std::vector<Game>& positions, Order order, Cost& cost) {
    const size_t current = positions.size() - 1;
    size_t first = 0, last = current;
    while (first < last) {
        size_t mid = (first + last) / 2;
        if (order == Order::Forward) mid = first;
        if (order == Order::Backward) mid = last - 1;
        if (order == Order::Exponential && first == 0) {
            // Probe 1, 2, 4, ... decisions back until a win brackets the loss.
            size_t distance = std::max(size_t(1), current - last);
            mid = last - std::min(distance, last);
        }
        Solver solver(positions[mid], Style::Clear, budget);
        solver.step(0);
        ++cost.calls;
        cost.nodes += solver.nodes();
        switch (solver.outcome()) {
            case Outcome::Solved: first = mid + 1; break;
            case Outcome::Unsolvable: last = mid; break;
            case Outcome::Undetermined: return {};
        }
    }
    return first;  // 0 means the starting position was already lost
}

// Keep trying after emptying the stock. For each column try one exposed
// card on the foundation, on an occupied column, then in the free cell.
static void extend(std::vector<Game>& positions) {
    using enum PileKind;
    Game g = positions.back();
    for (int col = 0; col < 7; ++col) {
        bool moved = g.apply({Tableau, col, 1, Foundation, -1});
        for (int dst = 0; !moved && dst < 7; ++dst)
            if (!g.tableau[dst].empty()) moved = g.apply({Tableau, col, 1, Tableau, dst});
        if (moved || g.apply({Tableau, col, 1, FreeCell, -1})) {
            g.settle();
            positions.push_back(g);
        }
    }
}

int main() {
    using Clock = std::chrono::steady_clock;
    std::puts("seed,attempt,actions,order,loss,calls,nodes,ms");
    // Pool deals found by screening seeds 0..999 for losses after eight
    // draws with all prefixes conclusive under the original 20k-node search.
    for (unsigned seed : {136, 254, 280, 293, 312, 384, 468, 634, 674,
                          682, 692, 783, 799, 826, 942, 943, 993, 999}) {
        Game g;
        g.dealSeeded(seed);
        std::vector<Game> positions{g};
        while (g.draw3()) {
            g.settle();
            positions.push_back(g);
        }
        std::optional<size_t> expected;
        for (bool extended : {false, true}) {
            if (extended) extend(positions);
            Solver current(positions.back(), Style::Clear, budget);
            current.step(0);
            if (current.outcome() != Outcome::Unsolvable) {
                std::fprintf(stderr, "Seed %u has no proof of loss\n", seed);
                return 1;
            }
            for (auto [order, name] : {std::pair{Order::Forward, "forward"},
                                      {Order::Backward, "backward"},
                                      {Order::Binary, "binary"},
                                      {Order::Exponential, "exponential"}}) {
                Cost cost;
                auto start = Clock::now();
                auto result = locate(positions, order, cost);
                double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                std::printf("%u,%s,%zu,%s,%s,%zu,%zu,%.3f\n", seed,
                            extended ? "extended" : "draws", positions.size() - 1, name,
                            result ? std::to_string(*result).c_str() : "unknown",
                            cost.calls, cost.nodes, ms);
                if (!result) continue;
                if (!*result || (expected && expected != result)) {
                    std::fprintf(stderr, "Inconsistent results for seed %u\n", seed);
                    return 1;
                }
                expected = result;
            }
        }
    }
}
