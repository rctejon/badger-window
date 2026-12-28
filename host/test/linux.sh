#!/bin/bash
# On any Linux with cc and python3 (no SDL needed): parser, fuzz loop, network code and negative controls
# under ASan + UBSan, then the network code again under TSan. linux.sh WORK_DIR [FUZZ_SECONDS]
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=${1:?work dir}
seconds=${2:-30}
mkdir -p "$work"
bad=0
common=(-std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -pthread)
asan=("${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all)
tsan=("${common[@]}" -fsanitize=thread)
host=("$here/headless.c" "$here/../net.c" "$here/../log.c" "$here/../options.c")
# setarch -R below: gcc 13 TSan cannot start with this kernel's address randomisation
export PYTHONDONTWRITEBYTECODE=1

ok() { if "${@:2}"; then echo "PASS $1"; else echo "FAIL $1"; bad=1; fi; }

cd "$work"
"$here/mutants.sh" "$work" || exit 1
cc "${asan[@]}" "$here/test_protocol.c" "$here/../protocol.c" -o unit &&
  cc "${asan[@]}" "$here/fuzz_protocol.c" "$here/../protocol.c" -o fuzz &&
  cc "${asan[@]}" "${host[@]}" "$here/../protocol.c" -o host-asan &&
  cc "${tsan[@]}" "${host[@]}" "$here/../protocol.c" -o host-tsan || exit 1
if [ -f "$here/../sdl-include/SDL3/SDL.h" ]; then # optional: only checks that main.c compiles on Linux
  ok "main.c compiles against the SDL3 headers" cc "${common[@]}" -fsyntax-only -I "$here/../sdl-include" "$here/../main.c"
fi
ok "parser unit tests, ASan + UBSan" ./unit
ok "fuzz loop, ASan + UBSan" ./fuzz "$seconds"
ok "network code, ASan + UBSan" python3 "$here/socket_tests.py" ./host-asan "$work/asan"
ok "network code, TSan" setarch "$(uname -m)" -R python3 "$here/socket_tests.py" ./host-tsan "$work/tsan"

for check in length hash; do
  broken=("${asan[@]}" -Wno-unused-function -I "$here/..")
  cc "${broken[@]}" "$here/test_protocol.c" "no-$check.c" -o "unit-no-$check" &&
    cc "${broken[@]}" "$here/fuzz_protocol.c" "no-$check.c" -o "fuzz-no-$check" &&
    cc "${broken[@]}" "${host[@]}" "no-$check.c" -o "host-no-$check" || exit 1
  "$here/must_fail.sh" "control, parser without the $check check: unit tests" "$check" ./unit-no-$check || bad=1
  "$here/must_fail.sh" "control, parser without the $check check: fuzz loop" "accepted a message|heap-buffer-overflow|allocation-size-too-big" \
    ./fuzz-no-$check 10 || bad=1
  "$here/must_fail.sh" "control, parser without the $check check: over the socket" "FAIL bad_messages: .*(kept the connection open|closed because of|showed)" \
    python3 "$here/socket_tests.py" ./host-no-$check "$work/no-$check" --only bad_messages || bad=1
done
[ $bad = 0 ] && echo "LINUX: ALL PASS" || echo "LINUX: FAILED"
exit $bad
