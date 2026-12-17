#!/usr/bin/env bash
# Writes the linker dynamic list of an executable hosting modules.
# Usage: gen-dynamic-list.sh <output> <shared library>...
#
# Listed symbols: those the libraries leave undefined (the executable provides them)
# and those they define themselves (the executable copy must keep taking precedence,
# e.g. protobuf descriptors registered once per process).
set -euo pipefail

output="$1"
shift

{
  echo "{"
  for lib in "$@"; do
    nm -D "${lib}" | awk '$1 == "U" { print $2 } NF == 3 { print $3 }'
  done | sed 's/@.*//' | sort -u | sed 's/.*/  "&";/'
  echo "};"
} > "${output}.tmp"
mv "${output}.tmp" "${output}"
