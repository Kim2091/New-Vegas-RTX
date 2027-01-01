# Fallout: New Vegas problem report

When the game ends, however it ends, one zip with everything needed to find a fault lies in `rtx-remix\logs\archive\` of the game
folder: `NewVegasRTX-report_<start of the game>.zip`. After a crash or a hang a window shows where it is, with the buttons Show File
and Copy Path. New Vegas RTX 1.4.0 had the same. This is a smaller version for the proxy.

`NewVegasRTX-Reporter.exe` makes it. It has to lie beside `d3d9.dll`. Without it the game runs as before and there is no report. The
program opens no network connection. The player sends the zip.

## What is in the zip

| File | What it is |
|---|---|
| `session.txt` | version, how the game ended, exit code, start and end, frames, the player's last place, hangs, Windows, graphics card and driver, memory, the game's address space, sizes and dates of the installed files |
| `loadorder.txt` | the plugins as the game loaded them, the NVSE plugins and all other DLLs in the game with version and path, without those of Windows |
| `FalloutNV_trace.log`, `nvse.log` and other logs of the game folder | `*.log` |
| `nvse-plugins/` | `*.log` of `Data\NVSE\Plugins` |
| `crash-logs/` | what Crash Logger wrote into `Crash Logs` |
| `remix-dxvk.log`, `bridge32.log`, `bridge64.log` | `*.log`, `*.txt` and `*.dmp` of `rtx-remix\logs` |
| `renderer-crash/` | the runtime's own minidumps |
| `crash-<time>.txt`, `crash-<time>.dmp` | a crash: the exception, its address as module and offset, the calls that led there, the address space left, registers, modules, and a minidump |
| `hang-<time>.dmp` | a minidump of a hang |
| `config/` | `rtx.conf`, `user.conf`, `dxvk.conf`, `bridge.conf`, `nvtf.ini`, and `Fallout.ini`, `FalloutPrefs.ini` and `FalloutCustom.ini` from the folder where this game reads them |
| `VERSION.txt` | the package's |

Logs count when they were written to since the game started. The settings are always there, as they are at the end, or
as they were last seen when a mod manager has taken them out of the game folder by then. Of a log longer
than 32 MB only the first 4 MB and the last 28 MB are packed.

The Windows user name, the name of the user's folder and its short form (`JOHNSM~1`) are replaced by `<user>` in every text, and by
as many `x` in minidumps and in names of files. A name of one or two letters is replaced only where it is a folder below `Users`.

The ten newest zips stay. Older ones are deleted, but only files that are named like the zips of this program.

## How it works

- `src/report/` is the game's side, in `d3d9.dll`. At the first `Direct3DCreate9` it makes a small shared memory and a thread starts the
  reporter. At the end of every frame it counts the frame and reads the clock. Every five seconds it writes down the player's place,
  and the plugins once they are loaded (`src/trace/fnv_report.cpp`). The game's memory is only read.
- `src/reporter/` is the program. It runs with low priority, waits for the game to end, waits up to 10 seconds for the renderer's
  process, which writes its last lines later, and packs the zip. It reads the settings and the renderer's logs before that wait and
  again after it, and the settings and the list of installed files also at the start: Root Builder for Mod Organizer 2 takes the files
  out of the game folder as soon as the game has ended. Since the game starts it, it sees the same virtual file system of Mod
  Organizer 2 as the game. The window shows where the file really is, as usvfs says.
- **A crash**: at the first frame the proxy puts its handler for unhandled exceptions in front of the one that is there, which can be
  Crash Logger's or the game's own. The handler tells the reporter which thread crashed and waits for it, 20 seconds at most. The
  reporter reads the game's memory from outside and writes the text and the minidump. The game itself needs no memory for that, and
  often has none left. Then the handler that was there before runs as usual. When it brings the game back, the session goes on.
  Crash Logger can also take a crash first and end the game with exit code 0. Then its own log of the session says that it was a crash.
- **A hang**: no frame for 60 seconds, with the game in front, and neither on its loading screen nor in a debugger. The reporter writes
  a minidump. When the frames come again, `session.txt` says so. The first start of the game, which compiles shaders, can look like a
  hang. That costs nothing but a small file.
- **How it ended** comes from the exit code, from whether the process ended by itself, from the crash and the hang, and from the engine's
  own mark that it is closing. A crash while the game closes is in the report, but no window comes up for it.

What it cannot do:

- A crash that ends the process on the spot (a fail-fast, a damaged heap) reaches no handler. There is a zip and a window, but no text
  about the crash and no minidump. `==== exception` in `FalloutNV_trace.log` can still help.
- When the whole computer goes down, there is no zip for that session.
- A second start of the game within the 10 seconds that the renderer needs to end can replace the renderer's logs before they are packed.

## Switches

| Environment variable | What it does |
|---|---|
| `FNV_PROXY_REPORTER=0` | no report |
| `FNV_PROXY_REPORTER=1` | a report also in automated test runs |
| `FNV_PROXY_COMMANDS=1` | an automated test run, so no report without the line above |

`FalloutNV_trace.log` has a line that starts with `Problem report:`. It is missing when the switches leave the report out.

## Testing it without the game

`tools/fnv/test_report.py`, on a hidden display, since windows open. `report_testgame.exe` has the game's side in it and quits, crashes,
hangs and is killed in 14 ways. `report_testproxy.exe` passes for `FalloutNV.exe` and loads the real `d3d9.dll`, with data at the
addresses that the proxy reads. The script reads every zip and compares it with what should be in it.

## Licence

The compression is miniz 3.1.2 (`external/miniz`, unchanged, MIT licence). Its notice, `external/miniz/LICENSE`, has to be in the
licences file of every package that has `NewVegasRTX-Reporter.exe` in it.
