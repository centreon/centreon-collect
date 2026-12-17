#!/bin/bash
# Installs the packages under test (./*.rpm or ./*.deb) in the robot test container.
# Offline first: the test images ship every Requires. Weak dependencies (Recommends, e.g. logrotate)
# are not installed: the tests do not need them and they would be fetched from the network.
# Retries are done by the caller.
set -e
set -x

. /etc/os-release

if [ "$ID" = "almalinux" ]; then
  rm -f ./*-selinux-*.rpm # avoid to install selinux packages which are dependent to centreon-common-selinux
  if dnf install -y --setopt=install_weak_deps=False --disablerepo='*' ./*.rpm; then
    exit 0
  fi
  echo "::warning::offline install failed, a dependency is missing from the test image"
  dnf clean metadata
  dnf install -y --setopt=install_weak_deps=False --setopt=retries=2 --setopt=timeout=60 --setopt=skip_if_unavailable=True ./*.rpm
elif [ "$ID" = "opensuse-leap" ]; then
  rm -f ./*-selinux-*.rpm # avoid to install selinux packages which are dependent to centreon-common-selinux
  # the signing key of the packages under test is not imported in the test image
  if zypper -n --no-gpg-checks --no-refresh install --no-recommends ./*.rpm; then
    exit 0
  fi
  echo "::warning::offline install failed, a dependency is missing from the test image"
  zypper -n refresh
  zypper -n --no-gpg-checks install --no-recommends ./*.rpm
else
  if apt-get install -y --no-install-recommends ./*.deb; then
    exit 0
  fi
  echo "::warning::offline install failed, a dependency is missing from the test image"
  apt-get update
  apt-get install -y --no-install-recommends ./*.deb
fi
