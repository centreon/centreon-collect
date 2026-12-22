#!/bin/bash
#
# Stages the deb payload of nfpm packages into <out>/rootfs, laid out as dpkg installs it,
# from the build tree of the package job. Owners go to <out>/manifest ("mode owner:group path"):
# the users do not exist here, the Docker image applies them. Needs yq.
#
# Usage: collect-docker-stage.sh <out> <nfpm yaml>...
set -euo pipefail
shopt -s extglob nullglob

out="${1:?usage: $0 <out> <nfpm yaml>...}"
shift
(($#)) || { echo "no nfpm yaml given" >&2; exit 1; }

umask 022
rootfs="$out/rootfs"
manifest="$out/manifest"
rm -rf "$out"
mkdir -p "$rootfs"
: > "$manifest"

# The image distribution is merged-/usr: /lib is a symlink there.
usr_merge() {
  case "$1" in
    /lib/*|/bin/*|/sbin/*) echo "/usr$1" ;;
    *) echo "$1" ;;
  esac
}

for yaml in "$@"; do
  case "$yaml" in
    *-debuginfo.yaml) continue ;;
  esac
  base_dir="$(dirname "$yaml")"
  # "-" for empty fields: read merges consecutive tabs.
  while IFS=$'\t' read -r type src dst mode owner group; do
    [[ "$src" == - ]] && src=""
    [[ "$mode" == - ]] && mode=""
    [[ "$owner" == - ]] && owner=root
    [[ "$group" == - ]] && group=root
    case "$type" in
      ghost) continue ;;
      dir|file|config|config\|noreplace) ;;
      *) echo "$yaml: unsupported content type '$type' for $dst" >&2; exit 1 ;;
    esac
    # systemd is not run in the image
    [[ "$dst" == */systemd/system/* ]] && continue

    if [[ "$type" == dir ]]; then
      path="$(usr_merge "${dst%/}")"
      mode="$(printf '%04o' "$((8#${mode:-755}))")"
      mkdir -p "$rootfs$path"
      chmod "$mode" "$rootfs$path"
      echo "$mode $owner:$group $path" >> "$manifest"
      continue
    fi

    # nfpm brace globs, {a,b} as @(a|b)
    pattern="$base_dir/$src"
    pattern="${pattern//\{/@(}"
    pattern="${pattern//,/|}"
    pattern="${pattern//\}/)}"
    # shellcheck disable=SC2206
    matches=($pattern)
    if ((${#matches[@]} == 0)); then
      echo "$yaml: no file matches $src" >&2
      exit 1
    fi
    if [[ "$dst" != */ ]] && ((${#matches[@]} > 1)); then
      echo "$yaml: $src matches several files for $dst" >&2
      exit 1
    fi
    for file in "${matches[@]}"; do
      if [[ "$dst" == */ ]]; then
        path="$(usr_merge "$dst$(basename "$file")")"
      else
        path="$(usr_merge "$dst")"
      fi
      if [[ -n "$mode" ]]; then
        file_mode="$(printf '%04o' "$((8#$mode))")"
      else
        # nfpm applies its default umask (0002) to a mode read from the file
        file_mode="$(printf '%04o' "$((8#$(stat -c '%a' "$file") & ~8#002))")"
      fi
      mkdir -p "$(dirname "$rootfs$path")"
      cp "$file" "$rootfs$path"
      chmod "$file_mode" "$rootfs$path"
      echo "$file_mode $owner:$group $path" >> "$manifest"
    done
  done < <(yq -o=tsv '.contents[] | select((.packager // "deb") == "deb")
    | [.type // "file", .src // "-", .dst, .file_info.mode // "-", .file_info.owner // "-", .file_info.group // "-"]' "$yaml")
done

# Directories inherit setgid from a setgid parent, and a numeric chmod keeps it.
find "$rootfs" -type d -exec chmod u-s,g-s {} +

sort -k3 -o "$manifest" "$manifest"
dups="$(awk '{print $3}' "$manifest" | uniq -d)"
if [[ -n "$dups" ]]; then
  echo "paths staged twice: $dups" >&2
  exit 1
fi
echo "staged $(wc -l < "$manifest") entries in $out"
