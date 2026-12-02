#!/usr/bin/env bash
# Adds the moving tag branch-<branch> to a ghcr.io test image, on the same
# version (same digest), so clean-ghcr-test-images.yml keeps the images still
# used by long-lived branches (MON-217865). Only runs of the branch itself
# (push, schedule, workflow_dispatch) move the tag: a pull request may change
# the image before its base branch uses it.
#
# Expected env vars:
#   GHCR_REF    image already on ghcr.io, with its tag (ghcr.io/centreon/<image>:<version>)
#   EVENT_NAME  github.event_name
#   REF_NAME    github.ref_name
set -euo pipefail

if [[ "$EVENT_NAME" == pull_request* ]]; then
  echo "Pull request run, no branch tag"
  exit 0
fi
BRANCH="$REF_NAME"

if [[ ! "$BRANCH" =~ ^(develop|master|dev-[0-9]{2}\.[0-9]{2}\.x|[0-9]{2}\.[0-9]{2}\.x|(release|hotfix)-[0-9]{2}\.[0-9]{2}-next)$ ]]; then
  echo "$BRANCH is not a long-lived branch, no branch tag"
  exit 0
fi

get_digest() {
  docker buildx imagetools inspect "$1" | awk '/^Digest:/ { print $2; exit }'
}

IMAGE="${GHCR_REF%:*}"
BRANCH_REF="$IMAGE:branch-$BRANCH"
DIGEST=$(get_digest "$GHCR_REF")
[[ -n "$DIGEST" ]] || { echo "::warning::No digest for $GHCR_REF"; exit 1; }

if [[ "$(get_digest "$BRANCH_REF" 2> /dev/null || true)" == "$DIGEST" ]]; then
  echo "$BRANCH_REF already points to $DIGEST"
  exit 0
fi

# --prefer-index=false copies the single manifest as is: same digest, no new ghcr version
docker buildx imagetools create --prefer-index=false --tag "$BRANCH_REF" "$IMAGE@$DIGEST"

NEW_DIGEST=$(get_digest "$BRANCH_REF")
if [[ "$NEW_DIGEST" != "$DIGEST" ]]; then
  echo "::warning::$BRANCH_REF points to $NEW_DIGEST instead of $DIGEST"
  exit 1
fi
echo "$BRANCH_REF -> $DIGEST"
