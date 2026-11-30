#!/bin/sh
# The way to push (AGENTS.md, ADR 0137): the local gate first, then `git push`, so no connection to GitHub sits idle
# while the gate runs. The gate checks the commits as committed, so the working tree must be clean. CI runs the CPU
# tests on every branch; the gate runs the GPU ones, and only when the pushed commits touch what they see.
#
#   tools/push.sh [git push args]    by what changed: hygiene and formatting, plus the build, plus the GPU tests
#                                    (the full set, Bistro included, when the renderer changed)
#   tools/push.sh --gpu ...          the fast GPU set whatever changed
#   tools/push.sh --full ...         the full GPU set (Bistro and other heavy GPU tests)
#   tools/push.sh --all ...          every test locally, CPU ones included (CI down, or a milestone summary)
#
# Any other arguments go to git push, e.g. tools/push.sh origin HEAD:my-branch.
set -eu
cd "$(git rev-parse --show-toplevel)"
if ! git diff --quiet || ! git diff --cached --quiet; then
    echo "push: commit or stash your changes first: the gate checks what is pushed" >&2
    exit 1
fi
tests=auto
case "${1:-}" in
    --gpu) tests=gpu; shift ;;
    --full) tests=full; shift ;;
    --all) tests=all; shift ;;
esac
VEACH_TESTS=$tests sh tools/scripts/pre-push.sh
VEACH_GATE_PASSED=$(git rev-parse HEAD) git push "$@"
