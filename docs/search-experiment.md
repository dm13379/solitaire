# Finding and checking a winning line

Run the same experiment in the two build trees from the README.

```sh
cmake --build build --target search_experiment
./build/search_experiment
cmake --build build-web --target search_experiment
node build-web/search_experiment.js
```

These are single observations on a Windows machine with an i7-13645HX. The
standalone builds used MSVC 19.52 x64 `/O2` and Emscripten 5.0.7 `-Oz` with
memory growth, running under Node 22.16.0. Timings vary with machine load.
The experiment runs the game model and solver. It excludes SDL, browser
painting and waiting for display refresh.

## What counts as a solution

The original CLI started from a deal, inferred cell access from an empty
stock and swept multiple automatic moves in one pass. The shared search
copies the whole current `Game`. It applies a decision with `Game::apply`
and asks `Game::nextAuto` again after each automatic card, including before
the first decision. It also explores manual foundation moves and every
movable suffix. Replaying a candidate must succeed at each step and reach
`Game::won()`. A failed check leaves the result unknown.

For a complete deck the 53-byte key records each card's immediate predecessor
or a marker for its pile root, foundation membership or free cell. The final
byte records whether the cell is unlocked. These links recover stock and
waste order, foundation ranks and every column. All column roots use one
marker because columns can trade places without changing legality. Only the
key ignores that order. The search frames keep the actual column indices.
The hash selects a bucket and lookup compares every key byte, so a collision
cannot dismiss a different position. The table allocates entries in blocks
to avoid rehashing a large set inside a frame.

## Reducing detours

We ran every pool seed in [0, 128) on both builds. A visit attempts the
initial position or a successor before deduplication. Both variants favor
foundation progress, exposing buried cards and keeping runs together.
The first pass of the second variant skips consecutive rearrangements of
already movable cards. If that pass exhausts, it discards the visited set
and starts unrestricted DFS within the remaining budget.

| Search | Visits allowed | Verified wins / 64 | Unknown | Median / longest decisions | Peak DFS depth |
| --- | ---: | ---: | ---: | ---: | ---: |
| Unrestricted | 20,000 | 32 | 32 | 63 / 399 | 2,534 |
| Two passes | 20,000 | 56 | 8 | 62.5 / 83 | 83 |
| Two passes | 2,000,000 | 63 | 1 | 63 / 83 | 83 |

Both platforms gave the same counts. We kept both passes and the pool
generator's two-million-visit budget. Seed 19 exhausted the restricted pass
then won in 56 decisions. Only exhaustion of the unrestricted pass proves
no solution. Seed 71 hit the budget despite being in the pool. The solver
does not guarantee a short line or success on every winnable deal.

## Recording decisions

The experiment compares reading the chosen child on each live DFS frame
with storing an incoming move and parent index for each accepted state.
The ten inputs are openings 6, 19, 21, 78, 97, 98 and 71, seeds 8 and 16
after drawing the stock once through, and 8 after also moving the top waste
card into the cell. Each action includes its automatic follow-ups.
Both methods produced identical decisions, visit counts and outcomes on
each build. Eight lines won, 16 after the draws exhausted in 1,799 visits
and 71 remained unknown.

| Seed | Native stack / parents (ms) | Wasm stack / parents (ms) | Extra parent storage, native / Wasm (bytes) |
| --- | ---: | ---: | ---: |
| 97 | 131 / 133 | 142 / 138 | 2,949,944 / 3,145,984 |
| 98 | 1,098 / 1,139 | 1,178 / 1,224 | 22,397,968 / 12,583,168 |
| 71 | 1,901 / 1,967 | 2,217 / 2,077 | 33,596,312 / 25,166,080 |

Times include search, reconstruction and replay, ending before teardown.
Storage measures peak vector capacity for links and ancestry only. Both
methods also need the common visited table, stack and output path. We
chose the active stack since it adds zero recording storage and neither
method consistently won on time.

## Returning control

The driver calls `Solver::step` back to back. Maximum stall includes the
constructor and individual callbacks, including release on completion.
A separate run schedules cancellation 25 ms after launch, measures how
late control returns to the caller, then times destroying the active solver.
The blocking run finishes before it can process cancellation. This measures
solver delay only. Actual input-to-paint time also depends on frame pacing.

| Seed 71, native / Wasm | Total (ms) | Max stall (ms) | Scheduled input delay (ms) | Cancel release (ms) |
| --- | ---: | ---: | ---: | ---: |
| Blocking | 1,965 / 2,097 | 1,965 / 2,097 | 1,890 / 2,068 | already complete |
| 1 ms | 1,943 / 2,138 | 3.275 / 1.026 | 0.088 / 0.072 | 0.070 / 0.008 |
| 4 ms | 1,992 / 2,132 | 5.503 / 4.107 | 3.058 / 3.037 | 0.085 / 0.009 |
| 8 ms | 1,978 / 2,157 | 9.384 / 8.086 | 7.146 / 7.037 | 0.113 / 0.008 |

The same schedules on seed 97 gave the same 60 decisions. Its 4 ms run
took 132 / 144 ms. A 4 ms slice gives roughly four times the search work
per rendered frame of a 1 ms slice and keeps more room for drawing than
8 ms. The limit is soft. Checking the clock every 16 DFS steps reduced
seed 71's Wasm time from 2,834 to 2,132 ms at 4 ms per slice. To repeat
the every-step trial, change the modulus in `Solver::step` from 16 to 1.
