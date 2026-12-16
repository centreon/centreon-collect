#!/bin/bash
set -e
set -x

export RUN_ENV=docker

test_file=$1

if [ -f "/.venv/bin/activate" ]; then
  echo "########################### activate python virtual env ###########################"
  source /.venv/bin/activate
fi

# Wait for the database to be up and running.
set +e
while true ; do
  timeout 20 mysql -h${MYSQL_HOST} -uroot -ppassword -e 'SELECT User FROM user' mysql
  retval=$?
  if [ "$retval" = 0 ] ; then
    echo 'DB server is running.'
    break ;
  else
    echo 'DB server is not yet responding.'
    sleep 1
  fi
done
set -e

mysql -h ${MYSQL_HOST} -u root -ppassword -e "CREATE DATABASE \`centreon\`"
mysql -h ${MYSQL_HOST} -u root -ppassword -e "CREATE DATABASE \`centreon-storage\`"
mysql -h ${MYSQL_HOST} -u root -ppassword -e "CREATE DATABASE \`centreon-remote\`"
# Two database accounts:
# - robottest is used by the robot tests to prepare and check the data, always in clear;
# - gorgone is the account of every gorgone started by the tests (see GORGONE_DBUSER in resources.resource). It
#   requires TLS when the tests run in a TLS mode (DB_TLS_MODE), so that a gorgone connecting in clear fails.
gorgone_require_tls=""
if [[ "${DB_TLS_MODE:-none}" != "none" ]]; then
  gorgone_require_tls=" REQUIRE SSL"
fi
mysql -h ${MYSQL_HOST} -u root -ppassword -e "CREATE USER 'robottest'@'%' IDENTIFIED BY 'password'"
mysql -h ${MYSQL_HOST} -u root -ppassword -e "CREATE USER 'gorgone'@'%' IDENTIFIED BY 'password'${gorgone_require_tls}"
for db_user in robottest gorgone; do
  mysql -h ${MYSQL_HOST} -u root -ppassword -e "GRANT ALL PRIVILEGES ON centreon.* TO '${db_user}'@'%'"
  mysql -h ${MYSQL_HOST} -u root -ppassword -e "GRANT ALL PRIVILEGES ON  \`centreon-storage\`.* TO '${db_user}'@'%'"
  mysql -h ${MYSQL_HOST} -u root -ppassword -e "GRANT ALL PRIVILEGES ON  \`centreon-remote\`.* TO '${db_user}'@'%'"
done
mysql -h ${MYSQL_HOST} -u root -ppassword 'centreon' < /usr/local/src/centreon/centreon/www/install/createTables.sql
mysql -h ${MYSQL_HOST} -u root -ppassword 'centreon-remote' < /usr/local/src/centreon/centreon/www/install/createTables.sql
mysql -h ${MYSQL_HOST} -u root -ppassword 'centreon-storage' < /usr/local/src/centreon/centreon/www/install/createTablesCentstorage.sql

echo "##### Starting tests #####"
robot -v 'DBHOST:mariadb' -v 'DBNAME:centreon' -v 'DBNAME_STORAGE:centreon-storage' -v 'DBUSER:robottest' ${test_file}
