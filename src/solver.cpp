#include "search.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <string_view>

namespace {

bool settle(Game& g) {
    while (auto m = g.nextAuto())
        if (!g.apply(*m)) return false;
    return true;
}

int cardId(Card c) { return (int)c.suit * 13 + c.rank - 1; }

// Saved games may predate the solver. Its key requires one complete deck.
bool completeDeck(const Game& g) {
    std::array<int, 52> counts{};
    for (int s = 0; s < 4; ++s) {
        if (g.foundation[s] < 0 || g.foundation[s] > 13) return false;
        for (int rank = 0; rank < g.foundation[s]; ++rank) ++counts[13 * s + rank];
    }
    for (const auto& col : g.tableau)
        for (Card c : col) ++counts[cardId(c)];
    for (Card c : g.stock) ++counts[cardId(c)];
    for (Card c : g.waste) ++counts[cardId(c)];
    if (g.freecell) ++counts[cardId(*g.freecell)];
    return std::all_of(counts.begin(), counts.end(), [](int n) { return n == 1; });
}

bool rearranges(const Game& g, Move m) {
    if (m.to.kind == PileKind::Foundation) return false;
    if (m.from.kind == PileKind::FreeCell) return true;
    if (m.from.kind != PileKind::Tableau) return false;
    int i = m.from.col;
    int below = (int)g.tableau[i].size() - m.count - 1;
    return below < 0 || g.grabbable(i, below);
}

std::vector<Move> choices(const Game& g) {
    using enum PileKind;
    std::vector<Move> moves;
    auto offer = [&](Pile from, Card first, int count, bool whole) {
        if (count == 1) {
            if (g.foundationReady(first)) moves.push_back({from, {Foundation}});
            if (g.freecellUnlocked && !g.freecell) moves.push_back({from, {FreeCell}});
        }
        bool triedEmpty = false;
        for (int dst = 0; dst < 7; ++dst) {
            if (from.col == dst || !g.canDropOnColumn(first, dst)) continue;
            if (g.tableau[dst].empty()) {
                // Empty columns are interchangeable. Moving an entire column
                // to an empty space only permutes the columns.
                if (whole || triedEmpty) continue;
                triedEmpty = true;
            }
            moves.push_back({from, {Tableau, dst}, count});
        }
    };
    for (int src = 0; src < 7; ++src) {
        const auto& col = g.tableau[src];
        for (int i = (int)col.size() - 1; i >= 0 && g.grabbable(src, i); --i)
            offer({Tableau, src}, col[i], (int)col.size() - i, i == 0);
    }
    if (!g.waste.empty()) offer({Waste}, g.waste.back(), 1, false);
    if (g.freecellUnlocked && g.freecell) offer({FreeCell}, *g.freecell, 1, false);
    if (!g.stock.empty()) moves.push_back(Move::draw());

    // Prefer progress over breaking an existing run or using the last free slot.
    auto priority = [&](Move m) {
        if (m.to.kind == Foundation) return 7;
        if (m.from.kind == Stock) return 2;
        if (m.from.kind == Tableau) {
            int col = m.from.col;
            int below = (int)g.tableau[col].size() - m.count - 1;
            if (below >= 0) {
                if (g.grabbable(col, below)) return 0;
                if (g.foundationReady(g.tableau[col][below])) return 6;
                if (m.to.kind == FreeCell || g.tableau[m.to.col].empty()) return 3;
                return 5;
            }
            return m.to.kind == Tableau ? 4 : 0;
        }
        if (m.to.kind == Tableau && !g.tableau[m.to.col].empty()) return 5;
        return m.from.kind == Waste ? 3 : 1;
    };
    std::stable_sort(moves.begin(), moves.end(), [&](Move a, Move b) {
        return priority(a) > priority(b);
    });
    return moves;
}

}  // namespace

bool Positions::insert(const Game& g) {
    // Each card names its immediate predecessor (1..52) or a pile root.
    // Foundation cards are zero. Shared tableau roots identify precisely
    // column permutations; frames retain the physical columns for playback.
    Key key{};
    auto pile = [&](const std::vector<Card>& cards, char parent) {
        for (Card c : cards) {
            int i = cardId(c);
            key[i] = parent;
            parent = (char)(i + 1);
        }
    };
    for (const auto& col : g.tableau) pile(col, 53);
    pile(g.stock, 54);
    pile(g.waste, 55);
    if (g.freecell) key[cardId(*g.freecell)] = 56;
    key[52] = char(g.freecellUnlocked);

    size_t hash = std::hash<std::string_view>{}({key.data(), key.size()});
    uint32_t& head = heads[hash % heads.size()];
    for (uint32_t link = head; link; ) {
        uint32_t i = link - 1;
        const Entry& entry = blocks[i / blockSize][i % blockSize];
        if (entry.key == key) return false;
        link = entry.previous;
    }
    if (count % blockSize == 0) blocks.emplace_back(new Entry[blockSize]);
    blocks.back()[count % blockSize] = {key, head};
    head = ++count;
    return true;
}

void Positions::clear() {
    heads.fill(0);
    blocks.clear();
    count = 0;
}

Search::Search(const Game& g, size_t limit) : start(g), board(g), budget(limit) {
    if (!completeDeck(g)) status = SolveStatus::Undetermined;
}

void Search::advance() {
    if (!stack.empty() && stack.back().next == stack.back().moves.size()) {
        stack.pop_back();
        if (stack.empty()) {
            // A quick pass avoids chains of rearrangements. Only exhaustion
            // of a fresh unrestricted search constitutes a proof.
            if (restricted) {
                restricted = false;
                seen.clear();
                board = start;
            } else status = SolveStatus::Unsolvable;
        }
        return;
    }
    if (nodes >= budget) {
        status = SolveStatus::Undetermined;
        return;
    }
    bool rearranged = false;
    if (!stack.empty()) {
        Frame& f = stack.back();
        Move m = f.moves[f.next++];
        rearranged = restricted && rearranges(f.state, m);
        if (rearranged && f.rearranged) return;
        board = f.state;
        if (!board.apply(m)) {
            status = SolveStatus::Undetermined;
            return;
        }
    }
    ++nodes;
    if (!settle(board)) status = SolveStatus::Undetermined;
    else if (board.won()) status = SolveStatus::Solved;
    else if (seen.insert(board)) stack.push_back({board, choices(board), 0, rearranged});
}

std::vector<Move> Search::path() const {
    std::vector<Move> moves;
    moves.reserve(stack.size());
    for (const auto& frame : stack) moves.push_back(frame.moves[frame.next - 1]);
    return moves;
}

bool Search::verify(const std::vector<Move>& moves) const {
    Game g = start;
    if (!settle(g)) return false;
    for (Move m : moves)
        if (!g.apply(m) || !settle(g)) return false;
    return g.won();
}

Solver::Solver(const Game& g, size_t budget) : search(std::make_unique<Search>(g, budget)) {}
Solver::~Solver() = default;

SolveStatus Solver::step(double milliseconds) {
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    if (!search) return result;
    unsigned ticks = 0;
    while (search->status == SolveStatus::Searching) {
        search->advance();
        // Reading the browser clock crosses the Wasm/JS boundary.
        if (milliseconds > 0 && ++ticks % 16 == 0 &&
            std::chrono::duration<double, std::milli>(Clock::now() - start).count() >= milliseconds)
            break;
    }
    result = search->status;
    visited = search->nodes;
    if (result == SolveStatus::Solved) {
        auto path = search->path();
        if (search->verify(path)) moves = std::move(path);
        else result = SolveStatus::Undetermined;
    }
    if (result != SolveStatus::Searching) search.reset();
    return result;
}
