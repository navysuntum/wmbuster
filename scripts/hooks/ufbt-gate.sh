# Sourced by the hooks. ufbt_gate builds the .fap with the project-local ufbt
# once it is bootstrapped (scripts/ufbt), else with a global ufbt, else skips.
# It never bootstraps: the first run downloads ~1 GB and would outlast a hook.
ufbt_gate() {
    if [ -x "$ROOT/.ufbt/venv/bin/ufbt" ] && [ -f "$ROOT/.ufbt/.sdk-installed" ]; then
        "$ROOT/scripts/ufbt"
    elif command -v ufbt >/dev/null 2>&1; then
        ufbt
    fi
}
