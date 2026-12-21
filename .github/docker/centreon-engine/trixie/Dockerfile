# syntax=docker/dockerfile:1

# Built from the collect build output staged by .github/scripts/collect-docker-stage.sh,
# passed as the "stage" build context. Context = repo root.

# apt dependency list from the deb depends of the engine package closure
FROM --platform=$BUILDPLATFORM mikefarah/yq:4.55.1@sha256:fa87b3ad7c976c0bed64906caf15d7038da29b47d70259a613aa7694de6dc71b AS apt-deps

COPY packaging/centreon-collect/centreon-engine.yaml \
     packaging/centreon-collect/centreon-engine-daemon.yaml \
     packaging/centreon-collect/centreon-engine-opentelemetry.yaml \
     packaging/centreon-collect/centreon-clib.yaml \
     packaging/centreon-collect/centreon-protobuf-lib.yaml \
     packaging/centreon-collect/centreon-broker-core.yaml \
     packaging/centreon-collect/centreon-broker.yaml \
     packaging/centreon-collect/centreon-connector-perl.yaml \
     packaging/centreon-collect/centreon-connector-ssh.yaml \
     .github/docker/centreon-engine/trixie/build/apt-extra.list \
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

ENV DEBIAN_FRONTEND=noninteractive \
    GORGONE_UID= \
    NAME= \
    GORGONE_TOKEN= \
    CENTRAL_HOST= \
    APP_SECRET= \
    SALT= \
    SMTP_HOST= \
    SMTP_PORT=25 \
    SMTP_FROM=centreon-engine@localhost \
    SMTP_TLS=off

# Create users and groups (must match current setup for compatibility)
RUN bash -e <<EOF
groupadd -g 33 www-data 2>/dev/null || true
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
usermod -aG centreon-gorgone centreon-engine
usermod -aG centreon centreon-engine
usermod -aG www-data centreon-engine
usermod -aG sudo centreon-engine
EOF

# Configure APT for optimal container usage
COPY <<EOF /etc/apt/apt.conf.d/99custom
Acquire::Retries "10";
Acquire::https::Timeout "300";
Acquire::http::Timeout "300";
APT::Install-Recommends "false";
APT::Install-Suggests "false";
EOF

# libcap2-bin, gnupg and wget are only needed in this layer.
RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    --mount=type=bind,from=apt-deps,source=/tmp/satisfy,target=/run/apt-deps/satisfy \
    bash -eo pipefail <<'EOF'
apt-get update
apt-get install -y --no-install-recommends gnupg wget ca-certificates libcap2-bin
wget -qO- https://apt-key.centreon.com | gpg --dearmor > /etc/apt/trusted.gpg.d/centreon.gpg
echo "deb [arch=amd64,arm64] https://packages.centreon.com/apt-plugins-stable/ trixie main" > /etc/apt/sources.list.d/centreon-plugins.list
apt-get update
apt-get satisfy -y --no-install-recommends "$(cat /run/apt-deps/satisfy)"
setcap cap_net_raw+ep /usr/lib/nagios/plugins/check_icmp
apt-get remove -y --purge libcap2-bin gnupg wget
apt-get autoremove -y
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
mkdir -p /var/lib/centreon/centplugins \
         /usr/lib/nagios/plugins/custom \
         /usr/lib64/nagios
ln -s /usr/lib/nagios/plugins /usr/lib64/nagios/plugins
chown centreon-engine:centreon-engine \
      /var/lib/centreon/centplugins \
      /usr/lib/nagios/plugins/custom
chmod 0755 /var/spool/centreon
chmod 0755 /var/lib/centreon-gorgone

# centengine spawns notification commands with a from-scratch environment
# built only from NAGIOS_*/macro variables (see
# common/process/src/spawnp_launcher.cc's posix_spawnp call and
# engine/src/commands/raw.cc) - it does NOT inherit the container's own
# environ, so neither $HOME nor an $MSMTPRC env var ever reaches msmtp when
# centengine (rather than a manual docker exec) is what runs the command.
# msmtp's last, env-independent fallback is the fixed /etc/msmtprc path, so
# pre-create it owned by centreon-engine here: the container.d entrypoint
# runs as that unprivileged user and can then overwrite this file's
# contents (needs write access to the file, not to /etc itself) without
# ever needing root or a working env var at notification time.
touch /etc/msmtprc
chown centreon-engine:centreon-engine /etc/msmtprc
chmod 600 /etc/msmtprc
EOF

# Mode of the package postinstall: it holds the app secret and salt.
COPY --chown=centreon-engine:centreon-engine --chmod=660 <<EOF /etc/centreon-engine/engine-context.json
{"app_secret":"","salt":""}
EOF

# Root-owned and outside /var/lib/centreon-engine (the engine user's home and
# cbmod's default cache directory), so that directory can be persisted on a
# volume without freezing the entrypoint at its first-install version.
COPY --chmod=755 \
     .github/docker/centreon-engine/trixie/rootfs/usr/local/lib/centreon-engine /usr/local/lib/centreon-engine

COPY --chmod=600 .github/docker/centreon-engine/trixie/rootfs/etc/sudoers.d/centreon /etc/sudoers.d/centreon

RUN --mount=type=bind,from=stage,source=manifest,target=/run/stage/manifest \
    --mount=type=bind,source=.github/docker/centreon-engine/trixie/build/stage-check.sh,target=/run/stage/stage-check.sh \
    bash /run/stage/stage-check.sh /run/stage/manifest

# OCI image metadata for supply chain traceability (used by Scout, registries, and auditing)
ARG BUILD_DATE
ARG BUILD_VERSION=unknown
ARG PACKAGE_SOURCES=unknown
ARG GIT_REVISION=unknown

LABEL org.opencontainers.image.title="Centreon Engine" \
      org.opencontainers.image.description="Centreon Engine monitoring scheduler/executor" \
      org.opencontainers.image.created="${BUILD_DATE}" \
      org.opencontainers.image.version="${BUILD_VERSION}" \
      org.opencontainers.image.revision="${GIT_REVISION}" \
      org.opencontainers.image.source="https://github.com/centreon/centreon-collect" \
      org.opencontainers.image.licenses="Apache-2.0" \
      org.opencontainers.image.vendor="Centreon" \
      org.centreon.package-sources="${PACKAGE_SOURCES}" \
      org.centreon.base-image="debian:13-slim" \
      org.centreon.release-stage="beta"

# gRPC engine management API (inter-container, no host mapping needed)
EXPOSE 50155

WORKDIR /var/lib/centreon-engine

USER centreon-engine

# /tmp/docker.ready is touched by 99-logs.sh once every container.d/*.sh
# entrypoint script has run, right before centengine itself is exec'd.
HEALTHCHECK --interval=10s --timeout=5s --start-period=30s --retries=3 \
    CMD test -f /tmp/docker.ready || exit 1

ENTRYPOINT ["/usr/local/lib/centreon-engine/container.sh"]

CMD ["/usr/sbin/centengine", "/etc/centreon-engine/centengine.cfg"]
