#include "game.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <random>
#include <sstream>

#include "pool_data.h"  // embedded bitmap of proven-winnable seeds

std::optional<uint32_t> parseSeed(std::string_view text) {
    if (text.empty()) return std::nullopt;
    uint32_t seed;
    const char* end = text.data() + text.size();
    auto [ptr, error] = std::from_chars(text.data(), end, seed);
    if (error != std::errc{} || ptr != end) return std::nullopt;
    return seed;
}

Game::Game() {
    rng.seed(std::random_device{}());
    deal();
}

void Game::deal() {
    hasSeed = false;
    seed = 0;
    std::vector<Card> deck;
    deck.reserve(52);
    for (int s = 0; s < 4; ++s)
        for (int r = 1; r <= 13; ++r) deck.push_back(Card{static_cast<Suit>(s), r});

    // Reshuffle until no column's exposed (bottom-most, playable) card is an Ace,
    // matching the original's deal generator avoiding exposed opening Aces.
    for (;;) {
        // Portable Fisher-Yates (deterministic across platforms; std::shuffle is
        // implementation-defined and would not reproduce a seed's deal in wasm).
        for (int i = (int)deck.size() - 1; i > 0; --i) {
            uint64_t j = rng.bounded((uint64_t)i + 1);
            std::swap(deck[i], deck[(size_t)j]);
        }
        bool exposedAce = false;
        // Columns get 1..7 cards; the last dealt card of a column is the exposed one.
        int idx = 0;
        for (int col = 0; col < 7 && !exposedAce; ++col) {
            idx += (col + 1);
            if (deck[idx - 1].rank == 1) exposedAce = true;
        }
        if (!exposedAce) break;
    }

    for (auto& c : tableau) c.clear();
    stock.clear();
    waste.clear();
    foundation = {0, 0, 0, 0};
    freecell.reset();
    freecellUnlocked = false;

    int idx = 0;
    for (int col = 0; col < 7; ++col)
        for (int n = 0; n <= col; ++n) tableau[col].push_back(deck[idx++]);
    while (idx < 52) stock.push_back(deck[idx++]);
}

bool Game::inPool(uint32_t seed) {
    return seed < kWinnablePoolBits && ((kWinnablePool[seed >> 3] >> (seed & 7)) & 1u);
}

void Game::dealWinnable() {
    // Pool entries are seed values in [0, kWinnablePoolBits); a set bit means the
    // solver proved that seed's deal winnable. We only randomize *which* entry to
    // play -- a process-lifetime picker seeded from the random device, with all 256
    // bits filled (the same full-state path on-demand generation would use). The
    // chosen seed then reproduces its proven-winnable deal deterministically.
    static Xoshiro256ss picker = [] {
        std::random_device rd;
        auto word = [&] { return ((uint64_t)rd() << 32) ^ (uint64_t)rd(); };
        Xoshiro256ss x;
        x.seedState(word(), word(), word(), word());
        return x;
    }();

    uint32_t seed;
    do {
        seed = (uint32_t)picker.bounded(kWinnablePoolBits);
    } while (!inPool(seed));

    dealSeeded(seed);
}

void Game::dealSeeded(uint32_t s) {
    rng.seed(s);
    deal();
    seed = s;
    hasSeed = true;
}

int Game::draw3() {
    int n = 0;
    for (; n < 3 && !stock.empty(); ++n) {
        waste.push_back(stock.back());
        stock.pop_back();
    }
    if (stock.empty()) freecellUnlocked = true;
    return n;
}

std::span<const Card> Game::movable(Pile from, int count) const {
    if (count < 1) return {};
    switch (from.kind) {
        case PileKind::Tableau:
            if (from.col < 0 || from.col >= (int)tableau.size()) return {};
            if (!grabbable(from.col, (int)tableau[from.col].size() - count)) return {};
            return std::span{tableau[from.col]}.last(count);
        case PileKind::Waste:
            if (count != 1 || waste.empty()) return {};
            return {&waste.back(), 1};
        case PileKind::FreeCell:
            if (count != 1 || !freecellUnlocked || !freecell) return {};
            return {&*freecell, 1};
        default:
            return {};
    }
}

bool Game::apply(Move move) {
    const auto [from, to, count] = move;
    if (from.kind == PileKind::Stock)
        return to.kind == PileKind::Waste && count == 1 && !stock.empty() && draw3() > 0;

    auto cards = movable(from, count);
    if (cards.empty()) return false;
    const Card first = cards.front();
    switch (to.kind) {
        case PileKind::Tableau:
            if (to.col < 0 || to.col >= (int)tableau.size() || from == to ||
                !canDropOnColumn(first, to.col)) return false;
            tableau[to.col].insert(tableau[to.col].end(), cards.begin(), cards.end());
            break;
        case PileKind::FreeCell:
            if (count != 1 || !freecellUnlocked || freecell) return false;
            freecell = first;
            break;
        case PileKind::Foundation:
            if (count != 1 || !foundationReady(first)) return false;
            foundation[(int)first.suit] = first.rank;
            break;
        default:
            return false;
    }
    if (from.kind == PileKind::FreeCell) {
        freecell.reset();
    } else {
        auto& source = from.kind == PileKind::Waste ? waste : tableau[from.col];
        source.resize(source.size() - count);
    }
    return true;
}

bool Game::won() const {
    return foundation[0] == 13 && foundation[1] == 13 && foundation[2] == 13 && foundation[3] == 13;
}

bool Game::canStackOn(Card moving, Card onto) {
    return moving.rank == onto.rank - 1 && isRed(moving.suit) != isRed(onto.suit);
}

bool Game::grabbable(int col, int idx) const {
    const auto& pile = tableau[col];
    if (idx < 0 || idx >= static_cast<int>(pile.size())) return false;
    for (int i = idx; i + 1 < static_cast<int>(pile.size()); ++i)
        if (!canStackOn(pile[i + 1], pile[i])) return false;
    return true;
}

bool Game::canDropOnColumn(Card first, int col) const {
    const auto& pile = tableau[col];
    if (pile.empty()) return true;  // any card or run may fill an empty column
    return canStackOn(first, pile.back());
}

bool Game::foundationReady(Card c) const {
    return foundation[static_cast<int>(c.suit)] == c.rank - 1;
}

int Game::minOppositeColorInPlay(Suit s) const {
    int best = std::numeric_limits<int>::max();
    bool red = isRed(s);
    for (int i = 0; i < 4; ++i) {
        Suit os = static_cast<Suit>(i);
        if (isRed(os) == red) continue;       // same color, skip
        if (foundation[i] >= 13) continue;     // that suit fully on foundation
        best = std::min(best, foundation[i] + 1);  // smallest such card still in play
    }
    return best;
}

bool Game::autoEligible(Card c) const {
    if (!foundationReady(c)) return false;
    // Aces and twos are always safe once foundation-ready: an ace holds nothing,
    // and the only card a two can hold is an ace -- which always auto-advances
    // and so never needs to sit on the two. (Threes and up stay conservative,
    // since a two can be stuck in play while its ace isn't up yet.)
    if (c.rank <= 2) return true;
    int m = minOppositeColorInPlay(c.suit);
    if (m == std::numeric_limits<int>::max()) return true;  // nothing left to hold
    // Keep this card while an opposite-color card of rank (c.rank - 1) is still
    // in play (it could be stacked on this card); otherwise it is safe to send up.
    return c.rank <= m;
}

// Each card serializes to an int 0..51 (suit*13 + rank-1).
static int cardId(Card c) { return (int)c.suit * 13 + (c.rank - 1); }
static Card cardFromId(int id) { return Card{(Suit)(id / 13), id % 13 + 1}; }

std::string Game::serialize() const {
    std::ostringstream o;
    o << "v1\n";
    o << "F " << foundation[0] << ' ' << foundation[1] << ' ' << foundation[2] << ' '
      << foundation[3] << '\n';
    o << "U " << (freecellUnlocked ? 1 : 0) << '\n';
    o << "C " << (freecell ? cardId(*freecell) : -1) << '\n';
    auto pile = [&](const char* tag, const std::vector<Card>& v) {
        o << tag << ' ' << v.size();
        for (const auto& c : v) o << ' ' << cardId(c);
        o << '\n';
    };
    pile("S", stock);
    pile("W", waste);
    for (int i = 0; i < 7; ++i) {
        o << 'T' << i << ' ' << tableau[i].size();
        for (const auto& c : tableau[i]) o << ' ' << cardId(c);
        o << '\n';
    }
    if (hasSeed) o << "R " << seed << '\n';
    return o.str();
}

bool Game::deserialize(const std::string& s) {
    std::istringstream in(s);
    std::string tag;
    if (!(in >> tag) || tag != "v1") return false;

    std::array<int, 4> f{};
    int u = 0, c = -1;
    in >> tag >> f[0] >> f[1] >> f[2] >> f[3];
    in >> tag >> u;
    in >> tag >> c;

    auto readPile = [&](std::vector<Card>& v) {
        v.clear();
        int n = -1;
        if (!(in >> tag >> n) || n < 0 || n > 52) return false;
        for (int i = 0; i < n; ++i) {
            int id = -1;
            if (!(in >> id) || id < 0 || id > 51) return false;
            v.push_back(cardFromId(id));
        }
        return true;
    };

    std::vector<Card> s2, w2, t2[7];
    if (!readPile(s2) || !readPile(w2)) return false;
    for (int i = 0; i < 7; ++i)
        if (!readPile(t2[i])) return false;
    if (in.fail()) return false;

    foundation = f;
    freecellUnlocked = (u != 0);
    freecell = (c >= 0 && c <= 51) ? std::optional<Card>(cardFromId(c)) : std::nullopt;
    stock = std::move(s2);
    waste = std::move(w2);
    for (int i = 0; i < 7; ++i) tableau[i] = std::move(t2[i]);

    // Optional trailer (absent in saves written before restart existed): the
    // seed this deal came from, so Restart can reproduce the opening.
    std::string value;
    auto saved = (in >> tag >> value && tag == "R") ? parseSeed(value) : std::nullopt;
    hasSeed = saved.has_value();
    seed = saved.value_or(0);
    return true;
}

std::optional<AutoSource> Game::findAutoMove() const {
    for (int col = 0; col < 7; ++col)
        if (!tableau[col].empty() && autoEligible(tableau[col].back()))
            return AutoSource{PileKind::Tableau, col, tableau[col].back()};
    if (!waste.empty() && autoEligible(waste.back()))
        return AutoSource{PileKind::Waste, -1, waste.back()};
    if (freecell && autoEligible(*freecell))
        return AutoSource{PileKind::FreeCell, -1, *freecell};
    return std::nullopt;
}

std::optional<Move> Game::nextAuto() const {
    if (auto src = findAutoMove()) return Move{{src->kind, src->col}, {PileKind::Foundation}};
    return std::nullopt;
}
