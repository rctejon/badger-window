#!/bin/bash
# Guest: compile the crates and check their proofs. Usage: tools/check.sh [REPO_DIR] [--all]
# Without --all it is only `badger_window`, the proved crate. With it, also that crate's tests, the shell and the pattern
# program, whose executable goes to $PATTERN_OUT (default: ~/badger_window_pattern).
# It builds them as packages of Rattle's own workspace, from a copy, so the checked library there is reused.
set -uo pipefail
all=; repo=; for it in "$@"; do if [ "$it" = --all ]; then all=1; else repo=$it; fi; done
repo=$(cd "${repo:-$(dirname "$0")/..}" && pwd) || exit 2
rattle=${RATTLE_DIR:-/opt/badger/rattle/rattle}
overlay=$(mktemp -d); trap 'rm -rf "$overlay"' EXIT
mkdir "$overlay"/badger_window{,_shell,_pattern}
cp -r "$repo"/{BUILD.bazel,src,specs,proofs} "$overlay/badger_window" || exit 2
if [ -n "$all" ]; then
  cp -r "$repo"/shell/{BUILD.bazel,src} "$overlay/badger_window_shell" || exit 2
  cp -r "$repo"/pattern/{BUILD.bazel,src} "$overlay/badger_window_pattern" || exit 2
fi
options=(--package_path="%workspace%:$overlay" --symlink_prefix=/ --noshow_progress)
cd "$rattle" || exit 2
bazel build "${options[@]}" //badger_window:badger_window || exit 1
[ -n "$all" ] || exit 0
bazel test "${options[@]}" --test_output=errors //badger_window:badger_window_test || exit 1
bazel build "${options[@]}" //badger_window_shell //badger_window_pattern || exit 1
bin=$(bazel info "${options[@]:0:2}" bazel-bin 2>/dev/null) || exit 1
install -m 755 "$bin/badger_window_pattern/badger_window_pattern" "${PATTERN_OUT:-$HOME/badger_window_pattern}"
