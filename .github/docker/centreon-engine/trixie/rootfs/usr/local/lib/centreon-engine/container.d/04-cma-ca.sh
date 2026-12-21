#!/bin/sh

# CA for the CMA/OpenTelemetry module. Real .deb installs generate it via
# postinstall (centengine -k, packaging/centreon-collect/scripts/
# centreon-engine-daemon-postinstall.sh). This image is built from the build
# output and runs no package script, so it is generated once here at runtime,
# never at build time, into the writable /etc/pki/centreon-engine.
CA_DIR="/etc/pki/centreon-engine"
if [ ! -f "$CA_DIR/default_cma_ca.crt" ] || [ ! -f "$CA_DIR/default_cma_ca.key" ]; then
    # centengine -k always exits 1 even on success (main.cc never sets
    # retval after gen_cma_key()) - check for the files it creates, not $?.
    /usr/sbin/centengine -k || true
fi
