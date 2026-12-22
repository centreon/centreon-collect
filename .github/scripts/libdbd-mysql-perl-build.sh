#!/usr/bin/env bash
#
# Rebuild the libdbd-mysql-perl source package of a Debian suite for Debian 13 (trixie), without change, with a
# Centreon version suffix.
#
# DBD::mysql 4.053 shipped by trixie cannot enforce TLS when built against MariaDB Connector/C (mysql_ssl=1:
# "Enforcing SSL encryption is not supported", Debian bug #1032074), fixed in 4.055. The source package is the one
# currently published in the Debian suite, checked by apt with debian-archive-keyring, so that Debian updates,
# security fixes included, are picked up by the next build.
#
# Used by the libdbd-mysql-perl GitHub workflow (--direct, in its Debian 13 container) and by hand.
#
# By hand, the build runs in a throwaway container (docker or podman): nothing is installed on this machine, the
# apt configuration is not touched, and the only file written outside the container is the package in the output
# directory. Running it again gives the same result: the package of the previous builds is replaced.

set -euo pipefail

readonly DEFAULT_SUITE="forky"
readonly DEFAULT_IMAGE="debian:13"

SCRIPT_PATH=$(realpath "${BASH_SOURCE[0]}")
SUITE="${DEFAULT_SUITE}"
RELEASE="1"
DISTRIB="trixie"
DISTRIB_SUFFIX="+deb13u1"
OUTPUT_DIR="${PWD}"
ARCH=""
IMAGE="${DEFAULT_IMAGE}"
DIRECT=0
WORK_DIR=""

usage() {
  cat <<EOF
Usage: ${0##*/} [options]

Rebuild the libdbd-mysql-perl package of a Debian suite for Debian 13 (trixie), without change, with a Centreon
version suffix: <debian version>+centreon<release><distrib suffix>.

By default the build runs in a throwaway container (docker or podman). The only file written outside of it is the
.deb in the output directory, which replaces the libdbd-mysql-perl package of the same architecture.

Options:
  --suite SUITE         Debian suite of the source package (default: ${DEFAULT_SUITE})
  --release N           Centreon release number of the package version (default: 1)
  --distrib NAME        distribution written in the changelog (default: trixie)
  --distrib-suffix S    distribution suffix of the package version (default: +deb13u1)
  --output-dir DIR      directory receiving the .deb (default: the current directory)
  --arch ARCH           amd64 or arm64, container build only (default: the architecture of this machine,
                        another one needs the emulation of the container engine)
  --image IMAGE         image of the container (default: ${DEFAULT_IMAGE})
  --direct              build in the current environment, without container. It installs the build dependencies
                        and changes the apt configuration: only accepted as root in a Debian 13 container
  -h, --help            show this help
EOF
}

log() {
  echo "==> $*"
}

die() {
  if [[ "${GITHUB_ACTIONS:-}" == "true" ]]; then
    echo "::error::$*" >&2
  else
    echo "error: $*" >&2
  fi
  exit 1
}

parse_args() {
  while (($# > 0)); do
    case $1 in
      --suite | --release | --distrib | --distrib-suffix | --output-dir | --arch | --image)
        (($# >= 2)) || die "option $1 needs a value"
        case $1 in
          --suite) SUITE=$2 ;;
          --release) RELEASE=$2 ;;
          --distrib) DISTRIB=$2 ;;
          --distrib-suffix) DISTRIB_SUFFIX=$2 ;;
          --output-dir) OUTPUT_DIR=$2 ;;
          --arch) ARCH=$2 ;;
          --image) IMAGE=$2 ;;
        esac
        shift 2
        ;;
      --direct)
        DIRECT=1
        shift
        ;;
      -h | --help)
        usage
        exit 0
        ;;
      *)
        die "unknown option: $1 (see --help)"
        ;;
    esac
  done
}

validate_options() {
  [[ "$SUITE" =~ ^[a-z][a-z0-9-]*$ ]] || die "invalid suite: ${SUITE}"
  [[ "$RELEASE" =~ ^[0-9]+$ ]] || die "invalid release: ${RELEASE}"
  [[ "$DISTRIB" =~ ^[a-z]+$ ]] || die "invalid distribution: ${DISTRIB}"
  [[ "$DISTRIB_SUFFIX" =~ ^[-+~.a-zA-Z0-9]*$ ]] || die "invalid distribution suffix: ${DISTRIB_SUFFIX}"
  [[ -z "$ARCH" || "$ARCH" == "amd64" || "$ARCH" == "arm64" ]] || die "invalid architecture: ${ARCH}"
  mkdir -p -- "$OUTPUT_DIR"
  OUTPUT_DIR=$(cd -- "$OUTPUT_DIR" && pwd)
}

build_in_container() {
  local engine=""
  local candidate
  for candidate in docker podman; do
    if command -v "$candidate" > /dev/null 2>&1; then
      engine=$candidate
      break
    fi
  done
  [[ -n "$engine" ]] || die "docker or podman is required to build in a container; otherwise run this script with --direct in a Debian 13 container"

  local -a run_args=(run --rm)
  if [[ -n "$ARCH" ]]; then
    run_args+=(--platform "linux/${ARCH}")
  fi
  if [[ "$engine" == "docker" ]]; then
    # the container runs as root: give the package back to the user (rootless podman already does)
    run_args+=(-e "HOST_OWNER=$(id -u):$(id -g)")
  fi

  log "Building in a ${IMAGE} container (${engine}), output: ${OUTPUT_DIR}"
  "$engine" "${run_args[@]}" \
    -v "${SCRIPT_PATH}:/build/libdbd-mysql-perl-build.sh:ro" \
    -v "${OUTPUT_DIR}:/output" \
    "$IMAGE" \
    bash /build/libdbd-mysql-perl-build.sh --direct \
    --suite "$SUITE" --release "$RELEASE" --distrib "$DISTRIB" --distrib-suffix "$DISTRIB_SUFFIX" \
    --output-dir /output
}

# --direct installs packages and writes in /etc/apt: refuse anything but a disposable Debian 13 environment
check_disposable_environment() {
  [[ -f /.dockerenv || -f /run/.containerenv ]] \
    || die "--direct only runs in a container: it installs build dependencies and changes the apt configuration. Run the script without --direct to build in a throwaway container"
  [[ "$(id -u)" -eq 0 ]] || die "--direct must run as root"
  local os_id os_version
  os_id=$(. /etc/os-release && echo "${ID:-}")
  os_version=$(. /etc/os-release && echo "${VERSION_ID:-}")
  [[ "$os_id" == "debian" && "$os_version" == "13" ]] || die "--direct needs Debian 13, found ${os_id} ${os_version}"
}

cleanup() {
  if [[ -n "$WORK_DIR" ]]; then
    rm -rf -- "$WORK_DIR"
  fi
}

# Run an apt command again, after refreshing the indexes, when it fails: a Debian mirror being updated serves files
# that do not match its indexes for a few minutes ("Hashes of expected file ... Hashes of received file ...").
apt_retry() {
  local attempts=3
  local attempt
  for ((attempt = 1; attempt <= attempts; attempt++)); do
    if "$@"; then
      return 0
    fi
    if ((attempt < attempts)); then
      log "Attempt ${attempt}/${attempts} failed: $*. Retrying in 20 seconds"
      sleep 20
      apt-get update || true
    fi
  done
  return 1
}

build_direct() {
  export DEBIAN_FRONTEND=noninteractive

  # apt checks the suite signature with debian-archive-keyring and the source files against the signed index
  cat > "/etc/apt/sources.list.d/debian-src-${SUITE}.sources" <<EOF
Types: deb-src
URIs: http://deb.debian.org/debian
Suites: ${SUITE}
Components: main
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg
EOF
  apt_retry apt-get update
  apt-get install -y --no-install-recommends ca-certificates debian-archive-keyring dpkg-dev

  WORK_DIR=$(mktemp -d)
  trap cleanup EXIT
  # readable by the _apt user of apt-get source
  chmod 755 "$WORK_DIR"
  cd "$WORK_DIR"

  apt_retry apt-get source --download-only "libdbd-mysql-perl/${SUITE}"
  local -a dsc_files=(libdbd-mysql-perl_*.dsc)
  [[ ${#dsc_files[@]} -eq 1 && -f "${dsc_files[0]}" ]] || die "expected one libdbd-mysql-perl source package in ${SUITE}, found: ${dsc_files[*]}"
  local debian_version
  debian_version=$(sed -n 's/^Version: //p' "${dsc_files[0]}")
  log "Debian ${SUITE} version: ${debian_version}"
  if [[ "$debian_version" != 4.* ]]; then
    die "libdbd-mysql-perl ${debian_version} in ${SUITE}: DBD::mysql 5.x is not built against MariaDB Connector/C, this script must be reviewed"
  fi

  dpkg-source -x "${dsc_files[0]}" src
  cd src
  apt_retry apt-get build-dep -y ./

  local version="${debian_version}+centreon${RELEASE}${DISTRIB_SUFFIX}"
  {
    printf 'libdbd-mysql-perl (%s) %s; urgency=medium\n\n' "$version" "$DISTRIB"
    printf '  * Rebuild of the Debian %s package %s for %s, without change.\n' "$SUITE" "$debian_version" "$DISTRIB"
    printf '    Fixes mysql_ssl=1 with MariaDB Connector/C (Debian bug #1032074).\n\n'
    printf ' -- Centreon <contact@centreon.com>  %s\n\n' "$(date -R)"
    cat debian/changelog
  } > debian/changelog.new
  mv debian/changelog.new debian/changelog

  DEB_BUILD_OPTIONS=nocheck dpkg-buildpackage -us -uc -b
  cd ..

  # the debug symbols package is named libdbd-mysql-perl-dbgsym_*, it does not match
  local -a debs=(libdbd-mysql-perl_*.deb)
  [[ ${#debs[@]} -eq 1 && -f "${debs[0]}" ]] || die "expected one libdbd-mysql-perl package, found: ${debs[*]}"
  local deb=${debs[0]}
  dpkg-deb -f "$deb" Version Architecture Depends
  local depends
  depends=$(dpkg-deb -f "$deb" Depends)
  [[ "$depends" == *libmariadb3* ]] || die "${deb} does not depend on libmariadb3: it is not built against MariaDB Connector/C"

  # replace the previous builds of the same architecture, the new package appears all at once
  local deb_arch
  deb_arch=$(dpkg-deb -f "$deb" Architecture)
  local previous
  for previous in "${OUTPUT_DIR}"/libdbd-mysql-perl_*_"${deb_arch}".deb; do
    rm -f -- "$previous"
  done
  install -m 0644 -- "$deb" "${OUTPUT_DIR}/.${deb}.tmp"
  mv -f -- "${OUTPUT_DIR}/.${deb}.tmp" "${OUTPUT_DIR}/${deb}"
  if [[ -n "${HOST_OWNER:-}" ]]; then
    chown "$HOST_OWNER" "${OUTPUT_DIR}/${deb}"
  fi
  log "Package: ${OUTPUT_DIR}/${deb}"
}

main() {
  parse_args "$@"
  if ((DIRECT)); then
    # before anything is written
    check_disposable_environment
  fi
  validate_options
  if ((DIRECT)); then
    build_direct
  else
    build_in_container
  fi
}

main "$@"
