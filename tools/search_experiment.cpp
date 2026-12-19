// Compare path recording and scheduling on the same deals and DFS cursor.
#include "search.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {

using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void require(bool ok) {
    if (!ok) {
        std::fprintf(stderr, "Search experiment: invalid position, path or outcome mismatch\n");
        std::exit(1);
    }
}

Game deal(uint32_t seed) {
    Game g;
    g.dealSeeded(seed);
    return g;
}

void play(Game& g, Move move) {
    require(g.apply(move));
    while (auto automatic = g.nextAuto()) require(g.apply(*automatic));
}

struct Result {
    SolveStatus status;
    size_t nodes;
    std::vector<Move> moves;
    bool operator==(const Result&) const = default;
};

struct Link {
    size_t parent;
    Move move;
};

// Each accepted state gets a parent pointer and incoming move. The competing
// recorder just reads the selected child on each live DFS frame at victory.
Result record(const Game& g, bool parents) {
    auto start = Clock::now();
    auto cursor = std::make_unique<Search>(g, 2000000);
    std::vector<Link> links;
    std::vector<size_t> ancestry;
    size_t peak = 0;
    while (cursor->status == SolveStatus::Searching) {
        auto& stack = cursor->stack;
        size_t depth = stack.size();
        cursor->advance();
        if (!parents || !depth) continue;
        if (stack.size() < depth) {
            if (depth == 1) links.clear();  // unrestricted restart
            else ancestry.pop_back();
        } else if (stack.size() > depth || cursor->status == SolveStatus::Solved) {
            const auto& from = stack[depth - 1];
            links.push_back({ancestry.empty() ? 0 : ancestry.back(), from.moves[from.next - 1]});
            ancestry.push_back(links.size());
            peak = std::max(peak, links.capacity() * sizeof(Link) + ancestry.capacity() * sizeof(size_t));
        }
    }
    Result result{cursor->status, cursor->nodes, {}};
    if (result.status == SolveStatus::Solved) {
        if (parents) {
            size_t index = ancestry.empty() ? 0 : ancestry.back();
            for (; index; index = links[index - 1].parent)
                result.moves.push_back(links[index - 1].move);
            std::reverse(result.moves.begin(), result.moves.end());
        } else result.moves = cursor->path();
        require(cursor->verify(result.moves));
    }
    std::printf(" %s=%.3fms/+%zuB", parents ? "parents" : "stack", elapsed(start), peak);
    return result;
}

const char* outcome(SolveStatus s) {
    if (s == SolveStatus::Solved) return "won";
    if (s == SolveStatus::Unsolvable) return "exhausted";
    return "unknown";
}

void compare(const Game& g, const char* from) {
    std::printf("%u/%s", g.seed, from);
    Result stack = record(g, false);
    require(record(g, true) == stack);
    std::printf(" %s %zu visits %zu moves\n", outcome(stack.status), stack.nodes, stack.moves.size());
}

// Back-to-back callbacks isolate solver cost. The cancellation deadline is a
// scheduled input, measured at the first event-loop opportunity after 25 ms.
Result schedule(const Game& g, int ms) {
    auto start = Clock::now();
    Solver solver(g);
    double longest = elapsed(start);
    while (solver.status() == SolveStatus::Searching) {
        auto call = Clock::now();
        solver.step(ms);
        longest = std::max(longest, elapsed(call));
    }
    double total = elapsed(start);
    auto input = Clock::now() + std::chrono::milliseconds(25);
    auto cancel = std::make_unique<Solver>(g);
    while (cancel->status() == SolveStatus::Searching && Clock::now() < input)
        cancel->step(ms);
    double wait = elapsed(input);
    bool active = cancel->status() == SolveStatus::Searching;
    auto release = Clock::now();
    cancel.reset();
    std::printf("%u/%dms total=%.3fms max=%.3fms input=%.3fms %s=%.3fms\n",
                g.seed, ms, total, longest, wait, active ? "cancel" : "already-finished", elapsed(release));
    return {solver.status(), solver.nodes(), solver.solution()};
}

void survey(bool restricted, size_t budget) {
    std::vector<size_t> lengths;
    size_t unresolved = 0, peak = 0;
    for (uint32_t seed = 0; seed < 128; ++seed) {
        if (!Game::inPool(seed)) continue;
        auto cursor = std::make_unique<Search>(deal(seed), budget);
        cursor->restricted = restricted;
        while (cursor->status == SolveStatus::Searching) {
            cursor->advance();
            peak = std::max(peak, cursor->stack.size());
        }
        if (cursor->status == SolveStatus::Solved) {
            auto path = cursor->path();
            require(cursor->verify(path));
            lengths.push_back(path.size());
        } else {
            require(cursor->status == SolveStatus::Undetermined);
            ++unresolved;
        }
    }
    std::sort(lengths.begin(), lengths.end());
    size_t n = lengths.size();
    require(n > 0);
    double median = (lengths[(n - 1) / 2] + lengths[n / 2]) / 2.0;
    std::printf("%s/%zu won=%zu unknown=%zu median=%.1f longest=%zu depth=%zu\n",
                restricted ? "two-pass" : "plain", budget, n, unresolved, median, lengths.back(), peak);
}

}  // namespace

int main() {
    survey(false, 20000);
    survey(true, 20000);
    survey(true, 2000000);
    for (uint32_t seed : {6, 19, 21, 78, 97, 98, 71}) compare(deal(seed), "deal");
    for (uint32_t seed : {8, 16}) {
        Game g = deal(seed);
        while (!g.stock.empty()) play(g, Move::draw());
        compare(g, "stock-empty");
        if (seed == 8) {
            play(g, {{PileKind::Waste}, {PileKind::FreeCell}});
            compare(g, "cell-occupied");
        }
    }
    for (uint32_t seed : {97, 71}) {
        Game g = deal(seed);
        auto single = schedule(g, 0);
        for (int slice : {1, 4, 8}) require(schedule(g, slice) == single);
    }
}
