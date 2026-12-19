// dealcheck [count] prints the original layout fingerprints. Use --full for
// field-by-field native/Wasm comparisons (see docs/dealing-experiment.md).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "game.hpp"
#include "pool_data.h"

static uint64_t fingerprint(const Game& g) {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](int v) {
        h ^= (uint64_t)(v + 1);
        h *= 1099511628211ULL;
    };
    for (const auto& pile : g.tableau) {
        for (auto card : pile) mix((int)card.suit * 13 + card.rank - 1);
        mix(99);  // column separator
    }
    for (auto card : g.stock) mix((int)card.suit * 13 + card.rank - 1);
    return h;
}

static std::string snapshot(const Game& g) {
    auto row = g.serialize();
    std::replace(row.begin(), row.end(), '\n', '|');
    for (auto word : g.rng.s) row += " " + std::to_string(word);
    return row;
}

static bool compare(Game opening, int& autoMoves) {
    if (!opening.hasSeed || opening.stock.size() != 24) return false;
    for (size_t i = 0; i < opening.tableau.size(); ++i) {
        const auto& col = opening.tableau[i];
        if (col.size() != i + 1 || col.back().rank == 1) return false;
    }

    Game played = opening;
    for (int i = 0; i < 8; ++i) {
        if (!played.apply(Move::draw())) return false;
        while (auto move = played.nextAuto()) {
            if (!played.apply(*move)) return false;
            ++autoMoves;
        }
    }
    Game resumed = opening;
    if (!resumed.deserialize(played.serialize()) || !resumed.freecellUnlocked || !resumed.hasSeed)
        return false;
    auto shared = parseSeed(std::to_string(resumed.seed));
    if (!shared || *shared != opening.seed) return false;
    resumed.dealSeeded(*shared);
    if (snapshot(resumed) != snapshot(opening)) return false;

    // The historical tool's raw RNG path reproduces the layout but loses
    // the seed. Compare all remaining fields after excluding that label.
    played.rng.seed(*shared);
    played.deal();
    if (played.hasSeed || fingerprint(played) != fingerprint(opening)) return false;
    opening.hasSeed = false;
    return snapshot(played) == snapshot(opening);
}

int main(int argc, char** argv) {
    Game g;
    if (argc < 2 || std::string_view(argv[1]) != "--full") {
        int n = argc > 1 ? std::atoi(argv[1]) : 64;
        for (int seed = 0; seed < n; ++seed) {
            g.rng.seed(seed);
            g.deal();
            std::printf("%d %016llx\n", seed, (unsigned long long)fingerprint(g));
        }
        return 0;
    }

    // Exercise the real random picker locally, outside the deterministic output.
    int autoMoves = 0;
    g.dealWinnable();
    if (!Game::inPool(g.seed) || !compare(g, autoMoves)) {
        std::fprintf(stderr, "Random deal failed at seed %u\n", g.seed);
        return 1;
    }
    autoMoves = 0;
    unsigned inPool = 0;
    for (uint32_t i = 0; i < kWinnablePoolBits + 2; ++i) {
        uint32_t seed = i <= kWinnablePoolBits ? i : UINT32_MAX;
        g.dealSeeded(seed);
        if (g.seed != seed || !compare(g, autoMoves)) {
            std::fprintf(stderr, "Deal comparison failed at seed %u\n", seed);
            return 1;
        }
        bool verified = Game::inPool(seed);
        inPool += verified;
        std::printf("%u %d %s\n", seed, verified, snapshot(g).c_str());
    }
    std::fprintf(stderr, "%u deals, %u in pool, %d automatic moves\n",
                 kWinnablePoolBits + 2, inPool, autoMoves);
    return 0;
}
