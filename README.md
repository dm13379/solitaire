# Sawayama Solitaire

A clone of Zachtronics' **Sawayama Solitaire** (the single-pass Klondike variant
from *Last Call BBS*), built in C++20 with SDL3. It runs natively on desktop and
on the web as an installable PWA. Rendering is procedural (no image assets) and
sound effects are synthesized at runtime, so SDL3 is the only third-party
library; text uses the bundled single-header [`stb_truetype`](third_party/stb_truetype.h)
with a small embedded **Inter** subset (SIL OFL 1.1 — see [assets/](assets/README.md)).

[**Play Solitaire on your browser**](https://nullprogram.com/solitaire/)

![](docs/screenshot.png)

See [docs/sawayama-solitaire.md](docs/sawayama-solitaire.md) for the full rules.

## How to play

- All tableau cards are face up. Build columns **down in alternating colors**.
- Drag a card or an ordered run onto another column; **any** card or run may go
  into an empty column.
- Click the stock to **draw three** at a time — there is only **one pass**, no
  reset. When the stock runs out, that slot becomes a single **free cell**.
- Cards advance to the foundations automatically (a conservative auto-mover);
  **double-click** a card to force it up.
- **Re-deal** starts a random winnable game. **Restart** returns to the current
  seed's opening. The speaker icon toggles sound, and **?** brings
  up the tutorial (shown once on a first run). Lifetime wins are shown top-right and
  persisted.
- Keyboard: `R` re-deal, `S` restart, `M` mute, `H` (or `?`) tutorial, `Esc` quit.

## Watch a solution

Select **Resolve** to solve the position on the table. To see the whole deal,
use **Restart** first. Choose **Clear** to favor keeping ordered runs intact
or **Short** to favor fewer moves. After finding a win, the solver can spend
part of its remaining budget looking for a second line. The two preferences
may select the same line, and neither guarantees the shortest possible win.
The game replays each solution through the rules engine before showing it.
Playback starts paused.

Try seed **17** to see the tradeoff. In the [search experiments](docs/experiments.md)
with a 100,000-node budget, Clear won in 57 decisions without splitting an
ordered run. Short won in 55 decisions and split runs twice.

- Use **Play** or **Pause** (`Space`) and tap the speed button to cycle through
  1×, 2×, 4× and 0.5×.
- **Step** (`Right`) advances one decision, including every automatic move it
  triggers. If paused during a decision, it finishes that decision.
- **Exit** (`Esc`) leaves the search or demonstration and restores your board.
  Watching a win leaves your save and lifetime wins unchanged.
- To continue playing from the demonstration, choose **Take over** and confirm
  **Replace** before the final move starts. This replaces your saved progress
  and history with the demonstrated line through the current decision.

If the current position is proven unwinnable, the game works backward through
recorded decisions until it finds a verified win or an inconclusive search.
In the first case, it shows the decision that lost the game and starts the
alternative immediately before that move. The solver knows the
remaining stock order, so its conclusion can depend on cards you couldn't see.
A different winning line is valid too.

If a search runs out of budget, the result for that position stays unknown.
The game only identifies a losing move when it can prove both sides of the
decision. An older save without a replayable history starts recording from
the restored board, so moves before that point can't be diagnosed.

## Share an opening

Choose **Seed** and **Copy** to share the current deal's number. Another player
can choose **Seed**, use **Paste** or type the number, then select **Deal opening**
to replace their game. This reproduces the opening layout and stock order.
Your moves, saved position and statistics stay on your device. Older saves
without a recorded seed have no number to copy.

The keypad accepts decimal seeds from 0 through 4294967295. Seeds outside the
verified pool carry a warning because they may be unwinnable. If browser
clipboard access is restricted, use the browser's text prompt to copy or paste.

## Winnable deals

Every **random** deal is **guaranteed solvable**. Roughly a quarter of
random Sawayama layouts are unwinnable from the start, which isn't much fun, so
random deals are drawn from a pre-computed pool of seeds that the solver proved
winnable (`src/pool_data.h`, a compact bitmap). The deal RNG is
**xoshiro256\*\*** seeded via splitmix64 with an integer-only Fisher–Yates
shuffle, so a given seed reproduces a byte-identical deal on every platform — which
is exactly what lets a seed proven winnable by the native solver reproduce that
same winnable deal in the wasm build.

The game and the native command-line tool (`tools/solver.cpp`) share the solver.
The tool also estimates winnability by Monte Carlo sampling. To regenerate the pool:

```sh
cmake --build build --target solver
# scan seeds [0, --bits) at a per-deal node budget; rewrite the bitmap header
./build/solver --genpool --bits 131072 --budget 2000000 --threads 16 --out src/pool_data.h
cmake --build build   # rebuild the game against the new pool
```

A higher `--budget` proves more of the harder deals winnable (less selection bias
toward easy deals) at the cost of generation time; `--bits` sets the seed range
scanned. Without `--genpool`, the solver runs the Monte-Carlo estimate instead
(`--deals N --budget B --threads T`).

## Build — native

Requires CMake ≥ 3.24 and a C++20 compiler. SDL3 is fetched automatically over
HTTPS (pinned by SHA256) and linked statically.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/solitaire
```

## Build — web (Emscripten)

Requires the Emscripten SDK (`emcc` on PATH).

```sh
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web
# serve the output (a service worker requires http://, not file://)
python3 -m http.server -d build-web 8000
# open http://localhost:8000/index.html
```

The build emits `index.html` / `index.js` / `index.wasm` plus the PWA support
files (`manifest.webmanifest`, `sw.js`, icons), so the page is installable and
works offline after the first load. The service worker's cache name is stamped
with a hash of the wasm at build time, so each deploy supersedes the old cache.

To deploy, install the complete site to any static HTTPS host (e.g. a GitHub
Pages worktree):

```sh
cmake --install build-web --prefix /path/to/gh-pages-worktree
```

Pushing to `master` deploys automatically: the **Deploy PWA** GitHub Action
(`.github/workflows/deploy.yml`) builds the PWA with Emscripten and force-pushes
the installed site to the `gh-pages` branch. It can also be run on demand from the
Actions tab (`workflow_dispatch`). Any existing `gh-pages` `CNAME` is preserved.

This copies the seven deployable files (including the stamped `sw.js`) into the
prefix; all asset paths are relative, so subdirectory hosting works too.

## Verify the solver and playback

Add `-DBUILD_TESTING=ON` to each CMake configure command above, then build and
run the same checks on both platforms. Keep the Emscripten environment active
for the WebAssembly tests, which run under Node.

```sh
cmake --build build
ctest --test-dir build --output-on-failure
cmake --build build-web
ctest --test-dir build-web --output-on-failure
```

For an interactive check, start seed **674** and draw from the stock eight
times without moving any cards. Note the board and win count. **Resolve**
should identify the third draw and offer a winning continuation from just
before it. Step once, play to the end and exit. The original board and win
count should still match, including after reloading. Repeat and confirm
**Take over** after one step to check that the new position survives a reload.

See the [search experiments](docs/experiments.md) for reproducible measurements
of search cost, path quality and responsiveness.

## Licenses

This project's own code is released into the public domain (see `UNLICENSE`).
It bundles the following third-party components, whose licenses must accompany
binary distributions:

- **SDL3** — zlib license (statically linked). <https://www.libsdl.org/>
- **Inter** (embedded font subset, `src/font_data.h`) — SIL Open Font License
  1.1. Copyright The Inter Project Authors. Full text in
  `assets/Inter-LICENSE.txt`.
- **stb_truetype** (`third_party/stb_truetype.h`) — public domain.

The rules and presentation reimplement *Sawayama Solitaire* by Zachtronics; this
is an independent fan project and is not affiliated with or endorsed by them.
