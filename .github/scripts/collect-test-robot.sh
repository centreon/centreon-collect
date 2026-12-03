#!/bin/bash
set -e
set -x

export RUN_ENV=docker

test_file=$1
database_type=$2
#this env variable is a json that contains some test params
export TESTS_PARAMS=$3

echo "########################### execute tests with params: $TESTS_PARAMS ###########################"

if [ -f "/.venv/bin/activate" ]; then
  echo "########################### activate python virtual env ###########################"
  source /.venv/bin/activate
fi

. /etc/os-release
distrib=${ID}
distrib=$(echo $distrib | tr '[:lower:]' '[:upper:]')

#cpu=$(lscpu | awk '$1 ~ "Architecture" { print $2 }')
if [[ "$test_file" =~ "unstable" ]] ; then
  exit 0
fi

if [ ${database_type} == 'mysql' ] && [ ! -f tests/${test_file}.mysql ]; then
    echo > tests/log.html
    echo '<?xml version="1.0" encoding="UTF-8"?>' > tests/output.xml
    echo '<robot generator="Robot 6.0.2 (Python 3.9.14 on linux)" generated="20230517 15:35:12.235" rpa="false" schemaversion="3"></robot>' >> tests/output.xml
    echo > tests/report.html
    exit 0
fi

echo "###########################  start sshd ###########################"
if [ ! -f /etc/ssh/ssh_host_rsa_key ]; then
  ssh-keygen -t rsa -N '' -f /etc/ssh/ssh_host_rsa_key
  ssh-keygen -t dsa -N '' -f /etc/ssh/ssh_host_dsa_key
fi

/usr/sbin/sshd -D  &

if [ $database_type == 'mysql' ]; then
    echo "########################### Start MySQL ######################################"
    /usr/sbin/mysqldtoto --user=root &
else
    echo "########################### Start MariaDB ######################################"
    if [ "$distrib" = "ALMALINUX" ]; then
      mariadbd --socket=/var/lib/mysql/mysql.sock --user=root > /dev/null 2>&1 &
    else
      mariadbd --socket=/run/mysqld/mysqld.sock --user=root > /dev/null 2>&1 &
    fi
    sleep 5
fi


echo "########################## Install centreon collect ###########################"
echo "Installation..."
if [ "$distrib" = "ALMALINUX" ]; then
  rm -f ./*-selinux-*.rpm # avoid to install selinux packages which are dependent to centreon-common-selinux
  # retry on transient mirror errors (SSL errors, broken repomd.xml);
  # skip an unreadable system repository: the packages under test are local files
  for attempt in 1 2 3 4 5; do
    dnf clean all
    if dnf install -y --setopt=retries=5 --setopt=timeout=60 --setopt=skip_if_unavailable=True ./*.rpm; then
      break
    fi
    if [ "$attempt" -eq 5 ]; then
      echo "dnf install failed after $attempt attempts" >&2
      exit 1
    fi
    echo "dnf install failed (attempt $attempt), retrying in $((attempt * 15))s" >&2
    sleep $((attempt * 15))
  done
else
  apt-get update
  apt-get install -y ./*.deb
fi

ulimit -c unlimited

#only privileged container can write core files
if [ $test_file != 'connector_ssh/connector_ssh.robot' ] ; then
  echo '/tmp/core.%p' > /proc/sys/kernel/core_pattern
fi

#remove git dubious ownership
/usr/bin/git config --global --add safe.directory $PWD

echo "###### git clone opentelemetry-proto  #######"
git clone --depth=1 --single-branch https://github.com/open-telemetry/opentelemetry-proto.git opentelemetry-proto

echo "##### Starting tests #####"
cd tests
./init-proto.sh

echo "####################### Run Centreon Collect Robot Tests #######################"
# Without it, a process started by Robot can abort in the gRPC fork handlers
# of the Python package (seen on alma9, Python 3.9).
export GRPC_ENABLE_FORK_SUPPORT=0
robot -e unstable $test_file
