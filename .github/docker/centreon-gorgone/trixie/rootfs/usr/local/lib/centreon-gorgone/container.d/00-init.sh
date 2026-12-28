#!/bin/sh

rm -f /tmp/docker.ready

# Named volumes start root:root.
if [ "$(stat -c %u /var/lib/centreon-engine/rw 2>/dev/null)" != "901" ]; then
    sudo chown centreon-engine:centreon-engine /var/lib/centreon-engine/rw
fi

# apt lists are cleared at build time; needed to install plugins at runtime.
sudo apt-get update -qq 2>&1 || true
