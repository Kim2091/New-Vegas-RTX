#!/usr/bin/env bash
# Cross-builds the wrapper (d3d9.dll), the session reporter and the xNVSE plugin
# (fnv_remix_nvse.dll) on Linux with clang-cl and lld-link, for 32-bit Windows.
# The Linux counterpart of build.bat + nvse_plugin/build_plugin.bat.
#
#   ./build-linux.sh                        release build of everything
#   ./build-linux.sh debug                  debug build
#   ./build-linux.sh --release-tag 1.3.0    release build that reports "release 1.3.0"
#   ./build-linux.sh --jobs 8               parallel compiles (default: nproc)
#
# Needs:
#   clang-cl, lld-link, llvm-lib, llvm-rc (LLVM 17 or newer)
#   XWIN_DIR:  the MSVC CRT and Windows SDK for x86, as `xwin splat` lays them
#              out (crt/, sdk/). Get them with
#                xwin --accept-license --arch x86 splat --output "$XWIN_DIR"
#              (https://github.com/Jake-Shadle/xwin; this accepts Microsoft's
#              license for the files).
#   DXSDK_DIR: a folder with Include/d3dx9.h and Lib/x86/d3dx9.lib (the June
#              2010 DirectX SDK; `bsdtar -xf DXSDK_Jun10.exe` extracts it).
# Both default to ../toolchain/{xwin,dxsdk} next to this repository.
#
# Output goes to build/linux/bin/<config>/ (not build/bin, so a Windows build
# in the same checkout isn't overwritten). Differences from build.bat: clang's
# warnings differ from MSVC's, so warnings are not errors; no LTO; PDBs come
# from lld-link.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONFIG=release
RELEASE_TAG=dev
JOBS="$(nproc)"
while [[ $# -gt 0 ]]; do
	case "$1" in
		release|debug) CONFIG="$1"; shift ;;
		--release-tag) RELEASE_TAG="$2"; shift 2 ;;
		--jobs) JOBS="$2"; shift 2 ;;
		*) echo "Unknown argument: $1" >&2; exit 1 ;;
	esac
done

XWIN_DIR="${XWIN_DIR:-$ROOT/../toolchain/xwin}"
DXSDK_DIR="${DXSDK_DIR:-$ROOT/../toolchain/dxsdk}"
for f in "$XWIN_DIR/crt/include/vcruntime.h" "$XWIN_DIR/sdk/include/um/windows.h" \
	"$DXSDK_DIR/Include/d3dx9.h" "$DXSDK_DIR/Lib/x86/d3dx9.lib"; do
	[[ -f "$f" ]] || { echo "ERROR: missing $f (see the header of this script)" >&2; exit 1; }
done
for t in clang-cl lld-link llvm-lib llvm-rc; do
	command -v "$t" >/dev/null || { echo "ERROR: $t not found" >&2; exit 1; }
done

COMMIT="$(git -C "$ROOT" describe --always --dirty --abbrev=7 --exclude='*' 2>/dev/null || echo unknown)"
OUT="$ROOT/build/linux/bin/$CONFIG"
OBJ="$ROOT/build/linux/obj/$CONFIG"
mkdir -p "$OUT" "$OBJ"/{minhook,miniz,imgui,shared,comp,reporter,nvse_plugin}

SYS=(
	/imsvc "$XWIN_DIR/crt/include"
	/imsvc "$XWIN_DIR/sdk/include/ucrt"
	/imsvc "$XWIN_DIR/sdk/include/um"
	/imsvc "$XWIN_DIR/sdk/include/shared"
	/imsvc "$XWIN_DIR/sdk/include/winrt"
)
LIBPATHS=(
	"/libpath:$XWIN_DIR/crt/lib/x86"
	"/libpath:$XWIN_DIR/sdk/lib/um/x86"
	"/libpath:$XWIN_DIR/sdk/lib/ucrt/x86"
	"/libpath:$DXSDK_DIR/Lib/x86"
)
# Base flags for every compile. -fms-compatibility-version matches VS 2022.
BASE=(--target=i686-pc-windows-msvc -fms-compatibility-version=19.40 /nologo "${SYS[@]}"
	/clang:-ffile-prefix-map="$ROOT/=" -Wno-unused-command-line-argument)
if [[ "$CONFIG" == release ]]; then
	CRT=/MT; OPT=(/O2 /Oi /Gy /GF /Z7 /DNDEBUG)
else
	CRT=/MTd; OPT=(/Od /Z7 /DDEBUG /D_DEBUG)
fi
# The project's C++ flags (build.bat's CF, without /WX, /MP, /Zm, /GL).
CF=("${BASE[@]}" /std:c++latest /W4 /EHsc $CRT "${OPT[@]}"
	/D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS /D_WINDOWS /DWIN32
	"/DFNVR_COMMIT=$COMMIT" "/DFNVR_RELEASE=$RELEASE_TAG"
	-Wno-microsoft-cast -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare
	-Wno-unused-function -Wno-unused-variable -Wno-unused-private-field -Wno-deprecated-declarations
	-Wno-nonportable-include-path -Wno-pragma-pack -Wno-unknown-pragmas -Wno-c++98-compat
	-Wno-invalid-offsetof -Wno-microsoft-goto -Wno-language-extension-token)
LINK_DEBUG=(/debug "/pdbaltpath:%_PDB%")
[[ "$CONFIG" == release ]] && LINK_OPT=(/opt:ref /opt:icf) || LINK_OPT=()

# compile <obj dir> <flags...> -- <sources...>: one object per source, in parallel.
compile() {
	local dir="$1"; shift
	local flags=()
	while [[ "$1" != -- ]]; do flags+=("$1"); shift; done
	shift
	printf '%s\0' "$@" | xargs -0 -P "$JOBS" -I{} sh -c '
		src="$1"; shift; dir="$1"; shift
		name=$(basename "$src"); name="${name%.*}"
		# Same-named sources in different folders get distinct objects.
		hash=$(printf %s "$src" | md5sum | cut -c1-6)
		clang-cl "$@" /c "/Fo$dir/$name-$hash.obj" "$src" 2>&1 | grep -v "^$" || true
		test -f "$dir/$name-$hash.obj"
	' _ {} "$dir" "${flags[@]}"
}

echo "=== New Vegas RTX Linux cross-build ==="
echo "Config:  $CONFIG   Commit: $COMMIT   Release: $RELEASE_TAG"
echo "XWIN:    $XWIN_DIR"
echo "DXSDK:   $DXSDK_DIR"
echo "Output:  $OUT"

DEPS="$ROOT/deps"
SRC="$ROOT/src"
INC=(/I"$SRC" /I"$DEPS/bridge_api" /I"$DXSDK_DIR/Include" /I"$DEPS/imgui" /I"$DEPS/minhook/include"
	/I"$DEPS/xxhash" /I"$DEPS/miniz")

echo "[1/7] minhook"
rm -f "$OBJ"/minhook/*.obj
compile "$OBJ/minhook" "${BASE[@]}" /W0 $CRT /O2 /I"$DEPS/minhook/include" -- \
	"$DEPS"/minhook/src/{buffer.c,hook.c,trampoline.c} "$DEPS"/minhook/src/hde/{hde32.c,hde64.c}
llvm-lib /nologo "/out:$OUT/minhook.lib" "$OBJ"/minhook/*.obj

echo "[2/7] miniz"
rm -f "$OBJ"/miniz/*.obj
MZ_DEF=(/DMINIZ_NO_STDIO /DMINIZ_NO_TIME /DMINIZ_NO_ARCHIVE_APIS /DMINIZ_NO_ZLIB_COMPATIBLE_NAMES)
compile "$OBJ/miniz" "${BASE[@]}" /W0 $CRT /O2 "${MZ_DEF[@]}" -- "$DEPS/miniz/miniz.c"
llvm-lib /nologo "/out:$OUT/miniz.lib" "$OBJ"/miniz/*.obj

echo "[3/7] imgui"
rm -f "$OBJ"/imgui/*.obj
IM="$DEPS/imgui"
compile "$OBJ/imgui" "${BASE[@]}" /W0 /std:c++latest $CRT /O2 /EHsc /I"$IM" -- \
	"$IM"/{imgui.cpp,imgui_demo.cpp,imgui_draw.cpp,imgui_tables.cpp,imgui_widgets.cpp} \
	"$IM"/backends/{imgui_impl_dx9.cpp,imgui_impl_win32.cpp} "$IM/misc/cpp/imgui_stdlib.cpp"
llvm-lib /nologo "/out:$OUT/imgui.lib" "$OBJ"/imgui/*.obj

echo "[4/7] _shared"
rm -f "$OBJ"/shared/*.obj "$OBJ"/shared/*.pch
clang-cl "${CF[@]}" /I"$SRC/shared" "${INC[@]}" /c /Yc"std_include.hpp" /Fp"$OBJ/shared/shared.pch" \
	/Fo"$OBJ/shared/std_include.obj" "$SRC/shared/std_include.cpp"
# MSVC finds the PCH header through the includer chain; clang-cl needs it on the path.
compile "$OBJ/shared" "${CF[@]}" /I"$SRC/shared" "${INC[@]}" /Yu"std_include.hpp" /Fp"$OBJ/shared/shared.pch" -- \
	"$SRC"/shared/common/{config.cpp,ffp_state.cpp,flags.cpp,imgui_helper.cpp,loader.cpp,log.cpp,remix_api.cpp} \
	"$SRC/shared/globals.cpp" "$SRC/shared/utils/utils.cpp"
llvm-lib /nologo "/out:$OUT/_shared.lib" "$OBJ"/shared/*.obj

echo "[5/7] remix-comp (d3d9.dll)"
rm -f "$OBJ"/comp/*.obj "$OBJ"/comp/*.pch
COMP="$SRC/comp"
clang-cl "${CF[@]}" /I"$COMP" "${INC[@]}" /c /Yc"std_include.hpp" /Fp"$OBJ/comp/comp.pch" \
	/Fo"$OBJ/comp/std_include.obj" "$COMP/std_include.cpp"
mapfile -d '' COMP_SRCS < <(find "$COMP" -name '*.cpp' ! -name std_include.cpp -print0 | sort -z)
compile "$OBJ/comp" "${CF[@]}" /I"$COMP" "${INC[@]}" /Yu"std_include.hpp" /Fp"$OBJ/comp/comp.pch" -- "${COMP_SRCS[@]}"
lld-link /nologo /dll /subsystem:windows /machine:x86 "${LINK_DEBUG[@]}" "${LINK_OPT[@]}" "${LIBPATHS[@]}" \
	/def:"$ROOT/d3d9.def" /out:"$OUT/d3d9.dll" /pdb:"$OUT/remix-comp.pdb" \
	"$OBJ"/comp/*.obj "$OUT/_shared.lib" "$OUT/imgui.lib" "$OUT/minhook.lib" "$OUT/miniz.lib" \
	d3dx9.lib dxguid.lib psapi.lib user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib

echo "[6/7] NewVegasRTX-Reporter.exe"
rm -f "$OBJ"/reporter/*.obj
IFS='.-+' read -r RV_MAJ RV_MIN RV_PAT _ <<< "$RELEASE_TAG.0.0.0"
num() { [[ "$1" =~ ^[0-9]+$ ]] && echo "$1" || echo 0; }
printf '#define FNVR_VERSION_NUM %s,%s,%s,0\n#define FNVR_VERSION_STR "%s"\n' \
	"$(num "$RV_MAJ")" "$(num "$RV_MIN")" "$(num "$RV_PAT")" "$RELEASE_TAG" > "$OBJ/reporter/reporter_version.h"
llvm-rc /nologo /I "$OBJ/reporter" /I "$XWIN_DIR/sdk/include/um" /I "$XWIN_DIR/sdk/include/shared" \
	/fo "$OBJ/reporter/reporter.res" "$SRC/reporter/reporter.rc"
compile "$OBJ/reporter" "${CF[@]}" /I"$SRC/reporter" /I"$SRC" /I"$DEPS/miniz" -- \
	"$SRC/reporter/reporter.cpp" "$SRC/comp/game/session_zip.cpp" "$SRC/comp/game/zip_store.cpp"
lld-link /nologo /subsystem:windows /machine:x86 "${LINK_DEBUG[@]}" "${LINK_OPT[@]}" "${LIBPATHS[@]}" \
	/manifest:embed "/manifestuac:level='asInvoker' uiAccess='false'" \
	/out:"$OUT/NewVegasRTX-Reporter.exe" /pdb:"$OUT/NewVegasRTX-Reporter.pdb" \
	"$OBJ"/reporter/*.obj "$OBJ/reporter/reporter.res" "$OUT/miniz.lib" user32.lib shell32.lib advapi32.lib

echo "[7/7] fnv_remix_nvse.dll"
rm -f "$OBJ"/nvse_plugin/*.obj
PLUGIN="$ROOT/nvse_plugin"
PF=("${BASE[@]}" /std:c++latest /W4 /EHsc $CRT "${OPT[@]}" /DWIN32 /D_WINDOWS "/DFNVR_COMMIT=$COMMIT"
	/I"$PLUGIN/src" /I"$SRC" -Wno-microsoft-cast -Wno-unused-parameter -Wno-missing-field-initializers
	-Wno-sign-compare -Wno-unused-function -Wno-invalid-offsetof -Wno-unknown-pragmas)
compile "$OBJ/nvse_plugin" "${PF[@]}" -- "$PLUGIN"/src/*.cpp
lld-link /nologo /dll /subsystem:windows /machine:x86 "${LINK_DEBUG[@]}" /opt:ref /opt:icf "${LIBPATHS[@]}" \
	/def:"$PLUGIN/exports.def" /out:"$OUT/fnv_remix_nvse.dll" /pdb:"$OUT/fnv_remix_nvse.pdb" \
	"$OBJ"/nvse_plugin/*.obj psapi.lib user32.lib kernel32.lib

cp -f "$ROOT/remix-comp.ini" "$OUT/remix-comp.ini"
cp -f "$PLUGIN/fnv_remix_nvse.ini" "$OUT/fnv_remix_nvse.ini"
if [[ -d "$ROOT/Data/Config/NewVegasRTX/Scopes" ]]; then
	mkdir -p "$OUT/Data/Config/NewVegasRTX/Scopes"
	cp -f "$ROOT"/Data/Config/NewVegasRTX/Scopes/*.ini "$OUT/Data/Config/NewVegasRTX/Scopes/"
fi
# Light and emissive tuning rules (docs/light-tuning.md).
for d in Lights Emissive; do
	if [[ -d "$ROOT/Data/Config/NewVegasRTX/$d" ]]; then
		mkdir -p "$OUT/Data/Config/NewVegasRTX/$d"
		cp -f "$ROOT"/Data/Config/NewVegasRTX/$d/*.ini "$OUT/Data/Config/NewVegasRTX/$d/"
	fi
done
echo "=== Build succeeded: $OUT ==="
