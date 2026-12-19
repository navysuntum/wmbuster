#!/bin/sh
# SessionStart hook: make sure the repo's git hooks (.githooks/) are active in this clone.
cd "$(dirname "$0")/../.." || exit 0
if [ -z "$(git config --get core.hooksPath)" ]; then
    git config core.hooksPath .githooks
fi
exit 0
