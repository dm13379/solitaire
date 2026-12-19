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
- **Re-deal** (`R`) picks a new winnable deal. **Restart** (`S`) replays the
  current deal from its opening.
- The speaker (`M`) toggles sound. **?** (`H` or `?`) opens the first-run tutorial.
  The top-right counter tracks lifetime wins. Press `Esc` on the board to quit.

## Watch a solution

Choose **Resolve** once the cards settle to search from your current position.
For a solution from the opening, choose **Restart → Resolve**. You can do this
while the opening cards are still being dealt. The solver uses the hidden
stock order, so it can plan around cards you haven't seen yet.

- **Solution ready** means the game replayed each move and verified a win.
  Playback starts paused. Use **Play** or **Pause** (`Space`) and change speed
  with **-** and **+** (`←` and `→`) between 0.5x, 1x and 2x. Each automatic
  foundation move plays out individually after the decision that triggered it.
- **No solution** means no win is possible from this position. The original
  deal may still be winnable.
- **Result unknown** means the search reached its limit without deciding
  whether a win is possible.

Choose **Cancel** during search or **Exit** during playback, or press `Esc`
in either case. Your saved game and lifetime wins stay unchanged, even if
you watch through to the end.

## Share a deal

Open **Seed** and choose **Copy** to share just the current deal's number.
It recreates the starting columns and the full stock order on desktop and
web. The seed contains no move history or saved progress. Older saves
without a recorded seed still let you enter a new one.

Type a decimal number from `0` to `4294967295` using the keyboard or on-screen
keypad, or choose **Paste**. Choose **Deal** (`Enter`) to start that opening.
For seeds outside the verified pool, the game warns that the deal may have
no solution. Choose **Deal anyway** (`Enter` again) to confirm. **Cancel**
(`Esc`) keeps your current game. Browser clipboard access depends on permissions
and a secure context. You can always read and type the number manually.

## Winnable deals

Every **random deal** starts from a seed in a precomputed pool of proven
winnable openings (`src/pool_data.h`, a compact bitmap). The deal RNG is
**xoshiro256\*\*** seeded via splitmix64 with an integer-only Fisher–Yates
shuffle, so a given seed reproduces a byte-identical deal on every platform — which
is exactly what lets a seed proven winnable by the native solver reproduce that
same winnable deal in the wasm build.

The native and web games share the search in `src/solver.cpp`. The native
command-line tool (`tools/solver.cpp`) uses the same solver to estimate
winnability or regenerate the pool.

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

## Tests and experiments

After both builds, run the four CTest programs for game rules, moves, search
and playback. The WebAssembly tests run under Node.js.

```sh
ctest --test-dir build -C Release --output-on-failure
ctest --test-dir build-web -C Release --output-on-failure
```

The experiments build on demand with
`cmake --build build --target search_experiment playback_experiment dealcheck`.
Use `build-web` for WebAssembly. Each report includes inputs, reproduction
steps and measurements.

- [Path reconstruction and search responsiveness](docs/search-experiment.md)
- [Automatic moves, pause and playback speed](docs/playback-experiment.md)
- [Full native and WebAssembly deal comparison](docs/dealing-experiment.md)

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
