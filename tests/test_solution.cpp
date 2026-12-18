#include "analysis.hpp"
#include "solver.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);     \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

using P = PileKind;
constexpr Action draw{P::Stock, -1, 0, P::Waste, -1};
constexpr size_t budget = 2000000;

// Independent integer shuffle vectors, in deal order (stock draws from the back).
static void checkOpening(uint32_t seed, const std::vector<int>& expected) {
    Game g;
    g.dealSeeded(seed);
    std::vector<int> cards;
    for (const auto& column : g.tableau)
        for (Card c : column) cards.push_back(int(c.suit) * 13 + c.rank - 1);
    for (Card c : g.stock) cards.push_back(int(c.suit) * 13 + c.rank - 1);
    CHECK(cards == expected);
}

static void sharedDeals() {
    CHECK(Game::parseSeed("0") == 0u);
    CHECK(Game::parseSeed("4294967295") == UINT32_MAX);
    CHECK(!Game::parseSeed("4294967296"));
    CHECK(!Game::parseSeed("-1"));
    CHECK(!Game::parseSeed("12a"));
    CHECK(!Game::parseSeed(""));

    // Two exposed-Ace rejections precede the accepted shuffle on deal 8.
    CHECK(Game::inPool(8));
    checkOpening(8, {
        49, 5,51, 47,36,50, 28,3,37,29, 42,25,35,14,20, 40,6,7,15,9,24, 46,13,31,45,27,8,22,
        23,0,4,16,41,26,44,39,43,10,12,32,34,1,11,33,48,21,19,2,17,38,30,18
    });
    CHECK(!Game::inPool(UINT32_MAX));
    checkOpening(UINT32_MAX, {
        10, 30,11, 51,27,22, 24,1,29,5, 13,21,28,17,2, 45,44,39,15,19,8, 31,46,4,3,33,47,50,
        48,41,25,9,14,16,12,40,42,6,36,0,38,26,23,35,43,37,7,49,34,20,32,18
    });
}

static void replay(Game game, const std::vector<Action>& path) {
    game.settle();
    for (Action action : path) {
        CHECK(!game.won());
        CHECK(game.apply(action));
        while (game.advanceAuto()) {}
    }
    CHECK(game.won());
}

static void solve(const Game& game) {
    for (Style style : {Style::Clear, Style::Short}) {
        Solver solver(game, style, budget);
        while (!solver.step(2)) {}
        CHECK(solver.outcome() == Outcome::Solved);
        replay(game, solver.path());
    }
}

static void losingAttempt() {
    Game game;
    game.dealSeeded(674);
    CHECK(Game::inPool(game.seed));
    const std::string opening = game.serialize();
    // The seven of diamonds cannot go on the king of spades, up or into the locked cell.
    CHECK(!game.apply({P::Tableau, 0, 1, P::Tableau, 1}));
    CHECK(!game.apply({P::Tableau, 0, 1, P::Foundation, -1}));
    CHECK(!game.apply({P::Tableau, 0, 1, P::FreeCell, -1}));
    CHECK(game.serialize() == opening);
    solve(game);
    History history;
    history.reset(game);
    std::vector<std::string> positions{opening};
    for (int i = 1; i <= 8; ++i) {
        CHECK(game.draw3() == 3);
        history.record(draw);
        if (i == 2) {
            CHECK(game.findAutoMove());
            solve(game);  // the exposed Ace still has to fly up
        }
        game.settle();
        positions.push_back(game.serialize());
    }
    CHECK((game.foundation == std::array<int, 4>{0, 2, 2, 0}));
    CHECK(!game.apply(draw));

    History restored;
    Game current;
    CHECK(restored.deserialize(history.serialize(game), current));
    CHECK(current.serialize() == positions.back());
    CHECK(restored.size() == 8);
    for (size_t i = 0; i < positions.size(); ++i)
        CHECK(restored.position(i).serialize() == positions[i]);

    Analysis analysis(current, restored, Style::Clear, budget);
    while (!analysis.step(2)) {}
    CHECK(analysis.outcome() == Outcome::Unsolvable);
    CHECK(analysis.mistake() == 2);
    CHECK(analysis.prefix() == 2);
    CHECK(analysis.start().serialize() == positions[2]);
    replay(analysis.start(), analysis.path());
    CHECK(current.serialize() == positions.back());
    CHECK(restored.position(8).serialize() == positions.back());

    Game successor = analysis.start();
    CHECK(successor.apply(draw));
    successor.settle();
    CHECK(successor.serialize() == positions[3]);
    Solver proof(successor, Style::Short, budget);
    CHECK(proof.step(0));
    CHECK(proof.outcome() == Outcome::Unsolvable);

    Analysis unknown(current, restored, Style::Clear, 1);
    CHECK(unknown.step(0));
    CHECK(unknown.outcome() == Outcome::Undetermined);
    CHECK(!unknown.mistake() && unknown.path().empty());

    // Enough to exhaust the final position, too little to establish its history.
    Solver end(current, Style::Clear, budget);
    CHECK(end.step(0));
    CHECK(end.outcome() == Outcome::Unsolvable);
    Analysis partial(current, restored, Style::Clear, end.nodes());
    CHECK(partial.step(0));
    CHECK(partial.outcome() == Outcome::Unsolvable);
    CHECK(partial.inconclusive());
    CHECK(!partial.mistake() && partial.path().empty());

    // A legacy mid-game save has a seed but no evidence of any player decisions.
    History legacy;
    Game resumed;
    CHECK(legacy.deserialize(positions.back(), resumed));
    Analysis noHistory(resumed, legacy, Style::Short, budget);
    CHECK(noHistory.step(0));
    CHECK(noHistory.outcome() == Outcome::Unsolvable);
    CHECK(!noHistory.mistake() && noHistory.path().empty());

    // Take over the first step of the alternative and resume from that branch.
    restored.truncate(analysis.prefix());
    Game branch = analysis.start();
    Action alternative = analysis.path().front();
    CHECK(branch.apply(alternative));
    branch.settle();
    restored.record(alternative);
    CHECK(branch.serialize() != positions[3]);
    History fork;
    Game saved;
    CHECK(fork.deserialize(restored.serialize(branch), saved));
    CHECK(fork.size() == 3);
    CHECK(fork.position(2).serialize() == positions[2]);
    CHECK(fork.position(3).serialize() == branch.serialize());
    Analysis continuation(saved, fork, Style::Short, budget);
    CHECK(continuation.step(0));
    CHECK(continuation.outcome() == Outcome::Solved);
    CHECK(!continuation.mistake());
    replay(branch, continuation.path());
}

int main() {
    sharedDeals();
    losingAttempt();
    std::puts("OK: shared deals, solution replay and mistake analysis");
}
