#!/usr/bin/env bash
#
# Copyright 2026 Centreon (https://www.centreon.com/)
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# For more information : contact@centreon.com
#
# clean_poller_id.sh - Migrate Centreon BAM/monitoring from poller_id to uid.
#
# Usage: ./clean_poller_id.sh <db_host> [db_user] [db_port]
#
# The database password is prompted (or read from MYSQL_PWD) so that it never
# ends up in the shell history.
#
# Run it on the central server: the central poller id is read from the
# poller_id field of /etc/centreon-broker/central-broker.json.
#
# Steps:
#   1. Read the database password (prompted, or read from MYSQL_PWD).
#   2. Read the central poller id from
#      /etc/centreon-broker/central-broker.json, then read
#      centreon.nagios_server (id, name, engine_name, localhost, poller_type,
#      uid). Pollers without uid are skipped. Abort if the query fails or if
#      the central poller id is not found in the table (or has no uid).
#   3. Stop cbd and centengine.
#   4. Back up /etc/centreon-broker, /etc/centreon-engine and
#      /var/log/centreon-engine/retention.dat under
#      /var/backups/centreon/clean_poller_id-<timestamp>/.
#   5. Set the "uid" field in /etc/centreon-broker/*.json when missing.
#      Files without poller_id nor poller_name (watchdog.json) are skipped.
#   6. Replace _Module_BAM_<central id> with _Module_BAM_<central uid> in
#      /etc/centreon-engine/*.cfg.
#   7. Replace host_name=_Module_BAM_<central id> with
#      host_name=_Module_BAM_<central uid> in
#      /var/log/centreon-engine/retention.dat.
#   8. Rename _Module_BAM_<central id> to _Module_BAM_<central uid> in
#      centreon_storage (hosts.name, resources.name, resources.parent_name,
#      index_data.host_name).
#   9. (Disabled) Rename _Module_BAM_<central id> to
#      _Module_BAM_<central uid> in centreon.host: Centreon Web already
#      renames this host, doing it here would create a duplicate.
#  10. Run the legacy poller_id cleanup queries on centreon_storage.
#
# Services are NOT restarted by this script.

set -euo pipefail

USAGE="Usage: $0 <db_host> [db_user default:centreon] [db_port default:3306]"
DB_HOST="${1:?${USAGE}}"
DB_USER="${2:-centreon}"
DB_PORT="${3:-3306}"

BROKER_DIR="/etc/centreon-broker"
CENTRAL_CONFIG="${BROKER_DIR}/central-broker.json"
ENGINE_DIR="/etc/centreon-engine"
RETENTION_FILE="/var/log/centreon-engine/retention.dat"
BACKUP_ROOT="/var/backups/centreon"
# Field separator of QUERY_RESULT. Not a whitespace character, so that
# `read` keeps empty fields instead of merging consecutive separators.
FS=$'\x1f'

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
# 1. Database password
# ---------------------------------------------------------------------------
if [[ -z "${MYSQL_PWD:-}" ]]; then
  read -rsp "Password for MariaDB user ${DB_USER}: " DB_PASS || die "Failed to read the password"
  echo
  [[ -n "${DB_PASS}" ]] || die "Empty password, aborting"
  export MYSQL_PWD="${DB_PASS}"
fi

# ---------------------------------------------------------------------------
# 2. Read nagios_server and resolve the central poller
# ---------------------------------------------------------------------------
[[ -f "${CENTRAL_CONFIG}" ]] \
  || die "${CENTRAL_CONFIG} not found, this script must run on the central server"

CENTRAL_ID="$(jq -r '.centreonBroker.poller_id // empty' "${CENTRAL_CONFIG}")"
[[ -n "${CENTRAL_ID}" ]] || die "No poller_id field in ${CENTRAL_CONFIG}"
[[ "${CENTRAL_ID}" =~ ^[0-9]+$ ]] || die "Invalid poller_id '${CENTRAL_ID}' in ${CENTRAL_CONFIG}"
log "Central poller id read from ${CENTRAL_CONFIG}: ${CENTRAL_ID}"

log "Reading centreon.nagios_server on ${DB_HOST}:${DB_PORT}..."

if ! raw_result="$(run_sql -N -B -e \
  "SELECT id, name, engine_name, localhost, poller_type, uid
     FROM centreon.nagios_server;")"; then
  die "Failed to query centreon.nagios_server"
fi
QUERY_RESULT="${raw_result//$'\t'/${FS}}"

[[ -n "${QUERY_RESULT}" ]] || die "centreon.nagios_server is empty"

CENTRAL_UID=""
while IFS="${FS}" read -r ns_id ns_name ns_engine_name ns_localhost ns_poller_type ns_uid; do
  log "Poller id=${ns_id} name=${ns_name} engine_name=${ns_engine_name} localhost=${ns_localhost} poller_type=${ns_poller_type} uid=${ns_uid:-NULL}"
  if [[ -z "${ns_uid}" || "${ns_uid}" == "NULL" ]]; then
    log "Poller ${ns_name} (id=${ns_id}) has no uid, skipping"
    continue
  fi
  [[ "${ns_uid}" =~ ^[0-9]+$ ]] || die "Poller ${ns_name} (id=${ns_id}) has a non-numeric uid '${ns_uid}', aborting"
  if [[ "${ns_id}" == "${CENTRAL_ID}" ]]; then
    CENTRAL_UID="${ns_uid}"
    break
  fi
done <<< "${QUERY_RESULT}"

[[ -n "${CENTRAL_UID}" ]] \
  || die "Central poller id=${CENTRAL_ID} (from ${CENTRAL_CONFIG}) not found in centreon.nagios_server"
log "Central poller: id=${CENTRAL_ID} uid=${CENTRAL_UID}"

# ---------------------------------------------------------------------------
# 3. Stop cbd and centengine
# ---------------------------------------------------------------------------
log "Stopping cbd and centengine..."
systemctl stop cbd centengine

# ---------------------------------------------------------------------------
# 4. Back up the files this script may change
# ---------------------------------------------------------------------------
BACKUP_DIR="${BACKUP_ROOT}/clean_poller_id-$(date '+%Y%m%d-%H%M%S')"
log "Backing up files to ${BACKUP_DIR}..."
mkdir -p "${BACKUP_DIR}"
for backup_src in "${BROKER_DIR}" "${ENGINE_DIR}" "${RETENTION_FILE}"; do
  if [[ -e "${backup_src}" ]]; then
    cp -a "${backup_src}" "${BACKUP_DIR}/" || die "Failed to back up ${backup_src} to ${BACKUP_DIR}"
  else
    log "  ${backup_src} not found, backup skipped"
  fi
done
log "  Backup done. Restore with: cp -a ${BACKUP_DIR}/<source> <destination>"

# ---------------------------------------------------------------------------
# 5. Set uid in broker JSON files when missing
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

  # A file without poller identity (watchdog.json for instance) does not
  # configure a poller: it takes no uid.
  if [[ -z "${file_poller_id}" && -z "${file_poller_name}" ]]; then
    log "  ${json_file}: no poller_id nor poller_name, skipping"
    continue
  fi

  # Match the file against nagios_server. When both poller_id and
  # poller_name are present, both must match the same poller: accepting a
  # match on a single field could pick the wrong poller. nagios_server.id
  # is a primary key, so an id matches at most one poller.
  target_uid=""
  while IFS="${FS}" read -r ns_id ns_name ns_engine_name ns_localhost ns_poller_type ns_uid; do
    if [[ -n "${file_poller_id}" && "${file_poller_id}" != "${ns_id}" ]]; then
      continue
    fi
    if [[ -n "${file_poller_name}" && "${file_poller_name}" != "${ns_name}" ]]; then
      continue
    fi
    target_uid="${ns_uid}"
  done <<< "${QUERY_RESULT}"

  if [[ -z "${target_uid}" ]]; then
    die "${json_file} (poller_id='${file_poller_id}', poller_name='${file_poller_name}') matches no poller in centreon.nagios_server, aborting"
  fi
  # mysql -B prints a NULL column as the string NULL: writing it would make
  # the file invalid JSON, and cbd requires a 64-bit integer uid.
  if [[ ! "${target_uid}" =~ ^[0-9]+$ ]]; then
    die "${json_file} (poller_id='${file_poller_id}', poller_name='${file_poller_name}') matches a poller without a valid uid ('${target_uid}') in centreon.nagios_server, aborting"
  fi

  # Insert the uid as text right after the "centreonBroker" key: jq stores
  # numbers as doubles before 1.7 and would round a 64-bit uid, so the
  # written value is checked on the raw text; jq only checks that the
  # result is valid JSON with a uid key, which rounding cannot affect.
  tmp_file="$(mktemp "${json_file}.XXXXXX")"
  sed '0,/"centreonBroker"[[:space:]]*:[[:space:]]*{/s//&\n    "uid": '"${target_uid}"',/' \
    "${json_file}" > "${tmp_file}"
  # The sed pattern needs "centreonBroker" and its { on the same line;
  # otherwise it inserts nothing and must not pass silently.
  if ! grep -q "^    \"uid\": ${target_uid},\$" "${tmp_file}" \
    || ! jq -e '.centreonBroker | has("uid")' "${tmp_file}" > /dev/null 2>&1; then
    rm -f "${tmp_file}"
    die "Failed to insert uid ${target_uid} in ${json_file}, file left unchanged; add \"uid\": ${target_uid} to its centreonBroker object by hand"
  fi
  chmod --reference="${json_file}" "${tmp_file}"
  chown --reference="${json_file}" "${tmp_file}"
  mv "${tmp_file}" "${json_file}"
  log "  ${json_file}: uid set to ${target_uid}"
done

# ---------------------------------------------------------------------------
# 6. Replace _Module_BAM_<central id> in engine cfg files
# ---------------------------------------------------------------------------
log "Updating ${ENGINE_DIR}/*.cfg..."

shopt -s nullglob
cfg_files=("${ENGINE_DIR}"/*.cfg)
shopt -u nullglob

if [[ ${#cfg_files[@]} -eq 0 ]]; then
  log "  No *.cfg file found in ${ENGINE_DIR}, skipping"
fi

for cfg_file in "${cfg_files[@]}"; do
  if grep -q "_Module_BAM_${CENTRAL_ID}\b" "${cfg_file}"; then
    sed -i "s/_Module_BAM_${CENTRAL_ID}\b/_Module_BAM_${CENTRAL_UID}/g" "${cfg_file}"
    log "  ${cfg_file}: _Module_BAM_${CENTRAL_ID} replaced with _Module_BAM_${CENTRAL_UID}"
  fi
done

# ---------------------------------------------------------------------------
# 7. Replace _Module_BAM_<central id> in retention.dat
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
# 8. Rename _Module_BAM_<central id> in centreon_storage
# ---------------------------------------------------------------------------
log "Renaming _Module_BAM_${CENTRAL_ID} in centreon_storage..."

run_sql centreon_storage << SQL || die "Failed to rename _Module_BAM_${CENTRAL_ID} to _Module_BAM_${CENTRAL_UID}"
UPDATE hosts      SET name        = '_Module_BAM_${CENTRAL_UID}' WHERE name        = '_Module_BAM_${CENTRAL_ID}';
UPDATE resources  SET name        = '_Module_BAM_${CENTRAL_UID}' WHERE name        = '_Module_BAM_${CENTRAL_ID}';
UPDATE resources  SET parent_name = '_Module_BAM_${CENTRAL_UID}' WHERE parent_name = '_Module_BAM_${CENTRAL_ID}';
UPDATE index_data SET host_name   = '_Module_BAM_${CENTRAL_UID}' WHERE host_name   = '_Module_BAM_${CENTRAL_ID}';
SQL
log "  centreon_storage updated for uid=${CENTRAL_UID}"

# ---------------------------------------------------------------------------
# 9. Rename _Module_BAM_<central id> in centreon.host
# ---------------------------------------------------------------------------
# Disabled: Centreon Web already renames this host, doing it here would
# create a duplicate.
# log "Renaming _Module_BAM_${CENTRAL_ID} in centreon.host..."

# run_sql centreon << SQL || die "Failed to rename _Module_BAM_${CENTRAL_ID} to _Module_BAM_${CENTRAL_UID} in centreon.host"
# UPDATE host SET host_name = '_Module_BAM_${CENTRAL_UID}' WHERE host_name = '_Module_BAM_${CENTRAL_ID}';
# SQL
# log "  centreon.host updated for uid=${CENTRAL_UID}"

# ---------------------------------------------------------------------------
# 10. Legacy poller_id cleanup queries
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
