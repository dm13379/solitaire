#include <cstdio>

#include "playback.hpp"

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);    \
            return 1;                                                           \
        }                                                                       \
    } while (0)

using Phase = Playback::Phase;

static bool reach(Playback& player, Phase phase) {
    while (!player.paused() && player.phase() != phase) player.tick(1.0f / 60);
    return player.phase() == phase;
}

int main() {
    // Recorded in deal 8. Moving the eight-card run exposes the four of clubs,
    // which starts the final cascade.
    Game game;
    CHECK(game.deserialize("v1\nF 5 10 9 3\nU 1\nC -1\nS 0\nW 0\n"
                           "T0 9 51 24 49 9 47 7 45 5 43\nT1 0\nT2 4 12 37 23 48\n"
                           "T3 3 38 11 36\nT4 9 42 25 50 10 35 8 46 6 44\nT5 0\nT6 0\nR 8\n"));
    const auto original = game.serialize();
    const Move run{{PileKind::Tableau, 4}, {PileKind::Tableau, 1}, 8};
    Playback player(game, {run});
    player.setPaused(false);
    CHECK(reach(player, Phase::Flight));
    player.tick(1.0f / 60);
    player.setPaused(true);
    const float pose = player.progress();
    player.setSpeed(2);
    player.tick(5);
    CHECK(player.phase() == Phase::Flight && player.progress() == pose);
    CHECK(!player.automatic() && player.move() == run && player.board().serialize() == original);

    player.setPaused(false);
    CHECK(reach(player, Phase::Landed));
    CHECK(player.board().tableau[1].size() == 8 && player.board().tableau[1].back().rank == 6);
    CHECK(player.board().foundation[3] == 3);

    CHECK(reach(player, Phase::Flight));
    const Move four{{PileKind::Tableau, 4}, {PileKind::Foundation}};
    CHECK(player.automatic() && player.decision() == 1 && player.move() == four);
    player.setSpeed(0.5f);
    CHECK(reach(player, Phase::Landed));
    CHECK(player.board().tableau[4].empty() && player.board().foundation[3] == 4);
    CHECK(reach(player, Phase::Finished));
    CHECK(player.board().won() && game.serialize() == original);
}
