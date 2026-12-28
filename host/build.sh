#!/bin/bash
# build.sh [release|ubsan|asan]   -> $BADGER_HOME/build/host/badger-window[-ubsan|-asan]
# asan is ASan + UBSan. With Apple clang 17 on macOS 27 the ASan runtime hangs before main() in any program,
# so on such a Mac the tests use ubsan with Guard Malloc and run ASan on Linux (test/linux.sh).
# PROTOCOL_C, OUT and CFLAGS let the tests build with a broken parser on purpose.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
home=${BADGER_HOME:-$HOME/.badger-vm}
kind=${1:-release}
out=$home/build/host
mkdir -p "$out"
case $kind in
  release) flags=(-O2) name=badger-window ;;
  asan) flags=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all) name=badger-window-asan ;;
  ubsan) flags=(-O1 -g -fsanitize=undefined -fno-sanitize-recover=all) name=badger-window-ubsan ;;
  *) echo "usage: build.sh [release|ubsan|asan]" >&2; exit 2 ;;
esac
if [ "$(uname)" = Darwin ]; then
  [ -d "$home/sdl3/SDL3.framework" ] || { echo "run host/fetch-sdl3.sh first" >&2; exit 1; }
  sdl=(-F "$home/sdl3" -framework SDL3 -Wl,-rpath,"$home/sdl3")
else
  read -ra sdl <<< "$(pkg-config --cflags --libs sdl3)"
  flags+=(-D_GNU_SOURCE)
fi
target=${OUT:-$out/$name}
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} "${flags[@]}" -I "$here" \
  "$here/main.c" "$here/options.c" "$here/net.c" "$here/log.c" "${PROTOCOL_C:-$here/protocol.c}" -pthread "${sdl[@]}" -o "$target"
echo "$target"
