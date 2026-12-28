#!/bin/bash
# All host tests. run.sh OUT_DIR [--no-window] [--no-vm] [FUZZ_SECONDS]
# macOS: UBSan + Guard Malloc here, ASan and TSan in the Badger VM, then the real window (e4.py).
# Linux: linux.sh alone.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: run.sh OUT_DIR [--no-window] [--no-vm] [FUZZ_SECONDS]}
shift
window=1 vm=1 seconds=30
for a in "$@"; do
  case $a in --no-window) window=0 ;; --no-vm) vm=0 ;; *) seconds=$a ;; esac
done
mkdir -p "$out" && out=$(cd "$out" && pwd)
export PYTHONDONTWRITEBYTECODE=1
[ "$(uname)" = Darwin ] || exec "$here/linux.sh" "$out" "$seconds"

home=${BADGER_HOME:-$HOME/.badger-vm}
build=$home/build/host
bad=0
step() { # NAME COMMAND...
  if "${@:2}"; then echo "PASS $1"; else echo "FAIL $1"; bad=1; fi
}
guarded() { DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib "$@" 2> >(grep -v GuardMalloc >&2); }

"$here/../build.sh" release && "$here/../build.sh" ubsan && "$here/mutants.sh" "$build" || exit 1
flags=(-std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=undefined -fno-sanitize-recover=all)
clang "${flags[@]}" "$here/test_protocol.c" "$here/../protocol.c" -o "$build/unit" &&
  clang "${flags[@]}" "$here/fuzz_protocol.c" "$here/../protocol.c" -o "$build/fuzz" || exit 1
step "parser unit tests, UBSan + Guard Malloc" guarded "$build/unit"
step "fuzz loop, UBSan" "$build/fuzz" 5

# No window here: SDL's dummy video driver and software renderer, the rest of the host is the same.
quiet=(env SDL_VIDEO_DRIVER=dummy SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1 python3 "$here/socket_tests.py")
step "SDL host over the socket, UBSan" "${quiet[@]}" "$build/badger-window-ubsan" "$out/mac" --sdl
for check in length hash; do
  PROTOCOL_C=$build/no-$check.c OUT=$build/host-no-$check CFLAGS=-Wno-unused-function "$here/../build.sh" ubsan > /dev/null || exit 1
  "$here/must_fail.sh" "control, SDL host without the $check check" \
    "FAIL bad_messages: .*(kept the connection open|closed because of|showed|ended with)" \
    "${quiet[@]}" "$build/host-no-$check" "$out/mac-no-$check" --only bad_messages || bad=1
done
if [ $vm = 1 ]; then step "ASan and TSan in the VM" "$here/in_vm.sh" "$out/linux" "$seconds"; else echo "NOT RUN: ASan and TSan in the VM"; fi
if [ $window = 1 ]; then step "E4, the real window" python3 "$here/e4.py" "$build/badger-window" "$out"; else echo "NOT RUN: the real window"; fi
[ $bad = 0 ] && echo "HOST: ALL STEPS THAT RAN PASS" || echo "HOST: FAILED"
exit $bad
