#!/bin/sh
# Stop hook: the agent may finish only when host tests (and ufbt, where bootstrapped or installed) pass.
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
CACHE="$ROOT/.cache"
GREEN_FILE="$CACHE/last-green"
FAILS_FILE="$CACHE/stop-failures"
MAX_ATTEMPTS=3
TAIL_LINES=120

input="$(cat)"
mkdir -p "$CACHE"
cd "$ROOT" || exit 0
. "$ROOT/scripts/hooks/ufbt-gate.sh"

tree_hash() {
    git ls-files -co --exclude-standard -z -- src tests scripts application.fam assets \
        | sort -z | xargs -0 shasum -a 256 2>&1 | shasum -a 256 | cut -d' ' -f1
}

before="$(tree_hash)"
[ "$before" = "$(cat "$GREEN_FILE" 2>/dev/null)" ] && exit 0

log="$(mktemp)"
status=0
make -C tests check >"$log" 2>&1 || status=$?
if [ "$status" -eq 0 ]; then
    ufbt_gate >>"$log" 2>&1 || status=$?
fi

if [ "$status" -eq 0 ]; then
    printf '%s\n' "$before" >"$GREEN_FILE"
    echo 0 >"$FAILS_FILE"
    rm -f "$log"
    exit 0
fi

fails=$(( $(cat "$FAILS_FILE" 2>/dev/null || echo 0) + 1 ))
echo "$fails" >"$FAILS_FILE"

if printf '%s' "$input" | grep -Eq '"stop_hook_active"[[:space:]]*:[[:space:]]*true' && [ "$fails" -ge "$MAX_ATTEMPTS" ]; then
    echo 0 >"$FAILS_FILE"
    rm -f "$log"
    printf '{"systemMessage":"Quality gate (make -C tests check / ufbt) is still failing after %s attempts. The agent was allowed to stop; review the failure before continuing."}\n' "$fails"
    exit 0
fi

{
    echo "Quality gate failed: make -C tests check / ufbt exited with $status (attempt $fails/$MAX_ATTEMPTS)."
    echo "Fix the cause, do not weaken tests (.claude/rules/tests.md)."
    echo "If it cannot be fixed, explain the failure to the user. Last $TAIL_LINES lines:"
    echo
    tail -n "$TAIL_LINES" "$log"
} >&2
rm -f "$log"
exit 2
