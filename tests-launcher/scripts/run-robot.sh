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
# run-robot.sh -- play ONE robot file in a throwaway podman container.
#
# Usage: run-robot.sh <mariadb|mysql> <robot-file> <output-dir> <container-name> [<test>...]
#
#   robot-file      path relative to <worktree>/tests (e.g. broker/sql.robot)
#   output-dir      host directory inside the worktree, receives output.xml,
#                   log.html and report.html
#   container-name  name of the container (and of the pod with mysql)
#   test            name of a test to play (robot -t); all the tests of the
#                   file when none is given
#
# The worktree is the one containing this script. The main git repository is
# mounted on /work and, as in create-dev-container.sh, its host path is
# symlinked to /work inside the container: host paths then resolve unchanged
# (build/cmake_install.cmake, output directory...).
#
# mariadb: MariaDB runs inside the test container (image from build-image.sh).
# mysql:   a pod holds the test container and a mysql:8.4 container. They share
#          the network (port 3306 on localhost) and the socket directory
#          (/run/mysqld/mysqld.sock, the default path of libmariadb).
#
# Exit code: the robot one (number of failed tests, 0 = all passed), or >= 250
# when the environment could not be set up.
#
set -euo pipefail

if [ "$#" -lt 4 ]; then
  # The usage is the comment that follows the license header.
  sed -n '/^# run-robot.sh --/,/^#   test/p' "$0" >&2
  exit 252
fi

DB="$1"
ROBOT_FILE="$2"
OUT_DIR="$3"
NAME="$4"
shift 4
# robot -t for each test name, quoted for the bash -c of the container.
TEST_ARGS=""
for t in "$@"; do
  TEST_ARGS+=" -t $(printf '%q' "$t")"
done

IMAGE="${IMAGE:-localhost/centreon-collect-tests:latest}"
MYSQL_IMAGE="${MYSQL_IMAGE:-docker.io/library/mysql:8.4}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(git -C "${SCRIPT_DIR}" rev-parse --show-toplevel)"
SRC="$(git -C "${TOP}" rev-parse --path-format=absolute --git-common-dir)"
SRC="${SRC%/}"; SRC="${SRC%/.git}"

POD="${NAME}-pod"
DB_CONTAINER="${NAME}-mysql"
SOCK_DIR=""

# Keeps the exit code of the script: without the final `exit`, the status of
# the last command of the trap would replace it.
cleanup() {
  local rc=$?
  podman rm -f -t 0 "${NAME}" >/dev/null 2>&1 || true
  if [ "${DB}" = "mysql" ]; then
    podman rm -f -t 0 "${DB_CONTAINER}" >/dev/null 2>&1 || true
    podman pod rm -f "${POD}" >/dev/null 2>&1 || true
  fi
  if [ -n "${SOCK_DIR}" ]; then
    rm -rf "${SOCK_DIR}"
  fi
  exit "${rc}"
}
trap cleanup EXIT
trap 'exit 143' TERM INT

fail() { echo "ERROR: $*" >&2; exit 251; }

# The robot tests expect the binaries under /usr (/usr/sbin/cbd...): a build
# configured with another prefix would make every test fail.
CACHE="${TOP}/build/CMakeCache.txt"
[ -f "${CACHE}" ] || { echo "ERROR: ${CACHE} not found: configure and build first." >&2; exit 250; }
PREFIX="$(sed -n 's/^CMAKE_INSTALL_PREFIX:PATH=//p' "${CACHE}")"
if [ "${PREFIX}" != "/usr" ]; then
  echo "ERROR: ${TOP}/build has CMAKE_INSTALL_PREFIX='${PREFIX}', the tests need /usr." >&2
  echo "       cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib/x86_64-linux-gnu ." >&2
  exit 250
fi

mkdir -p "${OUT_DIR}"
echo ">>> ${ROBOT_FILE} (${DB}) in container ${NAME}"
echo ">>> worktree ${TOP}, repository ${SRC}"

COMMON_OPTS=(--privileged --init -v "${SRC}:/work")

if [ "${DB}" = "mysql" ]; then
  SOCK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/${NAME}-sock.XXXXXX")"
  chmod 777 "${SOCK_DIR}"
  podman pod rm -f "${POD}" >/dev/null 2>&1 || true
  podman pod create --name "${POD}" --hostname "${NAME:0:63}" >/dev/null
  echo ">>> starting ${MYSQL_IMAGE}"
  podman run -d --pod "${POD}" --name "${DB_CONTAINER}" \
    -e MYSQL_ROOT_PASSWORD=centreon \
    -v "${SOCK_DIR}:/var/run/mysqld" \
    "${MYSQL_IMAGE}" \
    --mysql-native-password=ON --skip-log-bin >/dev/null
  podman run -d --pod "${POD}" --name "${NAME}" "${COMMON_OPTS[@]}" \
    -v "${SOCK_DIR}:/run/mysqld" "${IMAGE}" sleep infinity >/dev/null
  # The entrypoint starts a temporary server (port: 0) to initialize the data
  # directory, then the real one: wait for the latter.
  for _ in $(seq 1 180); do
    podman logs "${DB_CONTAINER}" 2>&1 | grep -q "ready for connections.*port: 3306" && break
    sleep 1
  done
  podman logs "${DB_CONTAINER}" 2>&1 | grep -q "ready for connections.*port: 3306" \
    || fail "mysql did not start"
  sql() { podman exec -i "${DB_CONTAINER}" mysql -uroot -pcentreon "$@" 2>&1 | grep -v 'Using a password' || true; }
  AUTH="IDENTIFIED WITH mysql_native_password BY 'centreon'"
else
  podman run -d --name "${NAME}" --hostname "${NAME:0:63}" "${COMMON_OPTS[@]}" \
    "${IMAGE}" sleep infinity >/dev/null
  podman exec -d "${NAME}" bash -c \
    'mariadbd --socket=/run/mysqld/mysqld.sock --user=root >/tmp/mariadb.log 2>&1'
  for _ in $(seq 1 60); do
    podman exec "${NAME}" mysqladmin ping --silent >/dev/null 2>&1 && break
    sleep 1
  done
  podman exec "${NAME}" mysqladmin ping --silent >/dev/null 2>&1 || fail "mariadb did not start"
  sql() { podman exec -i "${NAME}" mysql "$@"; }
  AUTH="IDENTIFIED BY 'centreon'"
fi

echo ">>> creating the centreon databases"
sql <<EOF
CREATE USER IF NOT EXISTS 'centreon'@'localhost' ${AUTH};
CREATE USER IF NOT EXISTS 'centreon'@'%' ${AUTH};
CREATE USER IF NOT EXISTS 'root_centreon'@'localhost' ${AUTH};
CREATE USER IF NOT EXISTS 'root_centreon'@'%' ${AUTH};
GRANT ALL PRIVILEGES ON *.* TO 'centreon'@'localhost';
GRANT ALL PRIVILEGES ON *.* TO 'centreon'@'%';
GRANT ALL PRIVILEGES ON *.* TO 'root_centreon'@'localhost' WITH GRANT OPTION;
GRANT ALL PRIVILEGES ON *.* TO 'root_centreon'@'%' WITH GRANT OPTION;
FLUSH PRIVILEGES;
EOF
sql < "${TOP}/resources/centreon_storage.sql"
sed 's/DBNameConf/centreon/g' "${TOP}/resources/centreon.sql" | sql

echo ">>> installing centreon-collect (cmake --install ${TOP}/build)"
podman exec "${NAME}" bash -euo pipefail -c "
  mkdir -p \"\$(dirname '${SRC}')\"
  [ -e '${SRC}' ] || ln -sfn /work '${SRC}'
  cmake --install '${TOP}/build' >/tmp/install.log 2>&1 || { tail -20 /tmp/install.log; exit 1; }
" || fail "cmake --install failed"

echo ">>> robot -e unstable${TEST_ARGS} ${ROBOT_FILE}"
set +e
podman exec -w "${TOP}/tests" "${NAME}" bash -c "
  ulimit -c unlimited
  # A worktree without its own venv uses the one of the main repository.
  if [ -f robotframework/bin/activate ]; then
    . robotframework/bin/activate
  else
    . /work/tests/robotframework/bin/activate
  fi
  # The listener writes the current test to progress.json for launcher.py.
  robot -e unstable --runemptysuite${TEST_ARGS} -d '${OUT_DIR}' \
    --listener '${SCRIPT_DIR}/progress_listener.py:${OUT_DIR}/progress.json' \
    '${ROBOT_FILE}'
"
RC=$?
set -e
echo ">>> robot exit code: ${RC}"
exit "${RC}"
