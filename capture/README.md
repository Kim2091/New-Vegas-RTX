# The capture proxy (New Vegas RTX 2.0)

This folder is the engine side of New Vegas RTX 2.0: a `d3d9.dll` that Fallout: New Vegas loads in place of the system one. The game draws
everything as usual. [Remix Plus](https://github.com/RemixPlus/remix-plus) reads those draws, places them in the world by running the game's own
vertex shaders ("World Space Capture"), and lights the scene with path tracing. No mesh, texture or shader is listed by name, so mods that change
them are picked up from the running game.

It replaces the 1.x wrapper in `src/` and its xNVSE plugin. The two are not used together.

What the proxy itself adds:

- the true camera position, which the engine leaves out of its view matrix;
- the game's lamps, sun, moon and weather, handed to Remix as lights and as the state of its sky;
- objects outside the view that still matter for light and reflections;
- the settings page (Alt+X, General, Game Settings), saved in `NewVegasRTX.ini`;
- a problem report when the game ends or crashes (`NewVegasRTX-Reporter.exe`). It stays on the player's PC.

| Path | What it is |
|---|---|
| `src/trace` | the proxy; every fixed game address is in `fnv_addresses.hpp` with its source |
| `src/report`, `src/reporter` | the problem report |
| `src/framecap`, `src/replay`, `tools/framecap` | recording and redrawing single frames, for development |
| `src/reporttest`, `src/testhost`, `tools/fnv` | tests and shader tools |

Read [docs/how-it-works.md](docs/how-it-works.md), [docs/problem-report.md](docs/problem-report.md) and [docs/frame-tools.md](docs/frame-tools.md).

## Building

On Linux: `XWIN_DIR=/path/to/xwin ./build-linux.sh` (clang-cl, lld-link and llvm-rc from LLVM 17 or newer, and the Windows SDK and CRT from
[xwin](https://github.com/Jake-Shadle/xwin)). The result is in `build/release`.

The game must be `FalloutNV.exe` 1.4.0.525. On any other executable the proxy leaves the engine alone.

## Sources and licences

The proxy is under this repository's MIT licence. The engine addresses come from [fnv_decomp](https://github.com/momusdigital/fnv_decomp) (CC0) and
from the 1.x wrapper. `external/miniz` is miniz (MIT) and `external/remix/remix_c.h` is the Remix API header (MIT, NVIDIA).
