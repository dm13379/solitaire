#include <cstdio>

#include "game.hpp"

#define CHECK(...) do {                                                      \
    if (!(__VA_ARGS__)) {                                                   \
        std::printf("FAIL line %d: %s\n", __LINE__, #__VA_ARGS__);          \
        return 1;                                                           \
    }                                                                       \
} while (0)

int main() {
    CHECK(parseSeed("0") == 0);
    CHECK(parseSeed("4294967295") == UINT32_MAX);
    CHECK(!Game::inPool(UINT32_MAX));
    for (auto input : {"", "-1", "+1", "3.5", "1a", "4294967296"})
        CHECK(!parseSeed(input));

    Game g;
    g.dealSeeded(UINT32_MAX);
    auto opening = g.serialize();
    g.deal();
    CHECK(!g.hasSeed);
    auto legacy = g.serialize();
    CHECK(g.deserialize(opening) && g.hasSeed && g.seed == UINT32_MAX);
    CHECK(g.deserialize(legacy) && !g.hasSeed);
    g.dealSeeded(0);
    CHECK(g.deserialize(g.serialize()) && g.hasSeed && g.seed == 0);

    using enum PileKind;
    const Card top = g.stock[21];
    CHECK(g.apply(Move::draw()));
    CHECK(g.waste.size() == 3 && g.waste.back().rank == top.rank && g.waste.back().suit == top.suit);
    CHECK(!g.apply({{Waste}, {FreeCell}}));
    for (int i = 1; i < 8; ++i) CHECK(g.apply(Move::draw()));
    auto exhausted = g.serialize();
    CHECK(!g.apply(Move::draw()) && g.serialize() == exhausted);
    CHECK(g.apply({{Waste}, {FreeCell}}));
    CHECK(!g.apply({{Waste}, {FreeCell}}));

    // Move the black king with its queen, then force it up while the
    // other red jack still prevents automatic play.
    using enum Suit;
    for (auto& col : g.tableau) col.clear();
    g.foundation = {10, 10, 12, 12};
    g.freecell = Card{Clubs, 13};
    g.waste = {{Diamonds, 12}};
    g.tableau[0] = {{Hearts, 11}, {Spades, 13}, {Hearts, 12}};
    g.tableau[1] = {{Diamonds, 11}, {Diamonds, 13}};
    g.tableau[2] = {{Hearts, 13}};
    CHECK(g.apply({{FreeCell}, {Tableau, 3}}));
    auto before = g.serialize();
    CHECK(!g.apply({{Tableau, 0}, {Tableau, 4}, 3}));
    CHECK(!g.apply({{Tableau, 0}, {FreeCell}, 2}));
    CHECK(!g.apply({{Tableau, 0}, {Foundation}}));
    CHECK(g.serialize() == before);
    CHECK(g.apply({{Tableau, 0}, {Tableau, 4}, 2}));
    auto collect = [&](Pile from) {
        auto move = g.nextAuto();
        return move && move->from == from && g.apply(*move);
    };
    CHECK(collect({Tableau, 0}));
    CHECK(collect({Tableau, 4}));
    CHECK(collect({Tableau, 2}));
    CHECK(!g.nextAuto());
    CHECK(g.apply({{Tableau, 4}, {Foundation}}));
    CHECK(g.apply({{Tableau, 1}, {FreeCell}}));
    CHECK(collect({Tableau, 1}));
    CHECK(collect({Waste}));
    CHECK(collect({Tableau, 3}));
    CHECK(collect({FreeCell}));
    CHECK(g.won());
}
