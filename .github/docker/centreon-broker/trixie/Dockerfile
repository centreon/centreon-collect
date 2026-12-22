# syntax=docker/dockerfile:1

# Built from the collect build output staged by .github/scripts/collect-docker-stage.sh,
# passed as the "stage" build context. Context = repo root.

# apt dependency list from the deb depends of the broker package closure
FROM --platform=$BUILDPLATFORM mikefarah/yq:4.55.1@sha256:fa87b3ad7c976c0bed64906caf15d7038da29b47d70259a613aa7694de6dc71b AS apt-deps

COPY packaging/centreon-collect/centreon-broker-cbd.yaml \
     packaging/centreon-collect/centreon-broker-core.yaml \
     packaging/centreon-collect/centreon-broker.yaml \
     packaging/centreon-collect/centreon-clib.yaml \
     packaging/centreon-collect/centreon-protobuf-lib.yaml \
     .github/docker/centreon-broker/trixie/build/apt-extra.list \
     /workdir/

WORKDIR /workdir

# External depends kept raw (alternatives, versions) for apt-get satisfy; internal ones must
# be in the closure above, which the stage holds.
# hadolint ignore=DL4006
RUN <<'EOF'
set -euo pipefail
yq '... comments="" | .overrides.deb.depends[]' centreon-*.yaml | sed -e '/^---$/d' -e '/^$/d' | sort -u > /tmp/depends
closure=$(ls centreon-*.yaml | sed 's/\.yaml$//')
for pkg in $(sed -n 's/^\(centreon-[^ ]*\).*/\1/p' /tmp/depends); do
  echo "$closure" | grep -qxF "$pkg" || { echo "$pkg is not in the image closure" >&2; exit 1; }
done
sed -e 's/#.*//' -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' -e '/^$/d' apt-extra.list > /tmp/extra
grep -v '^centreon-' /tmp/depends | cat - /tmp/extra | paste -sd, - | sed 's/,/, /g' > /tmp/satisfy
test -s /tmp/satisfy
echo "=== apt-get satisfy ===" && cat /tmp/satisfy
EOF

FROM debian:13-slim AS runtime

ARG VERSION
ARG IS_CLOUD
ARG STABILITY

ENV DEBIAN_FRONTEND=noninteractive

# APP_SECRET/SALT: optional, needed only to decrypt an AES-encrypted db_password.
ENV APP_SECRET= \
    SALT=

# Create users and groups (must match current setup for compatibility)
RUN bash -e <<EOF
groupadd -g 900 centreon
useradd -u 900 -g centreon -m -r -l -d /var/spool/centreon -c "Centreon" -s /bin/bash centreon
groupadd -g 901 centreon-engine
useradd -u 901 -g centreon-engine -m -r -l -d /var/lib/centreon-engine -c "Centreon Engine" -s /bin/bash centreon-engine
groupadd -g 902 centreon-broker
useradd -u 902 -g centreon-broker -m -r -l -d /var/lib/centreon-broker -c "Centreon Broker" -s /bin/bash centreon-broker
groupadd -g 903 centreon-gorgone
useradd -u 903 -g centreon-gorgone -m -r -l -d /var/lib/centreon-gorgone -c "Centreon Gorgone" -s /bin/bash centreon-gorgone
usermod -aG centreon-broker centreon-engine
usermod -aG centreon-engine centreon-broker
usermod -aG centreon-gorgone centreon-broker
usermod -aG centreon centreon-broker
EOF

# Configure APT for optimal container usage
COPY <<EOF /etc/apt/apt.conf.d/99custom
Acquire::Retries "10";
Acquire::https::Timeout "300";
Acquire::http::Timeout "300";
APT::Install-Recommends "false";
APT::Install-Suggests "false";
EOF

RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    --mount=type=bind,from=apt-deps,source=/tmp/satisfy,target=/run/apt-deps/satisfy \
    bash -eo pipefail <<'EOF'
apt-get update
apt-get satisfy -y --no-install-recommends "$(cat /run/apt-deps/satisfy)"
rm -rf /tmp/* /var/tmp/* /usr/share/doc/* /usr/share/man/* /usr/share/info/* /usr/share/locale/* /var/cache/apt/* /var/log/*
EOF

# Package payload with the .deb modes; owners from the manifest below.
COPY --link --from=stage rootfs/ /

# Owners of the package payload, and what the package scripts do outside of it.
RUN --mount=type=bind,from=stage,source=manifest,target=/run/stage/manifest \
    bash -eo pipefail <<'EOF'
while read -r mode owner path; do
  if [[ "$owner" != root:root ]]; then
    chown "$owner" "$path"
    chmod "$mode" "$path"
  fi
done < /run/stage/manifest
chmod 0755 /var/spool/centreon
chmod 0755 /var/lib/centreon-engine
chmod 0755 /var/lib/centreon-gorgone
# Private engine-context.json, not a shared volume - group-writable so centreon-broker (already a member) can write it without root.
mkdir -p /etc/centreon-engine
chown centreon-engine:centreon-engine /etc/centreon-engine
chmod 775 /etc/centreon-engine
EOF

# Root-owned, outside /var/lib/centreon-broker (the broker user's home).
COPY --chmod=755 \
     .github/docker/centreon-broker/trixie/rootfs/usr/local/lib/centreon-broker /usr/local/lib/centreon-broker

# Fingerprint of the package-default config (no SQL/storage output - cbd
# would run but persist nothing). container.sh refuses to start if the
# config it's given still matches this, instead of running uselessly. Stored
# under /var/lib/centreon-broker, NOT /etc/centreon-broker - the latter is
# the real-world volume mount point for a real config, and an empty mount
# would mask a fingerprint stored there too, silently disabling this check.
RUN bash -eo pipefail <<'EOF'
sha256sum /etc/centreon-broker/central-broker.json | cut -d' ' -f1 > /var/lib/centreon-broker/.default-config.sha256
EOF

RUN --mount=type=bind,from=stage,source=manifest,target=/run/stage/manifest \
    --mount=type=bind,source=.github/docker/centreon-engine/trixie/build/stage-check.sh,target=/run/stage/stage-check.sh \
    bash /run/stage/stage-check.sh /run/stage/manifest

# Deps for api_control.py (reload/restart shim). Unpinned: internal shim, not a published library.
RUN bash -e <<EOF
python3 -m venv /opt/centreon/venv
/opt/centreon/venv/bin/pip install --no-cache-dir --upgrade pip
/opt/centreon/venv/bin/pip install --no-cache-dir \
    fastapi \
    uvicorn
chown -R centreon-broker:centreon-broker /opt/centreon/venv
EOF

ENV PATH="/opt/centreon/venv/bin:$PATH"

# OCI image metadata for supply chain traceability (used by Scout, registries, and auditing)
ARG BUILD_DATE
ARG BUILD_VERSION=unknown
ARG PACKAGE_SOURCES=unknown
ARG GIT_REVISION=unknown

LABEL org.opencontainers.image.title="Centreon Broker" \
      org.opencontainers.image.description="Centreon Broker event broker (BBDO protocol)" \
      org.opencontainers.image.created="${BUILD_DATE}" \
      org.opencontainers.image.version="${BUILD_VERSION}" \
      org.opencontainers.image.revision="${GIT_REVISION}" \
      org.opencontainers.image.source="https://github.com/centreon/centreon-collect" \
      org.opencontainers.image.licenses="Apache-2.0" \
      org.opencontainers.image.vendor="Centreon" \
      org.centreon.package-sources="${PACKAGE_SOURCES}" \
      org.centreon.base-image="debian:13-slim" \
      org.centreon.release-stage="beta"

# Expose ports (same as current Dockerfile)
# gRPC central-module
EXPOSE 51003
# bbdo central-broker
EXPOSE 5669
# gRPC central-broker
EXPOSE 51001
# bbdo central-rrd
EXPOSE 5670
# gRPC central-rrd
EXPOSE 51002
# api_control.py (reload/restart shim)
EXPOSE 8080

WORKDIR /var/lib/centreon-broker

USER centreon-broker

# container.sh touches /tmp/docker.ready once startup has completed.
HEALTHCHECK --interval=10s --timeout=5s --start-period=30s --retries=3 \
    CMD test -f /tmp/docker.ready || exit 1

ENTRYPOINT ["/usr/local/lib/centreon-broker/container.sh"]

# Runs cbd under the reload/restart shim by default (POST /reload, POST
# /restart, GET /health on :8080). Override CMD with
# ["cbd", "/etc/centreon-broker/central-broker.json"] to run cbd directly.
# Note: cbd's `-c`/`--check` validates and exits, it is not a config-path flag.
# A real config must be mounted over central-broker.json - container.sh
# refuses to start on the untouched package default.
CMD ["/opt/centreon/venv/bin/python3", "/usr/local/lib/centreon-broker/api_control.py", "/etc/centreon-broker/central-broker.json"]
