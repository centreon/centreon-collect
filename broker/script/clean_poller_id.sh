#!/usr/bin/env bash
#
# clean_poller_id.sh - Migrate Centreon BAM/monitoring from poller_id to uid.
#
# Usage: ./clean_poller_id.sh <db_host> <db_password> [db_user] [db_port]
#
# Run it on the central server.
#
# Steps:
#   1. Read centreon.nagios_server (id, name, engine_name, localhost,
#      poller_type, uid). Abort if the query fails, if any uid is NULL or if
#      there is not exactly one central poller (localhost = '1').
#   2. Stop cbd and centengine.
#   3. Set the "uid" field in /etc/centreon-broker/*.json when missing.
#   4. Replace _Module_BAM_1 with _Module_BAM_<central uid> in
#      /etc/centreon-engine/*host*.cfg.
#   5. Replace host_name=_Module_BAM_<central id> with
#      host_name=_Module_BAM_<central uid> in
#      /var/log/centreon-engine/retention.dat.
#   6. Rename _Module_BAM_1 to _Module_BAM_<central uid> in centreon_storage
#      (hosts.name, resources.name, resources.parent_name).
#   7. Run the legacy poller_id cleanup queries on centreon_storage.
#
# Services are NOT restarted by this script.

set -euo pipefail

USAGE="Usage: $0 <db_host> <db_password> [db_user default:centreon] [db_password default:3306]"
DB_HOST="${1:?${USAGE}}"
DB_PASS="${2:?${USAGE}}"
DB_USER="${3:-centreon}"
DB_PORT="${4:-3306}"

BROKER_DIR="/etc/centreon-broker"
ENGINE_DIR="/etc/centreon-engine"
RETENTION_FILE="/var/log/centreon-engine/retention.dat"
# Field separator of QUERY_RESULT. Not a whitespace character, so that
# `read` keeps empty fields instead of merging consecutive separators.
FS=$'\x1f'

export MYSQL_PWD="${DB_PASS}"

log() {
  echo "[$(date '+%Y-%m-%d %H:%M:%S')] $*"
}

die() {
  log "ERROR: $*" >&2
  exit 1
}

run_sql() {
  mysql -h "${DB_HOST}" -P "${DB_PORT}" -u "${DB_USER}" "$@"
}

command -v jq > /dev/null 2>&1 || die "jq is required to update broker JSON files"
command -v mysql > /dev/null 2>&1 || die "mysql client is required"

# ---------------------------------------------------------------------------
# 1. Read nagios_server and validate uid
# ---------------------------------------------------------------------------
log "Reading centreon.nagios_server on ${DB_HOST}:${DB_PORT}..."

if ! raw_result="$(run_sql -N -B -e \
  "SELECT id, name, engine_name, localhost, poller_type, uid
     FROM centreon.nagios_server;")"; then
  die "Failed to query centreon.nagios_server"
fi
QUERY_RESULT="${raw_result//$'\t'/${FS}}"

[[ -n "${QUERY_RESULT}" ]] || die "centreon.nagios_server is empty"

CENTRAL_ID=""
CENTRAL_UID=""
central_count=0
while IFS="${FS}" read -r ns_id ns_name ns_engine_name ns_localhost ns_poller_type ns_uid; do
  log "Poller id=${ns_id} name=${ns_name} engine_name=${ns_engine_name} localhost=${ns_localhost} poller_type=${ns_poller_type} uid=${ns_uid:-NULL}"
  if [[ -z "${ns_uid}" || "${ns_uid}" == "NULL" ]]; then
    die "Poller ${ns_name} (id=${ns_id}) has a NULL uid, aborting"
  fi
  [[ "${ns_uid}" =~ ^[0-9]+$ ]] || die "Poller ${ns_name} (id=${ns_id}) has a non-numeric uid '${ns_uid}', aborting"
  if [[ "${ns_localhost}" == "1" ]]; then
    central_count=$((central_count + 1))
    CENTRAL_ID="${ns_id}"
    CENTRAL_UID="${ns_uid}"
  fi
done <<< "${QUERY_RESULT}"

[[ "${central_count}" -eq 1 ]] \
  || die "Expected exactly one central poller (localhost = '1'), found ${central_count}"
log "Central poller: id=${CENTRAL_ID} uid=${CENTRAL_UID}"

# ---------------------------------------------------------------------------
# 2. Stop cbd and centengine
# ---------------------------------------------------------------------------
log "Stopping cbd and centengine..."
systemctl stop cbd centengine

# ---------------------------------------------------------------------------
# 3. Set uid in broker JSON files when missing
# ---------------------------------------------------------------------------
log "Updating ${BROKER_DIR}/*.json..."

shopt -s nullglob
json_files=("${BROKER_DIR}"/*.json)
shopt -u nullglob

if [[ ${#json_files[@]} -eq 0 ]]; then
  log "  No JSON file found in ${BROKER_DIR}, skipping"
fi

for json_file in "${json_files[@]}"; do
  if ! jq -e '.centreonBroker | type == "object"' "${json_file}" > /dev/null 2>&1; then
    log "  WARNING: ${json_file} is not a valid broker JSON file, skipping"
    continue
  fi

  file_uid="$(jq -r '.centreonBroker.uid // empty' "${json_file}")"
  if [[ -n "${file_uid}" ]]; then
    log "  ${json_file}: uid already set to ${file_uid}, skipping"
    continue
  fi

  file_poller_id="$(jq -r '.centreonBroker.poller_id // empty' "${json_file}")"
  file_poller_name="$(jq -r '.centreonBroker.poller_name // empty' "${json_file}")"

  # Match the file against nagios_server: poller_id first, then poller_name.
  target_uid=""
  while IFS="${FS}" read -r ns_id ns_name ns_engine_name ns_localhost ns_poller_type ns_uid; do
    if [[ -n "${file_poller_id}" && "${file_poller_id}" == "${ns_id}" ]]; then
      target_uid="${ns_uid}"
      break
    fi
    if [[ -n "${file_poller_name}" && "${file_poller_name}" == "${ns_name}" ]]; then
      target_uid="${ns_uid}"
      break
    fi
  done <<< "${QUERY_RESULT}"

  if [[ -z "${target_uid}" ]]; then
    log "  WARNING: ${json_file} (poller_id='${file_poller_id}', poller_name='${file_poller_name}') matches no poller, uid not set"
    continue
  fi

  # Insert the uid as text right after the "centreonBroker" key: jq stores
  # numbers as doubles before 1.7 and would round a 64-bit uid.
  tmp_file="$(mktemp "${json_file}.XXXXXX")"
  sed '0,/"centreonBroker"[[:space:]]*:[[:space:]]*{/s//&\n    "uid": '"${target_uid}"',/' \
    "${json_file}" > "${tmp_file}"
  written_uid="$(jq -r '.centreonBroker.uid // empty' "${tmp_file}" 2> /dev/null || true)"
  if [[ "${written_uid}" != "${target_uid}" ]]; then
    rm -f "${tmp_file}"
    die "Failed to set uid ${target_uid} in ${json_file}"
  fi
  chmod --reference="${json_file}" "${tmp_file}"
  chown --reference="${json_file}" "${tmp_file}"
  mv "${tmp_file}" "${json_file}"
  log "  ${json_file}: uid set to ${target_uid}"
done

# ---------------------------------------------------------------------------
# 4. Replace _Module_BAM_1 in engine host cfg files
# ---------------------------------------------------------------------------
log "Updating ${ENGINE_DIR}/*host*.cfg..."

shopt -s nullglob
cfg_files=("${ENGINE_DIR}"/*.cfg)
shopt -u nullglob

if [[ ${#cfg_files[@]} -eq 0 ]]; then
  log "  No *host*.cfg file found in ${ENGINE_DIR}, skipping"
fi

for cfg_file in "${cfg_files[@]}"; do
  if grep -q '_Module_BAM_1\b' "${cfg_file}"; then
    sed -i "s/_Module_BAM_1\b/_Module_BAM_${CENTRAL_UID}/g" "${cfg_file}"
    log "  ${cfg_file}: _Module_BAM_1 replaced with _Module_BAM_${CENTRAL_UID}"
  fi
done

# ---------------------------------------------------------------------------
# 5. Replace _Module_BAM_<central id> in retention.dat
# ---------------------------------------------------------------------------
log "Updating ${RETENTION_FILE}..."

if [[ ! -f "${RETENTION_FILE}" ]]; then
  log "  ${RETENTION_FILE} not found, skipping"
elif grep -q "host_name=_Module_BAM_${CENTRAL_ID}\$" "${RETENTION_FILE}"; then
  sed -i "s/host_name=_Module_BAM_${CENTRAL_ID}\$/host_name=_Module_BAM_${CENTRAL_UID}/" "${RETENTION_FILE}" \
    || die "Failed to update ${RETENTION_FILE}"
  log "  ${RETENTION_FILE}: host_name=_Module_BAM_${CENTRAL_ID} replaced with host_name=_Module_BAM_${CENTRAL_UID}"
fi

# ---------------------------------------------------------------------------
# 6. Rename _Module_BAM_1 in centreon_storage
# ---------------------------------------------------------------------------
log "Renaming _Module_BAM_1 in centreon_storage..."

run_sql centreon_storage << SQL || die "Failed to rename _Module_BAM_1 to _Module_BAM_${CENTRAL_UID}"
UPDATE hosts     SET name = '_Module_BAM_${CENTRAL_UID}' WHERE name = '_Module_BAM_1';
UPDATE resources SET name = '_Module_BAM_${CENTRAL_UID}' WHERE name = '_Module_BAM_1';
UPDATE resources SET parent_name = '_Module_BAM_${CENTRAL_UID}' WHERE parent_name = '_Module_BAM_1';
SQL
log "  centreon_storage updated for uid=${CENTRAL_UID}"

# ---------------------------------------------------------------------------
# 7. Legacy poller_id cleanup queries
# ---------------------------------------------------------------------------
log "Running legacy poller_id cleanup queries..."

run_sql << 'SQL' || die "Cleanup query 1 (instances) failed"
UPDATE centreon_storage.instances i
  JOIN centreon.nagios_server ns      ON ns.id = i.instance_id
  JOIN centreon_storage.instances iu  ON iu.instance_id = ns.uid
                                     AND iu.deleted = 0
   SET i.deleted = 1, i.running = 0
 WHERE ns.uid <> ns.id
   AND i.instance_id NOT IN (SELECT uid FROM centreon.nagios_server WHERE uid IS NOT NULL);
SQL
log "  Cleanup 1/3 (instances) done"

run_sql << 'SQL' || die "Cleanup query 2 (resources) failed"
UPDATE centreon_storage.resources r
  JOIN centreon.nagios_server ns      ON ns.id = r.poller_id
  JOIN centreon_storage.instances iu  ON iu.instance_id = ns.uid
                                     AND iu.deleted = 0
   SET r.enabled = 0
 WHERE ns.uid <> ns.id
   AND r.poller_id NOT IN (SELECT uid FROM centreon.nagios_server WHERE uid IS NOT NULL);
SQL
log "  Cleanup 2/3 (resources) done"

run_sql << 'SQL' || die "Cleanup query 3 (hosts/services) failed"
UPDATE centreon_storage.hosts h
  JOIN centreon.nagios_server ns      ON ns.id = h.instance_id
  JOIN centreon_storage.instances iu  ON iu.instance_id = ns.uid
                                     AND iu.deleted = 0
  LEFT JOIN centreon_storage.services s ON s.host_id = h.host_id
   SET h.enabled = 0, s.enabled = 0
 WHERE ns.uid <> ns.id
   AND h.instance_id NOT IN (SELECT uid FROM centreon.nagios_server WHERE uid IS NOT NULL);
SQL
log "  Cleanup 3/3 (hosts/services) done"

log "Migration from poller_id to uid completed successfully."
log "Note: cbd and centengine were stopped and are NOT restarted by this script."
