#!/bin/sh
# Keeps agents (CLAUDECODE=1) from committing or pushing to main.
# Usage: git-guard.sh pre-commit|pre-merge-commit   or   git-guard.sh pre-push < pre-push stdin
PROTECTED=main
[ "${CLAUDECODE:-}" = "1" ] || exit 0

refuse() {
    echo "Agents may not commit or push to $PROTECTED. Work on a branch (see the git-workflow skill) and hand it to the owner, who merges it." >&2
    exit 1
}

case "$1" in
    pre-commit|pre-merge-commit)
        [ "$(git symbolic-ref --short -q HEAD)" = "$PROTECTED" ] && refuse
        ;;
    pre-push)
        while read -r _local_ref _local_sha remote_ref _remote_sha; do
            [ "$remote_ref" = "refs/heads/$PROTECTED" ] && refuse
        done
        ;;
esac
exit 0
