#!/bin/sh
# Runs the quality gate for git hooks. Agents get a one-line summary plus the tail on failure.
# Usage: run-check.sh tests | full   (full = tests + ufbt where bootstrapped or installed)
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/scripts/hooks/ufbt-gate.sh"
gate() {
    make -C tests check || return $?
    if [ "$1" = "full" ]; then
        ufbt_gate || return $?
    fi
}

if [ "${CLAUDECODE:-}" != "1" ]; then
    gate "$1"
    exit $?
fi
log="$(mktemp)"
gate "$1" >"$log" 2>&1
status=$?
if [ "$status" -eq 0 ]; then
    echo "quality gate ($1): passed"
    rm -f "$log"
    exit 0
fi
echo "quality gate ($1): failed ($status). Last 40 lines, full log: $log"
tail -n 40 "$log"
exit "$status"
