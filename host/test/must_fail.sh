#!/bin/bash
# must_fail.sh NAME PATTERN COMMAND...   PASS only when the command fails and its output has PATTERN.
name=$1 pattern=$2
shift 2
out=$("$@" 2>&1)
code=$?
if [ $code != 0 ] && hit=$(grep -m1 -E "$pattern" <<< "$out"); then
  echo "PASS $name is caught: $hit"
else
  echo "FAIL $name was not caught (exit $code)"
  exit 1
fi
