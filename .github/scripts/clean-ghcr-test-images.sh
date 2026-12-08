#!/usr/bin/env bash
# Deletes the old versions of a ghcr.io test image package (MON-217865).
# Kept: versions tagged branch-*, the KEEP most recent tagged versions, versions
# younger than MIN_AGE_DAYS, and every manifest referenced by a kept index: the
# untagged per-platform children of a multi-arch image (MON-217942). All the
# kept versions are resolved before any deletion: any error deletes nothing.
#
# Expected env vars:
#   PACKAGE       ghcr.io package name (centreon-collect-<db>-<distrib>[-arm64]-test)
#   GH_TOKEN      token with read (and delete, for a real run) access to the package
#   DRY_RUN       only "false" deletes, anything else just lists
#   KEEP          number of most recent tagged versions always kept
#   MIN_AGE_DAYS  versions younger than this are always kept
set -euo pipefail
: "${PACKAGE:?}" "${GH_TOKEN:?}" "${DRY_RUN:?}" "${KEEP:?}" "${MIN_AGE_DAYS:?}"

API="orgs/centreon/packages/container/$PACKAGE/versions"
# only a missing package is skipped, any other API error fails the job
if ! out=$(gh api "orgs/centreon/packages/container/$PACKAGE" --jq .id 2>&1); then
  if [[ "$out" == *"HTTP 404"* ]]; then
    echo "Package $PACKAGE not found, skipping"
    exit 0
  fi
  echo "$out" >&2
  exit 1
fi

# newest first: created, version id, digest, tags
versions=$(gh api --paginate "$API?per_page=100" --jq '.[] | [.created_at, .id, .name, (.metadata.container.tags | join(","))] | @tsv' | sort -r)
cutoff=$(date -u -d "-$MIN_AGE_DAYS days" +%Y-%m-%dT%H:%M:%SZ)

declare -A keep=()
tagged=0
while IFS=$'\t' read -r created id digest tags; do
  [[ -n "$id" ]] || continue
  [[ -z "$tags" ]] || tagged=$((tagged + 1))
  if [[ ",$tags," == *",branch-"* ]]; then
    keep[$digest]="used by a long-lived branch"
  elif [[ -n "$tags" && $tagged -le $KEEP ]]; then
    keep[$digest]="one of the $KEEP most recent tagged versions"
  elif [[ "$created" > "$cutoff" ]]; then
    keep[$digest]="younger than $MIN_AGE_DAYS days"
  fi
done <<< "$versions"

# children of the kept indexes (a single manifest has none)
TOKEN=$(curl -fsS -u "token:$GH_TOKEN" "https://ghcr.io/token?scope=repository:centreon/$PACKAGE:pull" | jq -r .token)
ACCEPT="application/vnd.oci.image.index.v1+json,application/vnd.docker.distribution.manifest.list.v2+json,application/vnd.oci.image.manifest.v1+json,application/vnd.docker.distribution.manifest.v2+json"
declare -A children=()
for digest in "${!keep[@]}"; do
  manifest=$(curl -fsS --retry 3 -H "Authorization: Bearer $TOKEN" -H "Accept: $ACCEPT" "https://ghcr.io/v2/centreon/$PACKAGE/manifests/$digest")
  while read -r child; do
    # a malformed digest would never match a version: stop before deleting anything
    [[ "$child" =~ ^sha256:[0-9a-f]{64}$ ]] || { echo "::error::Unexpected child digest '$child' in $PACKAGE@$digest"; exit 1; }
    children[$child]="$digest"
  done < <(jq -r '.manifests[]?.digest' <<< "$manifest")
done

while IFS=$'\t' read -r created id digest tags; do
  [[ -n "$id" ]] || continue
  if [[ -n "${keep[$digest]:-}" ]]; then
    echo "Keeping $PACKAGE version $id ($created, $tags): ${keep[$digest]}"
  elif [[ -n "${children[$digest]:-}" ]]; then
    echo "Keeping $PACKAGE version $id ($created, $digest): platform of the kept index ${children[$digest]}"
  elif [[ "$DRY_RUN" == "false" ]]; then
    echo "Deleting $PACKAGE version $id ($created, $digest, $tags)"
    gh api -X DELETE "$API/$id"
  else
    echo "Would delete $PACKAGE version $id ($created, $digest, $tags)"
  fi
done <<< "$versions"
