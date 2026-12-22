#!/bin/bash
#
# Every staged path has the mode and owner of the .deb and is not world-writable, and every staged
# ELF resolves all its shared libraries: a missing apt dependency fails the build.
#
# Usage: stage-check.sh <manifest>
set -euo pipefail

manifest="${1:?usage: $0 <manifest>}"
rc=0
elf=0
while read -r mode owner path; do
  actual="$(stat -c '%04a %U:%G' "$path")"
  if [[ "$actual" != "$mode $owner" ]]; then
    echo "$path: $actual, expected $mode $owner" >&2
    rc=1
  fi
  if (( 8#${actual%% *} & 8#002 )); then
    echo "$path: world-writable (${actual%% *})" >&2
    rc=1
  fi
  if [[ ! -f "$path" ]] || ! cmp -s -n 4 "$path" <(printf '\177ELF'); then
    continue
  fi
  elf=$((elf + 1))
  if missing="$(ldd "$path" | grep 'not found')"; then
    echo "$path: $missing" >&2
    rc=1
  fi
done < "$manifest"

if ((elf == 0)); then
  echo "no ELF file in $manifest" >&2
  exit 1
fi
echo "$elf ELF files checked"
exit "$rc"
