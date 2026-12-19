# Pacing a solution

## Reproduce

With the MSVC x64 developer environment active, run these commands from the
repository root. The CMake target `playback_experiment` builds the same program.

```powershell
New-Item -ItemType Directory -Force build-lab-pace
Set-Location build-lab-pace
cl /std:c++20 /EHsc /O2 /I ../src ../src/game.cpp ../src/solver.cpp ../src/playback.cpp ../tools/playback_experiment.cpp /Fe:pace.exe
./pace.exe
```

We ran the Windows x64 build with MSVC 19.52. The driver calls the real
`Playback::tick` with simulated 30 and 60 Hz frame intervals. Every trial
uses the same verified paths. The driver checks each landing against
independent replay through `Game::apply` and `Game::nextAuto`, including
the serialized position, the action, its automatic/manual origin and victory.

## Grouping and speed

The pilot used the initial search order on deals 6, 8, 11 and 102 and on
deal 8 after eight draws with automatic collections. At 60 Hz, giving each
of 348 decisions and 200 automatic moves one second took 548 seconds. Keeping
automatic moves together with their decision and halving their duration
took 448 seconds. The longest decision including its collections fell from
39 to 20 seconds. At 2x, shortening only the holds took 312.983 seconds.
Scaling all phases took 224 seconds.

The commands above use the final search order. We repeated the comparison
on the four openings, two harder openings (21 and 97, with 62,873 and
158,644 visits), and a midgame from deal 8. For the midgame we drew until
the stock ran out, then moved the waste top to the free cell, allowing
automatic moves after each action. These seven solutions contained **437
decisions and 297 automatic moves**. The longest chain had 39 automatic moves.

| Policy | Total seconds at 60 Hz | Longest decision at 60 Hz (s) | Fewest frames per phase at 30 Hz (preview / flight / landing) |
|---|---:|---:|---:|
| Equal time per action, 1x | 734.000 | 40.000 | 9 / 12 / 9 |
| Grouped, 1x | 585.500 | 20.500 | 5 / 6 / 4 |
| Grouped, scale holds only, 0.5x | 936.800 | 32.800 | 9 / 6 / 9 |
| Grouped, scale all phases, 0.5x | 1171.000 | 41.000 | 9 / 12 / 9 |
| Grouped, scale holds only, 2x | 409.083 | 14.350 | 2 / 5 / 2 |
| Grouped, scale all phases, 2x | 292.750 | 10.250 | 2 / 3 / 2 |

Use a single playback clock. Preview a decision for 0.30 seconds, move for
0.40 and hold the landing for 0.30 at 1x. Keep its number while each
automatic move plays all three phases at half those durations. This gives
each card a visible landing while reducing the wait for the next choice.
Scaling only the holds preserved more flight frames at 2x but missed the
requested pace. Scaling all phases gave the requested ratios at 60 Hz.
At 30 Hz, 2x took 292.833 seconds due to frame boundaries.

Every trial paused on the second frame of every flight for five simulated
seconds, excluded from the totals. A seventh trial switched between 0.5x
and 2x during every pause. All 734 pauses per trial preserved the board
and flight progress at both frame rates. Every landing matched and all
seven lines won in every trial.

These are frame opportunities in the playback model. One draw is one
action, including its staggered cards. Display refresh, rendering stalls
and human comprehension require separate observation. In particular,
three flight frames leave little time to follow an automatic card, so
playback starts at 1x and offers 0.5x for closer inspection.
