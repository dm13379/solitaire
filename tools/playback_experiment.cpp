// Feed fixed frame intervals into the real playback and compare every landing
// against direct application of the verified decisions and automatic moves.
#include <algorithm>
#include <climits>
#include <cstdio>
#include <stdexcept>
#include <utility>

#include "playback.hpp"
#include "solver.hpp"

using Phase = Playback::Phase;

struct Line {
    Game start;
    std::vector<Move> moves;
};

struct Trial {
    const char* name;
    float speed;
    bool equalCards = false;
    bool fixedFlight = false;
    bool pauseAndChange = false;
};

struct Stats {
    int frames = 0, choices = 0, autos = 0, longestChain = 0, longestStep = 0;
    int minPreview = INT_MAX, minFlight = INT_MAX, minLanding = INT_MAX, pauses = 0;
};

void measure(const Line& line, Trial trial, int fps, Stats& stats) {
    Playback player(line.start, line.moves);
    player.setPaused(false);
    Game check = line.start;
    size_t index = 0;
    int chain = 0, preview = 0, flight = 0, landing = 0, step = 0;
    while (!player.paused()) {
        Phase phase = player.phase();
        if (phase == Phase::Preview) ++preview;
        if (phase == Phase::Flight && ++flight == 2) {
            const auto pose = player.progress();
            const auto board = player.board().serialize();
            player.setPaused(true);
            player.tick(5);
            if (trial.pauseAndChange) {
                trial.speed = trial.speed == 2 ? 0.5f : 2;
                player.setSpeed(trial.speed);
            }
            if (player.phase() != phase || player.progress() != pose || player.board().serialize() != board)
                throw std::runtime_error("paused flight changed");
            player.setPaused(false);
            ++stats.pauses;
        }
        if (phase == Phase::Landed) ++landing;
        float rate = trial.fixedFlight && phase == Phase::Flight ? 1 : trial.speed;
        // The grouped clock runs automatic actions twice as fast. Cancel that
        // ratio to give every card the same preview, flight and landing.
        if (trial.equalCards && player.automatic()) rate *= 0.5f;
        player.setSpeed(rate);
        player.tick(1.0f / fps);
        ++step;
        ++stats.frames;
        if (player.phase() == phase) continue;

        if (phase == Phase::Preview) {
            stats.minPreview = std::min(stats.minPreview, preview);
            preview = 0;
        } else if (phase == Phase::Flight) {
            auto next = check.nextAuto();
            Move expected = next ? *next : line.moves.at(index++);
            if (expected != player.move() || next.has_value() != player.automatic() ||
                !check.apply(expected) || player.board().serialize() != check.serialize())
                throw std::runtime_error("landing diverged");
            stats.minFlight = std::min(stats.minFlight, flight);
            flight = 0;
            if (next) {
                ++stats.autos;
                stats.longestChain = std::max(stats.longestChain, ++chain);
            } else {
                ++stats.choices;
                chain = 0;
            }
        } else if (phase == Phase::Landed) {
            stats.minLanding = std::min(stats.minLanding, landing);
            landing = 0;
            if (!player.automatic()) {
                stats.longestStep = std::max(stats.longestStep, step);
                step = 0;
            }
        }
    }
    if (player.phase() != Phase::Finished || index != line.moves.size() || !player.board().won())
        throw std::runtime_error("no final victory");
}

int main() {
    std::vector<Line> lines;
    for (auto [seed, midgame] : {std::pair{6, false}, {8, false}, {11, false}, {21, false},
                                 {97, false}, {102, false}, {8, true}}) {
        Game game;
        game.dealSeeded(seed);
        if (midgame) {
            auto play = [&](Move move) {
                if (!game.apply(move)) throw std::runtime_error("invalid setup move");
                while (auto next = game.nextAuto())
                    if (!game.apply(*next)) throw std::runtime_error("invalid setup collection");
            };
            while (!game.stock.empty()) play(Move::draw());
            play({{PileKind::Waste}, {PileKind::FreeCell}});
        }
        Solver solver(game);
        if (!Game::inPool(seed) || solver.step(0) != SolveStatus::Solved) return 1;
        std::printf("seed=%d midgame=%d nodes=%zu decisions=%zu\n", seed, midgame, solver.nodes(),
                    solver.solution().size());
        lines.push_back({game, solver.solution()});
    }
    const Trial trials[] = {
        {"equal", 1, true}, {"grouped", 1},
        {"holds", 0.5f, false, true}, {"uniform", 0.5f},
        {"holds", 2, false, true}, {"uniform", 2},
        {"switch", 0.5f, false, false, true}
    };
    std::puts("fps trial rate decisions autos max_chain seconds max_step_s min_preview min_flight min_landing pauses");
    for (int fps : {30, 60}) {
        for (auto trial : trials) {
            Stats stats;
            for (const auto& line : lines) measure(line, trial, fps, stats);
            std::printf("%d %s %.1f %d %d %d %.3f %.3f %d %d %d %d\n", fps, trial.name, trial.speed,
                        stats.choices, stats.autos, stats.longestChain, (double)stats.frames / fps,
                        (double)stats.longestStep / fps, stats.minPreview, stats.minFlight, stats.minLanding,
                        stats.pauses);
        }
    }
}
