#!/usr/bin/env bash
# Compiles the shipped RemixFX effects (assets/remix-shaders/*.remixfx.slang)
# to the .spv files the runtime loads when the player has no slangc.exe: one
# file per pass entry point, named <file>.remixfx.<entry>.spv beside the
# source, with the command line the runtime itself uses
# (rtx_external_effects.cpp, compileEffect) and the texture defines in
# declaration order.
#
#   tools/remixfx/build_spv.sh [effect.remixfx.slang ...]
#
# SLANGC: the slangc to run (default: slangc on PATH). On Linux a Windows
# slangc.exe works through a wrapper that runs it under Wine.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SLANGC="${SLANGC:-slangc}"
files=("$@")
[[ ${#files[@]} -gt 0 ]] || files=("$ROOT"/assets/remix-shaders/*.remixfx.slang)

for src in "${files[@]}"; do
	dir="$(dirname "$src")"
	base="$(basename "$src" .remixfx.slang)"
	defines=()
	i=0
	# Textures, in declaration order: `texture.<id> = ...` or `texture.<id>.file = ...`.
	while read -r id; do
		defines+=("-DREMIXFX_TEX_${id}=${i}")
		i=$((i + 1))
	done < <(sed -n -E 's/^[[:space:]]*\/\/! remixfx texture\.([A-Za-z_][A-Za-z0-9_]*)(\.file)?[[:space:]]*=.*/\1/p' "$src")
	entries=$(sed -n -E 's/^[[:space:]]*\/\/! remixfx pass\.[A-Za-z0-9_]+[[:space:]]*=.*entry[[:space:]]+([A-Za-z_][A-Za-z0-9_]*).*/\1/p' "$src")
	[[ -n $entries ]] || entries=main
	for entry in $entries; do
		out="$dir/$base.remixfx.$entry.spv"
		(cd "$dir" && "$SLANGC" -entry "$entry" -target spirv -zero-initialize -emit-spirv-directly \
			-matrix-layout-column-major -fvk-use-scalar-layout -D__SLANG__ "${defines[@]}" \
			-I . -o "$(basename "$out")" "$(basename "$src")")
		echo "$out"
	done
done
