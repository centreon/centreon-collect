# syntax=docker/dockerfile:1

# Built from sources (no .deb), context = repo root. TYPE=poller|central selected at runtime.

#############################################
# Stage 1: apt dependency list from the nfpm deb depends
#############################################
FROM --platform=$BUILDPLATFORM mikefarah/yq:4.55.1@sha256:fa87b3ad7c976c0bed64906caf15d7038da29b47d70259a613aa7694de6dc71b AS apt-deps

COPY gorgone/packaging/centreon-gorgone.yaml \
     perl-libs/packaging/centreon-perl-libs-common.yaml \
     .github/docker/centreon-gorgone/trixie/packages.docker-extra \
     .github/docker/centreon-gorgone/trixie/packages.docker-exclude \
     /workdir/

WORKDIR /workdir

# nfpm depends (first alternative, no version) - docker-exclude + docker-extra
# hadolint ignore=DL4006
RUN <<'EOF'
set -euo pipefail
strip() { sed -e '/^---$/d' -e 's/#.*//' -e 's/|.*//' -e 's/([^)]*)//g' -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' -e '/^$/d'; }
yq '... comments="" | .overrides.deb.depends[]' centreon-gorgone.yaml centreon-perl-libs-common.yaml \
  | strip | sort -u > /tmp/nfpm.list
strip < packages.docker-exclude | sort -u > /tmp/exclude.list
strip < packages.docker-extra | sort -u > /tmp/extra.list
grep -vxF -f /tmp/exclude.list /tmp/nfpm.list | cat - /tmp/extra.list | sort -u > /tmp/packages.list
test -s /tmp/packages.list
echo "=== apt packages ===" && cat /tmp/packages.list
EOF

#############################################
# Stage 2: Runtime - Debian 13 slim image
#############################################
FROM debian:13-slim AS gorgone

# Documented image contract — values are normally injected via docker compose / -e flags.
# Declared here so `docker inspect` lists them and `docker exec -it ... bash` sees them.
ENV TYPE= \
    NAME= \
    GORGONE_UID= \
    GORGONE_TOKEN= \
    GORGONE_SSL= \
    CENTRAL_HOST= \
    CENTRAL_PORT= \
    APP_SECRET= \
    SALT= \
    GORGONE_LOG_LEVEL=info \
    CENTREON_API_BASE_URL= \
    CENTREON_API_USERNAME= \
    CENTREON_API_PASSWORD= \
    PULLWSS_TOKEN_NAME= \
    PULLWSS_TOKEN_USER_ID= \
    MYSQL_HOST= \
    MYSQL_DB_CONFIGURATION=centreon \
    MYSQL_DB_STORAGE=centreon_storage \
    MYSQL_USER=centreon \
    MYSQL_PASSWORD=

# Users and groups, as in centreon-common preinstall and centreon-gorgone postinstall.
RUN bash -e <<EOF
groupadd -g 33 www-data 2>/dev/null || true
groupadd -g 900 centreon
useradd -u 900 -g centreon -m -r -l -d /var/spool/centreon -s /bin/bash centreon
groupadd -g 901 centreon-engine
useradd -u 901 -g centreon-engine -m -r -l -d /var/lib/centreon-engine -s /bin/bash centreon-engine
groupadd -g 902 centreon-broker
useradd -u 902 -g centreon-broker -m -r -l -d /var/lib/centreon-broker -s /bin/bash centreon-broker
groupadd -g 903 centreon-gorgone
useradd -u 903 -g centreon-gorgone -m -r -l -d /var/lib/centreon-gorgone -s /bin/bash centreon-gorgone
usermod -aG centreon,www-data,centreon-engine,centreon-broker centreon-gorgone
usermod -aG centreon-gorgone,centreon-engine,centreon-broker centreon
usermod -aG centreon-gorgone,centreon centreon-engine
usermod -aG centreon-gorgone,centreon centreon-broker
EOF

# Configure APT for optimal container usage
COPY <<EOF /etc/apt/apt.conf.d/99custom
Acquire::Retries "10";
Acquire::https::Timeout "300";
Acquire::http::Timeout "300";
APT::Install-Recommends "false";
APT::Install-Suggests "false";
EOF

# Centreon plugins-stable repo (Perl modules), then the apt-deps package list.
RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    --mount=type=bind,from=apt-deps,source=/tmp/packages.list,target=/run/apt-deps/packages.list \
    bash -eo pipefail <<'EOF'
apt-get update
apt-get install -y --no-install-recommends gnupg wget ca-certificates
echo "deb [arch=amd64,arm64] https://packages.centreon.com/apt-plugins-stable/ trixie main" \
    > /etc/apt/sources.list.d/centreon-plugins.list
wget -qO- https://apt-key.centreon.com | gpg --dearmor > /etc/apt/trusted.gpg.d/centreon.gpg
apt-get update
xargs -a /run/apt-deps/packages.list apt-get install -y --no-install-recommends
apt-get remove -y --purge gnupg
apt-get autoremove -y
rm -rf /tmp/* /var/tmp/* /usr/share/doc/* /usr/share/man/*
EOF

# /var/cache/centreon/* (central only) created here: the non-root entrypoint cannot chown them.
RUN bash -e <<EOF
mkdir -p /etc/centreon/config.d/ \
         /etc/centreon-gorgone/config.d/cron.d \
         /etc/centreon-gorgone/config.d/whitelist.conf.d \
         /var/cache/centreon/backup \
         /var/cache/centreon/config/engine \
         /var/cache/centreon/config/broker \
         /var/cache/centreon/config/export \
         /var/cache/centreon/config/vmware \
         /var/cache/centreon-gorgone/autodiscovery \
         /var/lib/centreon/centcore/ \
         /var/lib/centreon-gorgone/.keys \
         /var/log/centreon-gorgone \
         /var/lib/centreon-engine/rw \
         /etc/centreon-engine \
         /etc/centreon-broker \
         /etc/snmp/centreon_traps \
         /usr/local/lib/centreon-gorgone
chown -R centreon-gorgone:centreon /etc/centreon/
chmod -R 775 /etc/centreon/
chown -R centreon-gorgone:centreon-gorgone /etc/centreon-gorgone/
chmod -R 775 /etc/centreon-gorgone/
chown -R centreon:centreon /var/cache/centreon
chmod 0775 /var/cache/centreon /var/cache/centreon/backup
chmod 02775 /var/cache/centreon/config \
            /var/cache/centreon/config/engine \
            /var/cache/centreon/config/broker \
            /var/cache/centreon/config/export \
            /var/cache/centreon/config/vmware
chown -R centreon-gorgone:centreon-gorgone /var/cache/centreon-gorgone
chmod 0775 /var/cache/centreon-gorgone
chmod 0770 /var/cache/centreon-gorgone/autodiscovery
touch /var/lib/centreon/centcore.cmd
chown -R centreon-gorgone:centreon /var/lib/centreon/
chmod -R 775 /var/lib/centreon/
chown -R centreon-engine:centreon-engine /var/lib/centreon-engine
chmod 0755 /var/lib/centreon-engine
chmod 775 /var/lib/centreon-engine/rw
chown centreon-engine:centreon-engine /etc/centreon-engine /etc/centreon-broker
chmod 775 /etc/centreon-engine /etc/centreon-broker
chown centreon:centreon /etc/snmp/centreon_traps
chmod 775 /etc/snmp/centreon_traps
chown -R centreon-gorgone:centreon-gorgone \
          /var/lib/centreon-gorgone \
          /var/log/centreon-gorgone
chmod 775 /var/lib/centreon-gorgone /var/log/centreon-gorgone
chmod 755 /var/lib/centreon-gorgone/.keys
chmod 0755 /var/spool/centreon
chmod 0755 /var/lib/centreon-broker
rm -f /bin/systemctl
EOF

# Gorgone and centreon::common (the only perl-libs part gorgone uses), from sources.
COPY --link --chmod=755 gorgone/gorgoned /usr/bin/gorgoned
COPY --link gorgone/gorgone/ /usr/share/perl5/gorgone/
COPY --link perl-libs/lib/centreon/common/ /usr/share/perl5/centreon/common/

# Configuration files (same layout as the centreon-gorgone package).
COPY --chown=centreon-gorgone:centreon-gorgone --chmod=775 \
     gorgone/packaging/configuration/config.yaml /etc/centreon-gorgone/config.yaml
COPY --chown=centreon-gorgone:centreon-gorgone --chmod=775 \
     gorgone/packaging/configuration/action.yaml /etc/centreon-gorgone/config.d/39-action.yaml
COPY --chown=centreon-gorgone:centreon-gorgone --chmod=775 \
     gorgone/packaging/configuration/whitelist.conf.d/ /etc/centreon-gorgone/config.d/whitelist.conf.d/

# Static poller config — dynamic params (id, token, address, port) are injected via env vars
# (GORGONE_UID, GORGONE_TOKEN, CENTRAL_HOST, CENTRAL_PORT) using load_env_config at startup
COPY --chown=centreon-gorgone:centreon-gorgone --chmod=775 \
     .github/docker/centreon-gorgone/trixie/config/40-gorgoned.yaml \
     /etc/centreon-gorgone/config.d/40-gorgoned.yaml

# TYPE=central config.d files are written at startup by container.d/10-create-config.sh.

# Entrypoint, systemctl shim and sudoers
COPY --link --chmod=755 .github/docker/centreon-gorgone/trixie/systemctl /usr/bin/systemctl
# gRPC client for the systemctl shim's centengine SignalProcess call (replaces
# shelling out to the buf Go binary - see grpc-signal.pl for why).
COPY --link --chmod=755 .github/docker/centreon-gorgone/trixie/grpc-signal.pl /usr/local/lib/centreon-gorgone/grpc-signal.pl
COPY --link --chmod=755 .github/docker/centreon-gorgone/trixie/entrypoint /usr/local/lib/centreon-gorgone/
COPY --link --chmod=600 .github/docker/centreon-gorgone/trixie/sudoers/centreon /etc/sudoers.d/centreon
COPY --link --chmod=600 gorgone/packaging/sudoers.d/centreon-gorgone /etc/sudoers.d/centreon-gorgone
COPY --link --chmod=600 .github/docker/centreon-gorgone/trixie/sudoers/sudoersCentreon /etc/sudoers.d/centreon-docker
COPY --link --chmod=755 gorgone/contrib/gorgone_install_plugins.pl /usr/bin/gorgone_install_plugins.pl

# Perl library path for Debian
ENV PERL5LIB=/usr/share/perl5:/usr/lib/perl5

# Every shipped .pm must load: a missing apt dependency fails the build.
RUN --mount=type=bind,source=.github/docker/centreon-gorgone/trixie/perl-modules-check.pl,target=/tmp/perl-modules-check.pl \
    --mount=type=bind,source=.github/docker/centreon-gorgone/trixie/perl-modules-check.exclude,target=/tmp/perl-modules-check.exclude \
    bash -e <<'EOF'
perl -c /usr/bin/gorgoned
perl -c /usr/local/lib/centreon-gorgone/grpc-signal.pl
perl /tmp/perl-modules-check.pl /tmp/perl-modules-check.exclude /usr/share/perl5 gorgone centreon/common
EOF

# OCI image metadata for supply chain traceability (used by Scout, registries, and auditing)
ARG BUILD_DATE
ARG BUILD_VERSION=unknown
ARG GIT_REVISION=unknown

LABEL org.opencontainers.image.title="Centreon Gorgone" \
      org.opencontainers.image.description="Centreon Gorgone task orchestration and remote execution daemon" \
      org.opencontainers.image.created="${BUILD_DATE}" \
      org.opencontainers.image.version="${BUILD_VERSION}" \
      org.opencontainers.image.revision="${GIT_REVISION}" \
      org.opencontainers.image.source="https://github.com/centreon/centreon-collect" \
      org.opencontainers.image.licenses="Apache-2.0" \
      org.opencontainers.image.vendor="Centreon" \
      org.centreon.package-sources="source:${GIT_REVISION}" \
      org.centreon.base-image="debian:13-slim" \
      org.centreon.release-stage="beta"

# Set the working directory
WORKDIR /etc/centreon-gorgone/

USER centreon-gorgone

# container.d/99-logs.sh touches this file once every startup script has run.
HEALTHCHECK --interval=10s --timeout=3s --start-period=30s --retries=3 \
    CMD test -f /tmp/docker.ready || exit 1

ENTRYPOINT ["/usr/local/lib/centreon-gorgone/container.sh"]

CMD ["/usr/bin/perl", "/usr/bin/gorgoned", "--config=/etc/centreon-gorgone/config.yaml", "--flushoutput"]
