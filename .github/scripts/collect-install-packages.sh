#!/bin/bash
# Installs the packages under test (./*.rpm or ./*.deb) in the robot test container.
# Offline first: the test images ship every dependency. Retries are done by the caller.
set -e
set -x

. /etc/os-release

if [ "$ID" = "almalinux" ]; then
  rm -f ./*-selinux-*.rpm # avoid to install selinux packages which are dependent to centreon-common-selinux
  if dnf install -y --disablerepo='*' ./*.rpm; then
    exit 0
  fi
  echo "::warning::offline install failed, a dependency is missing from the test image"
  dnf clean metadata
  dnf install -y --setopt=retries=2 --setopt=timeout=60 --setopt=skip_if_unavailable=True ./*.rpm
else
  if apt-get install -y ./*.deb; then
    exit 0
  fi
  echo "::warning::offline install failed, a dependency is missing from the test image"
  apt-get update
  apt-get install -y ./*.deb
fi
