#!/bin/bash
#
# Boot and wiring test for the centreon-broker Docker image, without a database.
# The fixture config (.github/docker/centreon-broker/fixtures/) has a BBDO input,
# an RRD output and a Lua output, so cbd really loads 50-tcp.so, 70-rrd.so and 70-lua.so.
# Checks cbd under api_control.py (default CMD), cbd under cbwd, and the entrypoint
# wiring: default config refused, APP_SECRET/SALT, BROKER_LOG_STDOUT, /reload, /restart.
set -e

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
# shellcheck source=lib/centreon-docker-test-common.sh
source "$REPO_ROOT/.github/scripts/lib/centreon-docker-test-common.sh"

IMAGE="${IMAGE:?ERROR: IMAGE env var must be set to the image reference to test}"
PLATFORM="${PLATFORM:-}"
CONTAINER_NAME="centreon-broker-boot-test-$$"
FIXTURE_DIR="$REPO_ROOT/.github/docker/centreon-broker/fixtures"
LOG_FILE=/var/log/centreon-broker/e2e-test-broker.log
READY_TIMEOUT="${READY_TIMEOUT:-60}"

platform_args=()
if [ -n "$PLATFORM" ]; then
  platform_args=(--platform "$PLATFORM")
fi

containers=("$CONTAINER_NAME" "${CONTAINER_NAME}-cbwd" "${CONTAINER_NAME}-default")

cleanup() {
  local rc=$?
  local c
  : > /tmp/centreon-broker-boot-test.log
  for c in "${containers[@]}"; do
    {
      echo "===== $c"
      docker logs "$c" 2>&1
    } >> /tmp/centreon-broker-boot-test.log 2>/dev/null || true
    docker rm -f "$c" > /dev/null 2>&1 || true
  done
  _summary_render "Boot test — centreon-broker${PLATFORM:+ ($PLATFORM)}" "$rc"
}
trap cleanup EXIT

# stderr: some callers capture stdout.
fail() {
  echo "::error::$1" >&2
  exit 1
}

# docker create, copy the fixtures in, docker start: the config must be there before the entrypoint.
start_with_fixtures() {
  local name="$1"
  shift
  docker create --name "$name" "${platform_args[@]}" "$@" > /dev/null
  docker cp "$FIXTURE_DIR/." "$name:/etc/centreon-broker"
  docker start "$name" > /dev/null
}

wait_ready() {
  local container="$1"
  for _ in $(seq 1 "$READY_TIMEOUT"); do
    if docker exec "$container" test -f /tmp/docker.ready 2>/dev/null; then
      return 0
    fi
    sleep 1
  done
  docker logs "$container" >&2 || true
  fail "$container did not report readiness (/tmp/docker.ready) within ${READY_TIMEOUT}s"
}

# GET /health of api_control.py, as "<cbd_running> <pid>".
health() {
  docker exec "$CONTAINER_NAME" python3 -c '
import json, urllib.request
h = json.load(urllib.request.urlopen("http://127.0.0.1:8080/health", timeout=5))
print(str(h["cbd_running"]).lower(), h["pid"])'
}

# /tmp/docker.ready is touched before cbd starts: wait for api_control.py to report cbd running.
wait_cbd_running() {
  local h
  for _ in $(seq 1 "$READY_TIMEOUT"); do
    if h=$(health 2>/dev/null) && [ "${h%% *}" = "true" ]; then
      echo "${h##* }"
      return 0
    fi
    sleep 1
  done
  docker logs "$CONTAINER_NAME" >&2 || true
  fail "api_control.py did not report cbd running within ${READY_TIMEOUT}s (last: ${h:-no answer})"
}

post() {
  docker exec "$CONTAINER_NAME" python3 -c '
import sys, urllib.request
print(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:8080" + sys.argv[1], method="POST"), timeout=15).read().decode())' "$1"
}

# PIDs of the processes named $2 in container $1, without procps in the image.
pids_of() {
  docker exec "$1" sh -c 'for p in /proc/[0-9]*; do [ "$(cat "$p/comm" 2>/dev/null)" = "'"$2"'" ] && echo "${p#/proc/}"; done; true'
}

summary_step_start "Container starts (api_control.py, fixture config)"
echo "=== [boot] Starting $IMAGE ${PLATFORM:+(platform: $PLATFORM)} ==="
start_with_fixtures "$CONTAINER_NAME" -e APP_SECRET=AAAAAAAAAAAAAAAA -e SALT=AAAAAAAA -e BROKER_LOG_STDOUT=true "$IMAGE"
summary_step_pass

summary_step_start "Reports readiness (/tmp/docker.ready)"
wait_ready "$CONTAINER_NAME"
summary_step_pass

summary_step_start "cbd runs under api_control.py (GET /health)"
cbd_pid=$(wait_cbd_running)
echo "cbd PID $cbd_pid"
sleep 5
h=$(health)
[ "$h" = "true $cbd_pid" ] || fail "cbd did not stay up: /health gives '$h' 5s later, expected 'true $cbd_pid'"
[ "$(docker inspect -f '{{.State.Running}}' "$CONTAINER_NAME")" = "true" ] || fail "container is not running"
summary_step_pass

summary_step_start "Runs as non-root uid 902 (centreon-broker)"
uid=$(docker exec "$CONTAINER_NAME" sh -c "awk '/^Uid:/ {print \$2}' /proc/$cbd_pid/status")
[ "$uid" = "902" ] || fail "cbd runs as uid $uid, expected 902 (centreon-broker)"
summary_step_pass

summary_step_start "cbd loads its modules (tcp, rrd, lua)"
maps=$(docker exec "$CONTAINER_NAME" cat "/proc/$cbd_pid/maps")
for module in 50-tcp.so 70-rrd.so 70-lua.so; do
  grep -q "/usr/share/centreon/lib/centreon-broker/$module" <<< "$maps" || fail "$module is not loaded in cbd"
done
for _ in $(seq 1 10); do
  docker exec "$CONTAINER_NAME" test -f /var/lib/centreon-broker/e2e-test-lua.ok && break
  sleep 1
done
docker exec "$CONTAINER_NAME" test -f /var/lib/centreon-broker/e2e-test-lua.ok || fail "the Lua output did not run init()"
summary_step_pass

summary_step_start "Listens on BBDO 5669 and gRPC 51001"
listening=$(docker exec "$CONTAINER_NAME" sh -c "awk '\$4 == \"0A\" {print \$2}' /proc/net/tcp /proc/net/tcp6")
for port in 5669 51001; do
  hex=$(printf ':%04X' "$port")
  grep -q "$hex\$" <<< "$listening" || fail "nothing listens on port $port"
done
summary_step_pass

summary_step_start "Engine secrets written (APP_SECRET/SALT)"
context=/etc/centreon-engine/engine-context.json
mode=$(docker exec "$CONTAINER_NAME" stat -c '%a %U' "$context") || fail "$context was not written"
[ "$mode" = "640 centreon-broker" ] || fail "$context is '$mode', expected '640 centreon-broker'"
docker exec "$CONTAINER_NAME" python3 -c '
import json, sys
c = json.load(open(sys.argv[1]))
sys.exit(0 if c == {"app_secret": "AAAAAAAAAAAAAAAA", "salt": "AAAAAAAA"} else 1)' "$context" \
  || fail "$context does not hold APP_SECRET and SALT"
summary_step_pass

summary_step_start "Broker log goes to stdout (BROKER_LOG_STDOUT)"
target=$(docker exec "$CONTAINER_NAME" readlink "$LOG_FILE") || fail "$LOG_FILE is not a link"
[ "$target" = "/dev/stdout" ] || fail "$LOG_FILE links to '$target', expected /dev/stdout"
docker logs "$CONTAINER_NAME" 2>&1 | grep -q "70-lua.so" || fail "cbd log lines are not in the container output"
summary_step_pass

summary_step_start "No module or crash error in logs"
if docker logs "$CONTAINER_NAME" 2>&1 \
    | grep -Ei "could not load module|impossible to load|Segmentation fault|core dumped|Aborted|Traceback \(most recent call last\)"; then
  fail "centreon-broker logs contain a load error or a crash signature, see above"
fi
summary_step_pass

summary_step_start "POST /reload keeps cbd running"
post /reload
sleep 3
h=$(health)
[ "$h" = "true $cbd_pid" ] || fail "after /reload, /health gives '$h', expected 'true $cbd_pid'"
summary_step_pass

summary_step_start "POST /restart stops the container (restart policy)"
# The wrapper may exit as soon as cbd does, before it answers: only the exit is checked.
post /restart || true
for _ in $(seq 1 30); do
  [ "$(docker inspect -f '{{.State.Running}}' "$CONTAINER_NAME")" = "false" ] && break
  sleep 1
done
state=$(docker inspect -f '{{.State.Running}} {{.State.ExitCode}}' "$CONTAINER_NAME")
[ "$state" = "false 0" ] || fail "after /restart the container is '$state' (running, exit code), expected 'false 0'"
summary_step_pass

summary_step_start "cbwd starts and keeps cbd running"
echo "=== [boot] Starting cbwd ==="
start_with_fixtures "${CONTAINER_NAME}-cbwd" "$IMAGE" /usr/sbin/cbwd /etc/centreon-broker/watchdog.json
wait_ready "${CONTAINER_NAME}-cbwd"
cbd_pid=""
for _ in $(seq 1 "$READY_TIMEOUT"); do
  cbd_pid=$(pids_of "${CONTAINER_NAME}-cbwd" cbd)
  [ -n "$cbd_pid" ] && break
  sleep 1
done
[ -n "$cbd_pid" ] || fail "cbwd did not start cbd"
pid1=$(docker exec "${CONTAINER_NAME}-cbwd" cat /proc/1/comm)
[ "$pid1" = "cbwd" ] || fail "PID 1 is '$pid1', expected cbwd"
sleep 5
[ "$(pids_of "${CONTAINER_NAME}-cbwd" cbd)" = "$cbd_pid" ] || fail "cbd under cbwd did not stay up (PID $cbd_pid)"
summary_step_pass

summary_step_start "Stops cleanly"
docker stop "${CONTAINER_NAME}-cbwd" > /dev/null || fail "the cbwd container did not stop"
code=$(docker inspect -f '{{.State.ExitCode}}' "${CONTAINER_NAME}-cbwd")
[ "$code" != "137" ] || fail "cbwd did not stop on SIGTERM and was killed (exit code 137)"
summary_step_pass

summary_step_start "Refuses the package-default config"
echo "=== [boot] Starting without a config ==="
docker create --name "${CONTAINER_NAME}-default" "${platform_args[@]}" "$IMAGE" > /dev/null
docker start "${CONTAINER_NAME}-default" > /dev/null
code=$(timeout 60 docker wait "${CONTAINER_NAME}-default") || fail "the container did not exit within 60s on the default config"
[ "$code" = "1" ] || fail "the container exited with $code on the default config, expected 1"
docker logs "${CONTAINER_NAME}-default" 2>&1 | grep -q "still the package-default config" \
  || fail "no 'package-default config' error in the logs"
summary_step_pass

echo "=== [boot] PASSED for $IMAGE ${PLATFORM:+(platform: $PLATFORM)} ==="
