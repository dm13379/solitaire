// Build with src/game.cpp and -std=c++20 -O2 -Isrc.
#include "game.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {
using Clock = std::chrono::steady_clock;

// Model the old solver's 24-slot piles, without duplicating any game rules.
struct Compact {
    struct Pile {
        uint8_t cards[24]{};
        uint8_t n = 0;
    } piles[9];
    uint8_t foundation[4]{};
    int cell = -1;

    explicit Compact(const Game& g) {
        auto id = [](Card c) { return int(c.suit) * 13 + c.rank - 1; };
        auto save = [&](Pile& p, const std::vector<Card>& v) {
            for (auto c : v) p.cards[p.n++] = uint8_t(id(c));
        };
        for (int i = 0; i < 7; ++i) save(piles[i], g.tableau[i]);
        save(piles[7], g.stock);
        save(piles[8], g.waste);
        for (int i = 0; i < 4; ++i) foundation[i] = uint8_t(g.foundation[i]);
        if (g.freecell) cell = id(*g.freecell);
    }

    void load(Game& g) const {
        auto card = [](int v) { return Card{Suit(v / 13), v % 13 + 1}; };
        auto restore = [&](const Pile& p, std::vector<Card>& v) {
            v.clear();
            for (int i = 0; i < p.n; ++i) v.push_back(card(p.cards[i]));
        };
        for (int i = 0; i < 7; ++i) restore(piles[i], g.tableau[i]);
        restore(piles[7], g.stock);
        restore(piles[8], g.waste);
        for (int i = 0; i < 4; ++i) g.foundation[i] = foundation[i];
        g.freecellUnlocked = g.stock.empty();
        g.freecell = cell < 0 ? std::nullopt : std::optional{card(cell)};
    }
};

size_t bytes(const Game& g) {
    auto n = g.stock.capacity() + g.waste.capacity();
    for (auto& p : g.tableau) n += p.capacity();
    return sizeof g + n * sizeof(Card);
}

void measure(const char* label, size_t count, auto run) {
    constexpr int repeats = 128;
    auto start = Clock::now();
    unsigned sum = 0;
    for (int r = 0; r < repeats; ++r) sum += run(r);
    double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
    std::printf("%s %.1f ns/op checksum %u\n", label, ns / repeats / count, sum);
}
}  // namespace

int main() {
    constexpr Action draw{PileKind::Stock, -1, 0, PileKind::Waste, -1};
    std::vector<Game> positions;
    std::vector<Compact> packed;
    size_t total = 0;
    Game g;
    for (uint32_t seed = 0; positions.size() < 512 * 9; ++seed) {
        if (!Game::inPool(seed)) continue;
        g.dealSeeded(seed);
        for (;;) {
            positions.push_back(g);
            total += bytes(positions.back());
            packed.emplace_back(g);
            auto check = g;
            packed.back().load(check);
            if (check.serialize() != g.serialize()) return 1;
            if (g.stock.empty()) break;
            if (!g.apply(draw)) return 1;
            g.settle();
        }
    }
    size_t n = positions.size();
    std::printf("%zu snapshots, mean Game bytes %.1f, Compact %zu, Action %zu\n",
                n, double(total) / n, sizeof(Compact), sizeof(Action));

    std::vector<Game> copies;
    copies.reserve(n);
    auto fresh = [&](size_t r) {
        copies.clear();
        for (auto& p : positions) copies.push_back(p);
        return copies[r].waste.size();
    };
    fresh(0);
    measure("Game copy construct + destroy", n, fresh);
    measure("Game reuse", n, [&](size_t r) {
        for (size_t i = 0; i < n; ++i) copies[i] = positions[i];
        return copies[r].waste.size();
    });
    auto compactCopies = std::vector<Compact>(n, packed.front());
    measure("Compact copy", n, [&](size_t r) {
        for (size_t i = 0; i < n; ++i) compactCopies[i] = packed[i];
        return compactCopies[r].piles[8].n;
    });
    for (size_t i = 0; i < n; ++i) {
        compactCopies[i].load(copies[i]);
        if (copies[i].serialize() != positions[i].serialize()) return 1;
    }
    measure("Game to Compact", n, [&](size_t r) {
        for (size_t i = 0; i < n; ++i) compactCopies[i] = Compact(positions[i]);
        return compactCopies[r].piles[8].n;
    });
    measure("Compact to reused Game", n, [&](size_t r) {
        for (size_t i = 0; i < n; ++i) compactCopies[i].load(copies[i]);
        return copies[r].waste.size();
    });
    for (size_t i = 0; i < n; ++i)
        if (copies[i].serialize() != positions[i].serialize()) return 1;

    measure("Replay draw + settle (including opening assignment)", n / 9 * 8, [&](size_t) {
        unsigned sum = 0;
        for (size_t i = 0; i < n; i += 9) {
            g = positions[i];
            for (int j = 0; j < 8; ++j) {
                if (!g.apply(draw)) std::abort();
                g.settle();
            }
            sum += unsigned(g.waste.size());
        }
        return sum;
    });
}
