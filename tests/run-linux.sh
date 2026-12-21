#!/usr/bin/env bash
# Builds every test in tests/ with clang-cl and lld-link (as build-linux.sh
# does) and runs it under Wine. The Linux counterpart of the build_test.bat
# files; each test is built with the same sources and flags as its .bat.
#
#   tests/run-linux.sh                  all tests
#   tests/run-linux.sh guard sampler    only these
#
# Needs what build-linux.sh needs (XWIN_DIR, clang-cl, lld-link), plus wine.
# WINEPREFIX defaults to build/wine-tests in this checkout (made on first use).
# Output goes to build/linux/tests/<name>/. Exit code: the number of tests
# that failed to build or run.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
XWIN_DIR="${XWIN_DIR:-$ROOT/../toolchain/xwin}"
[[ -f "$XWIN_DIR/crt/include/vcruntime.h" ]] || { echo "ERROR: missing $XWIN_DIR (see build-linux.sh)" >&2; exit 1; }
for t in clang-cl lld-link wine; do
	command -v "$t" >/dev/null || { echo "ERROR: $t not found" >&2; exit 1; }
done
export WINEPREFIX="${WINEPREFIX:-$ROOT/build/wine-tests}"
export WINEDEBUG="${WINEDEBUG:--all}"

SYS=(/imsvc "$XWIN_DIR/crt/include" /imsvc "$XWIN_DIR/sdk/include/ucrt" /imsvc "$XWIN_DIR/sdk/include/um"
	/imsvc "$XWIN_DIR/sdk/include/shared")
LIBS=("/libpath:$XWIN_DIR/crt/lib/x86" "/libpath:$XWIN_DIR/sdk/lib/um/x86" "/libpath:$XWIN_DIR/sdk/lib/ucrt/x86")
CXX=(--target=i686-pc-windows-msvc -fms-compatibility-version=19.40 /nologo "${SYS[@]}" /std:c++latest /W4
	/EHsc /MT /O2 -Wno-unused-command-line-argument)
SRC="$ROOT/src"
T="$ROOT/tests"
MH="$ROOT/deps/minhook"

# name | extra flags (/WX as in the .bat) | includes | sources (space separated, relative to ROOT) | libraries
TESTS=(
	"alpha_flags||/I$SRC|tests/alpha_flags/alpha_flags_test.cpp|"
	"guard|/WX|/I$ROOT/nvse_plugin/src /I$SRC|tests/guard/guard_test.cpp nvse_plugin/src/guard.cpp|"
	"hook_chain|/WX|/I$T/hook_chain /I$SRC /I$MH/include|tests/hook_chain/hook_chain_test.cpp src/comp/game/call_chain.cpp|minhook"
	"light_tuning|/WX|/I$T/light_tuning /I$SRC|tests/light_tuning/light_rules_test.cpp src/comp/game/light_rules.cpp|"
	"log_format|/WX|/I$SRC|tests/log_format/log_format_test.cpp|"
	"remix_header|/WX -Wno-missing-field-initializers|/I$ROOT/deps/bridge_api|tests/remix_header/remix_header_test.cpp|"
	"sampler|/WX|/I$T/sampler /I$SRC|tests/sampler/sampler_test.cpp src/comp/game/sampler.cpp|psapi.lib"
	"scope_fit|/WX|/I$T/scope_fit /I$SRC|tests/scope_fit/scope_fit_test.cpp src/comp/game/scope_fit.cpp|"
	"shared_mesh_keys||/I$SRC /I$ROOT/deps/xxhash|tests/shared_mesh_keys/shared_mesh_keys_test.cpp|"
)

want=("$@")
failed=0
for entry in "${TESTS[@]}"; do
	IFS='|' read -r name wx incs srcs libs <<<"$entry"
	if [[ ${#want[@]} -gt 0 && ! " ${want[*]} " == *" $name "* ]]; then continue; fi
	out="$ROOT/build/linux/tests/$name"
	rm -rf "$out"; mkdir -p "$out"
	read -r -a inc_arr <<<"$incs"
	read -r -a src_arr <<<"$srcs"
	objs=()
	ok=1
	for s in "${src_arr[@]}"; do
		o="$out/$(basename "${s%.*}").obj"
		clang-cl "${CXX[@]}" $wx "${inc_arr[@]}" /c "/Fo$o" "$ROOT/$s" >"$out/build.log" 2>&1 || { ok=0; break; }
		objs+=("$o")
	done
	link_libs=()
	if [[ $ok == 1 && "$libs" == *minhook* ]]; then
		for c in buffer.c hook.c trampoline.c hde/hde32.c; do
			o="$out/mh_$(basename "${c%.*}").obj"
			clang-cl --target=i686-pc-windows-msvc /nologo "${SYS[@]}" /W0 /O2 /MT /I"$MH/include" /c "/Fo$o" \
				"$MH/src/$c" >>"$out/build.log" 2>&1 || { ok=0; break; }
			objs+=("$o")
		done
	elif [[ -n "$libs" ]]; then
		link_libs=($libs)
	fi
	if [[ $ok == 1 ]]; then
		lld-link /nologo /machine:x86 /subsystem:console "${LIBS[@]}" "/out:$out/${name}_test.exe" "${objs[@]}" \
			"${link_libs[@]}" >>"$out/build.log" 2>&1 || ok=0
	fi
	if [[ $ok != 1 ]]; then
		echo "FAIL  $name (build, see $out/build.log)"
		grep -E "error" "$out/build.log" | head -5
		failed=$((failed + 1))
		continue
	fi
	(cd "$out" && wine "./${name}_test.exe") >"$out/run.log" 2>&1
	rc=$?
	if [[ $rc == 0 ]]; then
		echo "PASS  $name ($(grep -cv '^$' "$out/run.log") lines of output, $out/run.log)"
	else
		echo "FAIL  $name (exit $rc, see $out/run.log)"
		tail -5 "$out/run.log"
		failed=$((failed + 1))
	fi
done
echo "=== $failed failed ==="
exit "$failed"
