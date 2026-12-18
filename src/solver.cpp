// Iterative DFS. Only Game changes a position. The compact key is also a
// backtracking snapshot, with physical column numbers kept on the DFS stack.
#include "solver.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <utility>

namespace {
using enum PileKind;
using Order = std::array<uint8_t, 7>;

uint8_t id(Card c) { return uint8_t(int(c.suit) * 13 + c.rank - 1); }
Card card(uint8_t n) { return {Suit(n / 13), n % 13 + 1}; }

struct Key {
    // Foundation ranks, cell unlock and contents, nine pile lengths, deck.
    std::array<uint8_t, 4 + 2 + 9 + 52> bytes;

    void pack(const Game& g, Order& order) {
        auto p = bytes.begin();
        for (int n : g.foundation) *p++ = uint8_t(n);
        *p++ = g.freecellUnlocked;
        *p++ = g.freecell ? id(*g.freecell) : 52;
        auto pile = [&](const auto& cards) {
            *p++ = uint8_t(cards.size());
            for (Card c : cards) *p++ = id(c);
        };
        pile(g.stock);
        pile(g.waste);
        order = {0, 1, 2, 3, 4, 5, 6};
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            const auto& x = g.tableau[a];
            const auto& y = g.tableau[b];
            return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end(),
                                                [](Card l, Card r) { return id(l) < id(r); });
        });
        for (int i : order) pile(g.tableau[i]);
    }

    void restore(Game& g, const Order& order) const {
        auto p = bytes.begin();
        for (int& n : g.foundation) n = *p++;
        g.freecellUnlocked = *p++;
        uint8_t cell = *p++;
        g.freecell = cell == 52 ? std::nullopt : std::optional<Card>(card(cell));
        auto pile = [&](auto& cards) {
            cards.clear();
            for (int n = *p++; n; --n) cards.push_back(card(*p++));
        };
        pile(g.stock);
        pile(g.waste);
        for (int i : order) pile(g.tableau[i]);
    }
};

// Fixed bucket count avoids a full rehash in one frame. Pages keep key
// addresses stable for backtracking and release in bulk on cancellation.
struct Seen {
    struct Entry {
        Key key;
        Entry* next;
    };
    static constexpr size_t pageSize = 1024;
    std::vector<std::unique_ptr<Entry[]>> pages;
    std::vector<Entry*> buckets;
    size_t size = 0;

    explicit Seen(size_t budget) : buckets(std::clamp<size_t>(budget / 16, 1024, 131072)) {}

    const Key* insert(const Key& key) {
        uint32_t hash = 2166136261u;
        for (uint8_t b : key.bytes) hash = (hash ^ b) * 16777619u;
        auto& head = buckets[hash % buckets.size()];
        for (Entry* e = head; e; e = e->next)
            if (e->key.bytes == key.bytes) return nullptr;

        if (size % pageSize == 0) pages.emplace_back(new Entry[pageSize]);
        Entry* e = &pages.back()[size++ % pageSize];
        *e = {key, head};
        head = e;
        return &e->key;
    }
};

struct Frame {
    const Key* key;
    Order columns;
    size_t base;
};

struct Choice {
    Action action;
    int score;
};

int progress(const Game& g) {
    int score = 0;
    for (int n : g.foundation) score += 20 * n;
    for (const auto& pile : g.tableau) {
        if (pile.empty()) score += 4;
        for (size_t i = 1; i < pile.size(); ++i)
            if (Game::canStackOn(pile[i], pile[i - 1])) score += 2;
    }
    return score;
}

}  // namespace

struct Solver::Search {
    Game start, current, child;
    Style style;
    size_t budget, nodes = 0;
    Seen seen;
    std::vector<Frame> stack;
    std::vector<Action> pending, path, best;
    std::vector<Choice> choices;
    size_t verified = 0, splits = 0, bestSplits = 0;
    enum Phase { Searching, Verifying, Done } phase = Searching;
    Outcome result = Outcome::Undetermined;

    Search(const Game& g, Style s, size_t limit)
        : start(g), current(g), child(g), style(s), budget(limit), seen(limit) {
        // Older saved games bound pile lengths individually. A snapshot
        // cannot hold more than one deck across all piles.
        size_t cards = g.stock.size() + g.waste.size() + g.freecell.has_value();
        for (const auto& pile : g.tableau) cards += pile.size();
        if (cards > 52) {
            phase = Done;
            return;
        }
        start.settle();
        current = start;
    }

    // Generate legal physical actions. Empty destinations are equivalent,
    // and moving an entire column into an empty slot only permutes columns.
    void generate() {
        choices.clear();
        bool refining = result == Outcome::Solved;
        auto offer = [&](Action a, bool split = false) {
            child = current;
            if (!child.apply(a)) return;
            child.settle();
            int score = progress(child);
            if (a.from == Waste) score += 7;
            if (a.from == Stock) score += 5;
            if (a.to == FreeCell) score -= refining ? 2 : 5;
            if (split && !refining) score -= 10;
            choices.push_back({a, score});
        };
        auto move = [&](PileKind from, int col, int count, Card first, bool split) {
            if (count == 1 && current.foundationReady(first))
                offer({from, col, 1, Foundation, -1});
            bool triedEmpty = false;
            for (int dest = 0; dest < 7; ++dest) {
                if (dest == col || !current.canDropOnColumn(first, dest)) continue;
                if (current.tableau[dest].empty()) {
                    if (triedEmpty || (col >= 0 && count == int(current.tableau[col].size())))
                        continue;
                    triedEmpty = true;
                }
                offer({from, col, count, Tableau, dest}, split);
            }
            if (count == 1 && from != FreeCell && current.freecellUnlocked && !current.freecell)
                offer({from, col, 1, FreeCell, -1}, split);
        };
        for (int i = 0; i < 7; ++i) {
            const auto& pile = current.tableau[i];
            for (int j = int(pile.size()) - 1; j >= 0; --j) {
                bool split = j > 0 && Game::canStackOn(pile[j], pile[j - 1]);
                move(Tableau, i, int(pile.size()) - j, pile[j], split);
                if (!split) break;
            }
        }
        if (!current.waste.empty()) move(Waste, -1, 1, current.waste.back(), false);
        if (current.freecell) move(FreeCell, -1, 1, *current.freecell, false);
        if (!current.stock.empty()) offer({Stock, -1, 0, Waste, -1});

        // Stable ties in generation order. Pop the best choice first.
        std::stable_sort(choices.begin(), choices.end(),
                         [](auto& a, auto& b) { return a.score > b.score; });
        for (auto it = choices.rbegin(); it != choices.rend(); ++it)
            pending.push_back(it->action);
    }

    void acceptWin() {
        phase = Done;
        if (result == Outcome::Solved) {
            auto cost = [&](size_t breaks, size_t steps) {
                return style == Style::Clear ? std::pair{breaks, steps} : std::pair{steps, breaks};
            };
            if (cost(splits, path.size()) < cost(bestSplits, best.size())) best = std::move(path);
            return;
        }

        result = Outcome::Solved;
        best = std::move(path);
        bestSplits = splits;
        if (best.empty() || nodes == budget) return;

        // A second ordering tolerates splitting runs to make faster progress.
        // On 128 pool deals a 6,000-node cap retained the same improvements
        // at less than half the extra search cost. Keep the verified win.
        size_t extra = std::min({nodes * 2, size_t{6000}, budget - nodes});
        budget = nodes + extra;
        seen = Seen(extra);
        stack.clear();
        pending.clear();
        path.clear();
        verified = splits = 0;
        current = start;
        phase = Searching;
    }

    void advance() {
        if (phase == Verifying) {
            if (verified == path.size()) {
                if (current.won()) acceptWin();
                else phase = Done;
                return;
            }
            Action a = path[verified++];
            if (a.from == Tableau && a.to != Foundation) {
                const auto& pile = current.tableau[a.col];
                int j = int(pile.size()) - a.count;
                if (j > 0 && Game::canStackOn(pile[j], pile[j - 1])) ++splits;
            }
            if (current.apply(a)) current.settle();
            else phase = Done;
            return;
        }

        if (!stack.empty() && stack.back().base == pending.size()) {
            stack.pop_back();
            if (stack.empty()) {
                if (result != Outcome::Solved) result = Outcome::Unsolvable;
                phase = Done;
            } else {
                path.pop_back();
            }
            return;
        }
        if (nodes >= budget) {
            phase = Done;
            return;
        }
        ++nodes;
        if (!stack.empty()) {
            const auto& parent = stack.back();
            parent.key->restore(current, parent.columns);
            Action a = pending.back();
            pending.pop_back();
            if (!current.apply(a)) {
                phase = Done;
                return;
            }
            path.push_back(a);
            current.settle();
        }
        if (current.won()) {
            current = start;
            phase = Verifying;
            return;
        }
        Key key{};
        Order order;
        key.pack(current, order);
        if (auto* stored = seen.insert(key)) {
            stack.push_back({stored, order, pending.size()});
            generate();
        } else {
            path.pop_back();
        }
    }
};

Solver::Solver(const Game& g, Style style, size_t budget)
    : search(std::make_unique<Search>(g, style, budget)) {}
Solver::~Solver() = default;

bool Solver::step(int milliseconds) {
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::milliseconds(milliseconds);
    while (search->phase != Search::Done) {
        search->advance();
        if (milliseconds > 0 && Clock::now() >= end) break;
    }
    return search->phase == Search::Done;
}

Outcome Solver::outcome() const {
    return search->phase == Search::Done ? search->result : Outcome::Undetermined;
}
size_t Solver::nodes() const { return search->nodes; }
const std::vector<Action>& Solver::path() const {
    static const std::vector<Action> empty;
    return outcome() == Outcome::Solved ? search->best : empty;
}
