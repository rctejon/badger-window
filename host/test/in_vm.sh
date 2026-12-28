#!/bin/bash
# Runs linux.sh inside the Badger VM on a copy of host/, and removes the copy. in_vm.sh LOG_DIR [FUZZ_SECONDS]
set -uo pipefail
host=$(cd "$(dirname "$0")/.." && pwd)
home=${BADGER_HOME:-$HOME/.badger-vm}
. "$home/env.sh"
headers=$home/sdl3/SDL3.framework/Versions/A/Headers
mkdir -p "$1"
stage=$(mktemp -d)
cp -R "$host/." "$stage/"
mkdir "$stage/sdl-include" && cp -R "$headers" "$stage/sdl-include/SDL3"
COPYFILE_DISABLE=1 tar -C "$stage" -cf - . | limactl shell --workdir / badger-rosetta bash -c '
  d=$(mktemp -d) && trap "rm -rf $d" EXIT && mkdir $d/src $d/work && tar -C $d/src -xf - 2>/dev/null
  timeout 600 bash $d/src/test/linux.sh $d/work '"${2:-30}"' 2>&1' | tee "$1/linux.log"
code=${PIPESTATUS[1]}
rm -rf "$stage"
exit "$code"
