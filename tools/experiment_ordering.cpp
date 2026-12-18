// Prototype against 936138a's DFS. Generate baseline.cpp with
// git show 936138a:tools/solver.cpp | sed '/^int main(/,$d' > build-ordering/baseline.cpp

#include "baseline.cpp"

#include "pool_data.h"

struct Metrics {
    int up = 0, empty = 0, built = 0;
    explicit Metrics(const State& s) {
        for (auto v : s.found) up += v;
        for (const auto& col : s.col) {
            empty += col.empty();
            for (int i = 1; i < col.n; ++i) built += canStackOn(col.a[i], col.a[i-1]);
        }
    }
};

struct Branch {
    State after;
    int score;
    bool split;
};

Branch rankChild(const State& s, Metrics m, State t, int style) {
    bool split = false;
    if (t.stock.n == s.stock.n && t.found[0] == s.found[0] && t.found[1] == s.found[1] &&
        t.found[2] == s.found[2] && t.found[3] == s.found[3]) {
        for (int i = 0; i < 7; ++i) {
            int n = t.col[i].n;
            if (n && n < s.col[i].n && canStackOn(s.col[i].a[n], s.col[i].a[n-1]))
                split = true;
        }
    }
    bool draw = t.stock.n < s.stock.n;
    bool waste = t.waste.n < s.waste.n;
    bool stash = t.cell >= 0 && s.cell < 0;
    int legacy = progressScore(t);

    autoAdvance(t);
    Metrics next(t);
    int up = next.up - m.up;
    int space = next.empty - m.empty;
    int built = next.built - m.built;
    int progress = 20 * up + 7 * waste + 5 * draw + 4 * space + 2 * built;
    int clear = progress - 5 * stash - 10 * split;
    int quick = progress - 2 * stash;
    int scores[] = {legacy, clear, quick};
    return {t, scores[style], split};
}

void trial(int cohort, int seed, const State& initial, int style, int budget) {
    struct Step {
        std::vector<Branch> children;
        size_t next = 0;
    };
    std::vector<Step> path;
    std::unordered_set<uint64_t> seen;
    auto start = std::chrono::steady_clock::now();
    State s = initial;
    int nodes = 0;
    while (++nodes <= budget && !isWin(s)) {
        if (seen.insert(canonHash(s)).second) {
            auto& out = path.emplace_back().children;
            std::vector<State> kids;
            genChildren(s, kids);
            Metrics before(s);
            for (auto& t : kids) out.push_back(rankChild(s, before, t, style));
            std::stable_sort(out.begin(), out.end(), [](const Branch& a, const Branch& b) {
                return a.score > b.score;
            });
        }
        while (!path.empty() && path.back().next == path.back().children.size())
            path.pop_back();
        if (path.empty()) break;
        Step& step = path.back();
        s = step.children[step.next++].after;
    }
    bool won = nodes <= budget && isWin(s);

    int splits = 0;
    for (auto& step : path) splits += step.children[step.next - 1].split;
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("%d,%d,%d,%d,%d,%zu,%d,%.3f\n", cohort, seed, style, won,
                std::min(nodes, budget), won ? path.size() : 0, won ? splits : 0, ms);
}

int main() {
    std::puts("cohort,seed,style,won,nodes,length,splits,ms");
    int count = 0;
    for (int i = 0; count < 128; ++i) {
        if (!(kWinnablePool[i / 8] >> (i % 8) & 1)) continue;
        State initial = dealSeed(i);
        for (int j = 0; j < 3; ++j) trial(count / 64, i, initial, j, 100000);
        ++count;
    }
}
