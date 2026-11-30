#!/usr/bin/env bash
# Prints "code=true" if anything other than docs changed since the last commit whose hosted CI jobs passed, else
# "code=false" (ADR 0032). The last green commit is searched on the pushed branch, then on main (ADR 0137: CI runs on
# every branch), and must be an ancestor of HEAD. Docs are docs/, *.md and LICENSE. Any doubt (no green run, history
# not fetched, manual dispatch) means code=true.
#
#   tools/ci/code_changed.sh [<event>] [<pull request base sha>] [<branch>]   # needs gh (GH_TOKEN) and full history
set -euo pipefail

event="${1:-push}"
base="${2:-}"
branch="${3:-main}"

if [ "$event" = workflow_dispatch ]; then
    echo "code=true"
    exit 0
fi

if [ "$event" != pull_request ]; then
    branches="$branch"
    if [ "$branch" != main ]; then
        branches="$branch main"
    fi
    for b in $branches; do
        # A run counts by its jobs' results, not its own status: runs before ADR 0034 list a self-hosted GPU job
        # that never left the queue, so it is ignored.
        # Never the run asking (its lint may already be green while its builds are not even listed yet), and only
        # runs that list their Windows job (or, when it was skipped, the unexpanded matrix).
        for run in $(gh run list --workflow ci.yml --branch "$b" --event push --limit 30 \
            --json databaseId -q '.[].databaseId'); do
            if [ "$run" = "${GITHUB_RUN_ID:-}" ]; then
                continue
            fi
            green=$(gh run view "$run" --json jobs -q \
                '[.jobs[] | select(.name | test("GPU|Detect") | not)] as $jobs |
                 ($jobs | any(.name | test("Windows|matrix"))) and
                 ($jobs | all(.status == "completed" and (.conclusion == "success" or .conclusion == "skipped")))')
            if [ "$green" = true ]; then
                sha=$(gh run view "$run" --json headSha -q .headSha)
                if git merge-base --is-ancestor "$sha" HEAD 2>/dev/null; then
                    base="$sha"
                    break 2
                fi
            fi
        done
    done
fi

if [ -z "$base" ] || ! git cat-file -e "${base}^{commit}" 2>/dev/null; then
    echo "code=true"
    exit 0
fi

# Not `git diff | grep -q`: grep stops at the first match, git dies of SIGPIPE on a long list, and pipefail turned
# that into "docs only" (a branch run skipped every build).
changed=$(git diff --name-only "$base" HEAD)
if printf '%s\n' "$changed" | grep -vE '^docs/|\.md$|^LICENSE' >/dev/null; then
    echo "code=true"
else
    echo "code=false"
fi
echo "compared with ${base}" >&2
