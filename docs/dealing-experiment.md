# Sharing an opening across platforms

We compared two ways to reproduce each deal on Windows x64 (MSVC 19.52.37032)
and WebAssembly (Emscripten 5.0.7 under Node 22.16.0). Both used the same
integer shuffle, exposed-Ace rejection and seed list. The list covered every
bit in the bundled pool, the first seed past its end and the largest unsigned
32-bit seed, for **262,146 openings** in total. Of these, 139,508 were in the
verified pool.

| How the deal was reproduced | Layout fingerprint matched | Full opening including seed matched |
|---|---:|---:|
| Seed the RNG directly, then call `deal()` | 262,146 | 0 |
| Parse the shared decimal seed, then call `dealSeeded()` | 262,146 | 262,146 |

For each opening, the tool drew three cards eight times and applied every
automatic move. That produced 2,097,168 draws and 251,998 automatic moves per
platform. It saved and restored the resulting game, extracted just the seed,
then dealt again. Each platform also reproduced one independent random
`dealWinnable()` opening locally, excluded from the fixed counts and output.

The original fingerprint covers only the tableau and stock. The direct RNG
path lost the seed needed to share or restart, even though all other fields
matched. Use `dealSeeded()` for shared games and keep the pool picker for
random games.

The two full outputs matched line for line after normalizing line endings.
Each row contains the seed, pool membership, every field of `Game::serialize()`
and all four post-shuffle RNG words. This includes all seven ordered columns,
the 24 stock cards in storage order (last drawn first), waste, foundation
ranks, free cell and unlock flag. No opening exposed an Ace. This tests the
game model under Node. It does not exercise browser clipboard permissions.

## Reproduce

With the MSVC developer environment and emsdk on PATH, run from the project
root in PowerShell 7.4 or newer. The two outputs require about 164 MB.

```powershell
New-Item -ItemType Directory -Force build-lab-deal
Set-Location build-lab-deal
cl /std:c++20 /EHsc /O2 /I../src ../tools/dealcheck.cpp ../src/game.cpp /Fedealcheck.exe
em++ -std=c++20 -O2 -I../src ../tools/dealcheck.cpp ../src/game.cpp -o dealcheck.js
./dealcheck.exe --full > native.txt
node ./dealcheck.js --full > web.txt
cmake -E compare_files --ignore-eol native.txt web.txt
```

Both programs must exit successfully and print the counts above on stderr.
The comparison exits with zero on equality. The CMake `dealcheck` target
also builds the tool. Without `--full`, `dealcheck [count]` still prints the
original fingerprints for the first `count` seeds (64 by default).
