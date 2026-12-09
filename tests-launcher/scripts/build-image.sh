#!/usr/bin/env bash
#
# Copyright 2026 Centreon
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# For more information : contact@centreon.com
#
# build-image.sh -- build the podman image used by launcher.py / run-robot.sh
# to play one robot file per container.
#
# The image holds the system packages of create-dev-container.sh, the centreon
# service users and an initialized (empty) MariaDB data directory. It holds NO
# centreon binary, NO centreon database and NO robot venv: run-robot.sh mounts
# the repository, loads the SQL dumps and runs `cmake --install build` in each
# container, so the image does not go stale when the code changes.
#
# Usage: build-image.sh [image-name]   (default: localhost/centreon-collect-tests:latest)
#
set -euo pipefail

IMAGE="${1:-localhost/centreon-collect-tests:latest}"
BASE="debian:trixie"
BUILDER="centreon-collect-tests-builder"

# `podman commit` assembles the layer in TMPDIR (/var/tmp by default), i.e. on
# the root filesystem, which may be small: use a directory next to the podman
# storage instead.
export TMPDIR="${TMPDIR_BUILD:-${XDG_DATA_HOME:-${HOME}/.local/share}/containers/tmp}"
mkdir -p "${TMPDIR}"

podman rm -f "${BUILDER}" >/dev/null 2>&1 || true
trap 'podman rm -f "${BUILDER}" >/dev/null 2>&1 || true' EXIT

echo ">>> (1/4) Starting the builder container (${BASE})"
podman run -d --name "${BUILDER}" --init --pull=newer "${BASE}" sleep infinity

run() { podman exec -i "${BUILDER}" bash -euo pipefail -c "$*"; }

echo ">>> (2/4) System packages (same list as create-dev-container.sh)"
run '
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get dist-upgrade -y
  apt-get install -y \
    curl wget git zip unzip zstd tar ca-certificates gnupg sudo locales \
    g++ gcc gdb lldb valgrind \
    cmake ninja-build mold sccache pkg-config \
    make autoconf automake libtool m4 \
    python3 python3-dev python3-pip python3-venv \
    perl perl-base libhttp-daemon-ssl-perl libjson-perl \
    liblua5.3 liblua5.3-dev liblua5.4-0 libmariadb3 libmariadb-dev libperl-dev \
    libcurl4-openssl-dev libgcrypt20-dev libgnutls28-dev libssh2-1-dev librrd-dev \
    rrdcached rrdtool \
    openssh-server dsniff psmisc strace tcpdump inotify-tools iptables \
    ripgrep htop tig nmon \
    heaptrack sqlite3 \
    mariadb-server mariadb-client
  apt-get clean
  rm -rf /var/lib/apt/lists/*
  localedef -i en_US -c -f UTF-8 -A /usr/share/locale/locale.alias en_US.UTF-8 || true
'

echo ">>> (3/4) Centreon service users and MariaDB data directory"
run '
  id centreon-engine >/dev/null 2>&1 || useradd -d /var/lib/centreon-engine -r centreon-engine
  id centreon-broker >/dev/null 2>&1 || useradd -d /var/lib/centreon-broker -r centreon-broker
  id centreon-monitoring-agent >/dev/null 2>&1 || useradd -d /var/lib/centreon-monitoring-agent -r centreon-monitoring-agent
  mkdir -p /run/mysqld && chown mysql:mysql /run/mysqld
  [ -d /var/lib/mysql/mysql ] || mariadb-install-db --user=mysql --datadir=/var/lib/mysql >/dev/null
'

echo ">>> (4/4) Committing ${IMAGE}"
podman stop -t 0 "${BUILDER}" >/dev/null
podman commit --change 'CMD ["sleep", "infinity"]' "${BUILDER}" "${IMAGE}"

echo ">>> Image ${IMAGE} ready."
