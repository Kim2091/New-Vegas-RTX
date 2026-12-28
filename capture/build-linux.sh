#!/usr/bin/env bash
# Cross-builds the proxy (a d3d9.dll for 32-bit Windows), the problem reporter for Fallout: New Vegas and the frame tools on Linux with
# clang-cl and lld-link.
#
#   ./build-linux.sh            release build
#   ./build-linux.sh debug      debug build
#
# Needs clang-cl, lld-link and llvm-rc (LLVM 17 or newer), and XWIN_DIR: the MSVC CRT and Windows SDK for x86 as
# `xwin --accept-license --arch x86 splat --output "$XWIN_DIR"` lays them out. It defaults to `xwin` in this folder.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONFIG="${1:-release}"
XWIN_DIR="${XWIN_DIR:-$ROOT/xwin}"
for f in "$XWIN_DIR/crt/include/vcruntime.h" "$XWIN_DIR/sdk/include/shared/d3d9.h"; do
	[[ -f "$f" ]] || { echo "ERROR: missing $f" >&2; exit 1; }
done

OUT="$ROOT/build/$CONFIG"
OBJ="$ROOT/build/obj/$CONFIG"
mkdir -p "$OUT" "$OBJ"

SYS=(/imsvc "$XWIN_DIR/crt/include" /imsvc "$XWIN_DIR/sdk/include/ucrt" /imsvc "$XWIN_DIR/sdk/include/um"
	/imsvc "$XWIN_DIR/sdk/include/shared")
if [[ "$CONFIG" == release ]]; then OPT=(/O2 /MT /DNDEBUG); else OPT=(/Od /MTd /DDEBUG); fi
CF=(--target=i686-pc-windows-msvc -fms-compatibility-version=19.40 /nologo "${SYS[@]}" /std:c++20 /EHsc /W3 /Z7
	"${OPT[@]}" -fms-extensions /D_CRT_SECURE_NO_WARNINGS -Wno-microsoft-cast -Wno-unused-command-line-argument -Wno-language-extension-token)

compile() {   # folder of objects, defines..., sources...
	mkdir -p "$OBJ/$1"
	local dir="$OBJ/$1" src
	shift
	local more=()
	while [[ "$1" != *.cpp ]]; do more+=("$1"); shift; done
	for src in "$@"; do clang-cl "${CF[@]}" "${more[@]}" /c "/Fo$dir/$(basename "${src%.cpp}").obj" "$src"; done
}
LINK=(/nologo /ignore:4099 /machine:x86 /debug /pdbaltpath:%_PDB% "/libpath:$XWIN_DIR/crt/lib/x86" "/libpath:$XWIN_DIR/sdk/lib/um/x86"
	"/libpath:$XWIN_DIR/sdk/lib/ucrt/x86" kernel32.lib user32.lib dxguid.lib)

compile proxy "$ROOT"/src/trace/*.cpp "$ROOT"/src/framecap/*.cpp "$ROOT"/src/report/*.cpp
lld-link "${LINK[@]}" /dll "/out:$OUT/d3d9.dll" "/def:$ROOT/src/trace/d3d9.def" "$OBJ"/proxy/*.obj
echo "Built $OUT/d3d9.dll"

# The problem reporter (docs/problem-report.md) and the program that tests it (tools/fnv/test_report.py).
MZ=(/DMINIZ_NO_STDIO /DMINIZ_NO_TIME /DMINIZ_NO_ARCHIVE_APIS /DMINIZ_NO_ZLIB_COMPATIBLE_NAMES)
compile reporter "${MZ[@]}" "$ROOT"/src/reporter/*.cpp
clang-cl "${CF[@]/\/std:c++20/\/std:c17}" "${MZ[@]}" /w /c "/Fo$OBJ/reporter/miniz.obj" "$ROOT/external/miniz/miniz.c"
llvm-rc /nologo /I "$XWIN_DIR/sdk/include/um" /I "$XWIN_DIR/sdk/include/shared" /fo "$OBJ/reporter/reporter.res" "$ROOT/src/reporter/reporter.rc"
lld-link "${LINK[@]}" /subsystem:windows /opt:ref /opt:icf /manifest:embed "/manifestuac:level='asInvoker' uiAccess='false'" \
	"/out:$OUT/NewVegasRTX-Reporter.exe" "$OBJ"/reporter/*.obj "$OBJ/reporter/reporter.res" shell32.lib advapi32.lib
compile reporttest /Oy- "$ROOT"/src/reporttest/*.cpp "$ROOT/src/report/report.cpp" "$ROOT/src/reporter/window.cpp" "$ROOT/src/reporter/text.cpp"
lld-link "${LINK[@]}" /subsystem:console "/out:$OUT/report_testgame.exe" "$OBJ"/reporttest/{main,report,window,text}.obj shell32.lib advapi32.lib
# This one passes for FalloutNV.exe with the proxy: the same address and link time stamp, and memory where the game has its data.
lld-link "${LINK[@]}" /subsystem:console /base:0x400000 /fixed /timestamp:0x4E0D50ED "/out:$OUT/report_testproxy.exe" "$OBJ"/reporttest/proxy.obj d3d9.lib
echo "Built $OUT/NewVegasRTX-Reporter.exe, report_testgame.exe and report_testproxy.exe"

# The frame replayer and the test program for the frame tools (docs/frame-tools.md).
compile replay "$ROOT"/src/replay/*.cpp "$ROOT/src/framecap/format.cpp"
lld-link "${LINK[@]}" /subsystem:console /largeaddressaware "/out:$OUT/framecap_replay.exe" "$OBJ"/replay/*.obj
compile testhost "$ROOT"/src/testhost/*.cpp
lld-link "${LINK[@]}" /subsystem:console "/out:$OUT/framecap_testhost.exe" "$OBJ"/testhost/*.obj d3d9.lib
echo "Built $OUT/framecap_replay.exe and framecap_testhost.exe"
