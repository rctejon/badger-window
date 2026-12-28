#!/bin/bash
# Guest: the checker has to reject three broken copies, each for the goal that guards what was removed.
set -uo pipefail
here=$(cd "$(dirname "$0")/.." && pwd); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
failed=0
# Usage: control NAME FILE FUNCTION GOAL, with the text to remove on standard input
control() {
  local copy="$work/$1" out code
  mkdir "$copy" && cp -r "$here"/{BUILD.bazel,src,specs,proofs} "$copy" || exit 2
  python3 -I -c '
import sys
path, old = sys.argv[1], sys.stdin.read(); text = open(path).read()
assert text.count(old) == 1, "the text to remove is not there exactly once"
open(path, "w").write(text.replace(old, ""))' "$copy/$2" || exit 2
  out=$(bash "$here/tools/check.sh" "$copy" 2>&1); code=$?
  # It has to fail on that open goal, and not on a missing toolchain or a syntax error.
  if [ $code -ne 0 ] && grep -qF "\`$3\` has goals that its tactic doesn't prove" <<< "$out" && grep -qE "goal $4[ ,]" <<< "$out"; then
    echo "PASS: $1 rejected, $3: $(grep -oE "goal $4[ ,][^:]*" <<< "$out" | head -1)"
  else
    echo "FAIL: $1 (exit $code)"; tail -40 <<< "$out"; failed=1
  fi
}
# A FRAME whose length isn't that of its picture
control picture_length src/header.rt header-check returns-then-kind-eq2-clause-sound <<'E2'
        if h.length != h.width as u32 * h.height as u32 * 4 {
            return Some(Bad::Length);
        }
E2
# Without this, a message can be longer than the buffer for it.
control payload_bound src/link.rt link-impl-Link-push invariant_of-self-then-have-lt32 <<'E2'
            if let Some(bad) = self.admit(header) {
                return Step::Refused(bad);
            }
E2
# The literal case: without the length check, an index can leave the buffer.
control text_length src/code.rt code-parse_code in_bounds-text <<'E2'
    if text.len() != 32 {
        return None;
    }
E2
exit $failed
