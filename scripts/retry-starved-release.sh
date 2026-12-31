#!/usr/bin/env bash
# Re-runs the failed jobs of a release run, but only when GitHub never found a runner for them.
#
#   GH_REPO=owner/repo RUN_ID=<id> ATTEMPT=<n> [MAX_ATTEMPTS=10] [DRY_RUN=1] scripts/retry-starved-release.sh
#
# GitHub gives up on a hosted runner after about 15 minutes in the queue. `timeout-minutes` cannot extend that:
# it counts from the moment a runner takes the job. Any other failure (a build error, a red gate) is left alone.
# DRY_RUN=1 prints the decision and re-runs nothing.
set -euo pipefail

: "${GH_REPO:?}" "${RUN_ID:?}" "${ATTEMPT:?}"
max="${MAX_ATTEMPTS:-10}"
starved='not acquired by Runner'

if [ "$ATTEMPT" -ge "$max" ]; then
  echo "::error::attempt $ATTEMPT of $max: no attempts left"
  exit 1
fi

# The release run dispatches this from its own last job, so it can still be finishing. GitHub refuses to re-run
# a run that is not completed.
if [ -z "${DRY_RUN:-}" ]; then
  for _ in $(seq 60); do
    state="$(gh api "repos/$GH_REPO/actions/runs/$RUN_ID" --jq '"\(.run_attempt) \(.status)"')"
    [ "${state%% *}" = "$ATTEMPT" ] || { echo "attempt $ATTEMPT is no longer the latest: nothing to do"; exit 0; }
    [ "${state#* }" != completed ] || break
    sleep 5
  done
  [ "${state#* }" = completed ] || { echo "::error::run $RUN_ID did not complete in time"; exit 1; }
fi

failed="$(gh api --paginate "repos/$GH_REPO/actions/runs/$RUN_ID/attempts/$ATTEMPT/jobs?per_page=100" \
            --jq '.jobs[] | select(.conclusion != "success" and .conclusion != "skipped") | "\(.id) \(.name)"')"
[ -n "$failed" ] || { echo "no failed jobs: nothing to do"; exit 0; }

while read -r id name; do
  messages="$(gh api "repos/$GH_REPO/check-runs/$id/annotations" --jq '.[].message')"
  if [[ "$messages" != *"$starved"* ]]; then
    echo "::error::'$name' failed for another reason than a missing runner: not retrying"
    exit 1
  fi
  echo "'$name' never got a runner"
done <<< "$failed"

echo "re-running the failed jobs as attempt $((ATTEMPT + 1)) of $max"
[ -n "${DRY_RUN:-}" ] || gh run rerun "$RUN_ID" --failed
