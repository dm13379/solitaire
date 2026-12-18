# Resolve experiments

These are single-threaded observations on a Windows x64 Core i7-13645HX with
MSVC 14.52 `/O2` and Emscripten 5.0.7 `-O3` under Node 26.15.0. Timing
depends on load, allocator and runtime. All samples use the existing pool
in ascending seed order unless specified. The commands at the end use a
POSIX shell and a C++20 compiler.

## One set of rules

`experiment_state` compared 512 openings and their eight successive draw-three
positions after automatic moves (4,608 positions). It checked round trips by
serialization and timed 128 passes. A fresh copy of the vector-backed `Game`
including destruction took 535.5 ns. Assignment into a warmed destination
took 39.7 ns. The old solver's fixed-pile layout copied in 8.7 ns but took
54.1 ns to pack and 224.0 ns to unpack into reused vectors. Keeping the
compact layout throughout would require maintaining a second implementation
of moves and automatic advances. Reusing `Game` makes the rules shared and
avoids conversions.

A `Game` averaged 699.8 bytes including vector capacities, excluding allocator
overhead. A packed snapshot cost 236 bytes, an `Action` 20 bytes. A search
can keep a board at each active depth and retain candidate actions in place
of all sibling boards. The solution only needs actions. Replaying a draw
with automatic moves averaged 20.7 ns including one opening assignment
per eight draws. This measures draw paths only.

## Exact state storage

`experiment_seen` inserted 100,000 distinct opening keys, then checked
duplicate detection. Each prototype compared full 67-byte keys containing
the opening card order with zero padding, using FNV-1a. Peak bytes count
allocator requests via `std::pmr`. These measurements isolate table costs on
opening keys and exclude allocator metadata.

| Table | Peak bytes | Setup ms | Insert ms | Slowest 512 inserts ms | Destroy ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| `unordered_set` | 10,897,240 | 0.004 | 20.976 | 4.126 | 2.721 |
| Reserve 100,000 | 10,897,240 | 0.356 | 12.437 | 0.096 | 2.566 |
| 131,072 buckets, 1,024 entries per page | 9,077,776 | 0.174 | 9.741 | 0.080 | 0.571 |

The paged prototype avoided rehash spikes and reduced teardown work.
Keeping the key lets the solver distinguish hash collisions, essential
when reporting that a graph has been exhausted.

## Which moves to explore first

`experiment_ordering` keeps the historical DFS, including its hash-only
visited set, for a controlled ranking comparison. Each order gets 100,000
node visits per deal. These are exploratory search results. The production
measurements below use exact keys and independent replay through `Game`.

The old order counts foundation cards and exposed foundation-ready cards
before automatic moves. Both candidates rank the settled board by 20 per
foundation card, 4 per empty column and 2 per correctly stacked adjacent
pair, with bonuses of 7 for playing from waste and 5 for drawing. The
first order penalizes stashing by 5 and splitting by 10. The alternate
penalizes stashing by 2. A split means moving to a column or free cell
and breaking an existing alternating descending pair. We use splits as
a proxy for how often a learner sees an existing build dismantled.
No player comprehension study was run.

On the first 64 pool openings, the two candidates solved 44 in common.
The first accumulated 5,518 moves versus 3,704 for the alternate, with
one 2,606-move outlier on seed 40. On the next 64 openings, the first
order often produced clearer lines. The last two columns below sum only
the 17 common successes. Times total all 64 searches, including scoring,
sorting and path counts and excluding dealing, container teardown and I/O.

| Order | Solved | Nodes | ms | Actions | Splits |
| --- | ---: | ---: | ---: | ---: | ---: |
| Old | 27 | 4,887,245 | 3,383 | 77,662 | 60,735 |
| First | 40 | 2,678,918 | 1,303 | 1,021 | 39 |
| Alternate | 41 | 2,632,650 | 1,215 | 1,183 | 183 |

We simulated searching the alternate after the first order won, within
the remaining budget, on all 128 openings. Of these, the first order
solved 86. Each row caps the additional search by a multiple of the
visits used for that first win. Clear prefers fewer splits, breaking
ties by length. Short reverses those priorities.

| Cap | Extra visits | Second candidates | Clear moves / splits | Short moves / splits |
| --- | ---: | ---: | ---: | ---: |
| 0 | 0 | 0 | 8,107 / 1,286 | 8,107 / 1,286 |
| 1x | 405,373 | 23 | 5,658 / 432 | 5,658 / 432 |
| 2x | 431,864 | 69 | 5,657 / 431 | 5,655 / 433 |
| 4x | 446,650 | 74 | 5,657 / 431 | 5,655 / 433 |
| 2x, at most 6,000 | 204,187 | 49 | 5,657 / 431 | 5,655 / 433 |

The solver uses 2x with a ceiling of 6,000 extra visits. In a separate
production run without that ceiling, seed 21 took 1,576,051 visits
instead of 787,551, doubling native latency from 431 to 858 ms for the
same 68 actions and five splits. The ceiling more than halved additional
work in the prototype without changing the selected totals. Both
preferences compare the lines actually found and offer no optimality
guarantee.

## Production paths and scheduling

`experiment` solved the first 64 openings at 100,000 visits each and
replayed each returned line through `Game` to victory. Both preferences
solved 46, left 18 undetermined and used 2,311,047 visits apiece.
Clear totaled 3,171 actions and 351 splits, Short 3,169 and 353.
Only seed 17 differed, with 57 actions and zero splits versus 55 and
two. The longest solution still took 243 actions, including a stretch
of 160 moves without drawing, consuming waste or advancing foundations.

For each of six further seeds, the tool tested both sides of the first
losing draw in a draws-only attempt. The one-based pairs (seed, draw)
were (136, 7), (254, 6), (674, 3), (692, 8), (783, 5), (943, 2).
Both preferences solved all six predecessors in 398 actions combined
and proved all six successors unwinnable, using 33,017 visits per
preference across these 12 positions.

For seed 21, the 100,000-visit search remained undetermined and blocked
for 55 ms natively and 64 ms under Node. With two million visits
available, both builds found a verified 68-action line at 793,551 visits.
The table compares one synchronous call with repeated 3 ms calls for
that larger budget. Times in ms include construction through completion.
Release is measured separately. The independent replay follows timing.

| Runtime | Sync | Sliced total | Calls | p95 call | Max call | Release |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Native | 450.3 | 452.5 | 151 | 3.002 | 3.003 | 0.107 |
| Wasm, Node | 475.3 | 561.8 | 188 | 3.003 | 3.013 | 0.002 |

Slicing lets the event loop run between calls. The benchmark drives
calls back-to-back. At one call per frame, real completion time also
depends on frame rate. These numbers exclude rendering, browser
scheduling and input dispatch. The measured maximum is sample-specific.

Across all 156 rows the builds matched on outcomes, visits, length,
splits and longest stretch. The native process peak working set sampled
with PowerShell `PeakWorkingSet64` every 10 ms was 20,774,912 bytes.
The final Wasm linear memory size was 16,908,288 bytes. These include
runtime overhead with different accounting on each platform.

## Finding a losing decision

`experiment_diagnosis` uses 18 seeds selected from pool members below 1,000.
The historical solver could classify every prefix of eight draws within
20,000 visits each and found the last position unwinnable. Each seed
also gives a longer attempt of 9–12 actions. After drawing, visit columns
left to right and try to send each top card to its foundation, the first
legal occupied column or the cell, settling after each successful move.

Starting with the final loss already proved, we measured only the searches
of prior snapshots, including validation and solver destruction. All four
strategies agreed on all 36 attempts with Clear and two million visits
per probe.

| Probe order | Probes | Nodes | Total ms |
| --- | ---: | ---: | ---: |
| Forward | 217 | 10,629,491 | 5,688 |
| Backward | 174 | 1,356,917 | 746 |
| Binary | 117 | 2,494,721 | 1,328 |
| Back 1, 2, 4, … then binary | 167 | 1,897,807 | 1,023 |

Any winning continuation would also win from all earlier positions
by replaying the intervening actions. That makes solvability monotone
along an attempt. Backward search needs just one winning prefix and
proved fastest here. Its probe count grows linearly with the distance
to the losing decision. This sample favors short histories with a
drawing error. An undetermined probe stops attribution. A conclusive
diagnosis needs the adjacent winning and losing positions.

## Reproduce

Run from the repository root with Git history available for the
historical ranking comparison. Each tool prints its measurements.
For the cap comparison, combine the two candidate rows by seed.
Charge the smaller of the alternate's visits and its capped allowance,
and consider its path only if it won within that allowance.

```sh
mkdir -p build-experiments
cd build-experiments
c++ -O2 -std=c++20 -I../src ../tools/experiment_state.cpp ../src/game.cpp -o state
c++ -O2 -std=c++20 -I../src ../tools/experiment_seen.cpp ../src/game.cpp -o seen
git show 936138a:tools/solver.cpp | sed '/^int main(/,$d' > baseline.cpp
c++ -O2 -std=c++20 -pthread -I../src -I. ../tools/experiment_ordering.cpp ../src/game.cpp -o order
c++ -O2 -std=c++20 -I../src ../tools/experiment_diagnosis.cpp ../src/game.cpp ../src/solver.cpp -o diagnosis
c++ -O2 -std=c++20 -I../src ../tools/experiment.cpp ../src/game.cpp ../src/solver.cpp -o experiment
./state
./seen
./order
./diagnosis
./experiment > native.csv
em++ -O3 -std=c++20 -sALLOW_MEMORY_GROWTH=1 -I../src ../tools/experiment.cpp ../src/game.cpp ../src/solver.cpp -o experiment.js
node experiment.js > wasm.csv
```
