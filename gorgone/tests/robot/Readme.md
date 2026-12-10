## Robot tests for Gorgone

RobotFramework is an end to end test framework, used here to test Gorgone.

### setup containers

You need to have docker daemon up and running.

Every command consider you are at the racine of the centreon-collect repository, 
and there is an up to date centreon/centreon repository next to this one.
(this is used to set up the database, you need it only for the first start of the mariadb container, or when you purge it)

First you need to build the test image, we use bookworm and will tag it 'gorgone-bookworm', see .github/docker for other supported OS :
```
docker build --file ./.github/docker/gorgone/bookworm/Dockerfile.testing-dependencies --progress=plain -t gorgone-bookworm . 
```

Now you can launch it with a mariadb container, this is where you will run all tests.

Create the 2 container with a network for easy communication :
```
docker network create robot-gorgone-bookworm
docker run --env MARIADB_ROOT_PASSWORD=password --detach --network robot-gorgone-bookworm --name mariadb mariadb
# update the path to reflect where your repository are, this should only work on linux.
docker run --network robot-gorgone-bookworm --name 'gorgone-bookworm' -v $(pwd):/centreon-collect/:rw  -v $(pwd)/../centreon:/centreon/:rw -it  gorgone-bookworm bash
```

Connect to the robot bookworm container, go to the mount point, and create the databases needed : 
```
cd /

# please check .github/workflows/gorgone.yml file for any update on this.

mysql -h mariadb -u root -ppassword -e "CREATE DATABASE \`centreon\`"
mysql -h mariadb -u root -ppassword -e "CREATE DATABASE \`centreon-remote\`"
mysql -h mariadb -u root -ppassword -e "CREATE DATABASE \`centreon-storage\`"
# robottest is the account of the robot tests, gorgone the account of every gorgone started by the tests
# (add REQUIRE SSL to the gorgone account to test a TLS mode, see "Database TLS")
mysql -h mariadb -u root -ppassword -e "CREATE USER 'robottest'@'%' IDENTIFIED BY 'password'"
mysql -h mariadb -u root -ppassword -e "CREATE USER 'gorgone'@'%' IDENTIFIED BY 'password'"
for db_user in robottest gorgone; do
  mysql -h mariadb -u root -ppassword -e "GRANT ALL PRIVILEGES ON centreon.* TO '${db_user}'@'%'"
  mysql -h mariadb -u root -ppassword -e "GRANT ALL PRIVILEGES ON \`centreon-remote\`.* TO '${db_user}'@'%'"
  mysql -h mariadb -u root -ppassword -e "GRANT ALL PRIVILEGES ON \`centreon-storage\`.* TO '${db_user}'@'%'"
done
mysql -h mariadb -u root -ppassword 'centreon' < centreon/centreon/www/install/createTables.sql
mysql -h mariadb -u root -ppassword 'centreon-remote' < centreon/centreon/www/install/createTables.sql
mysql -h mariadb -u root -ppassword 'centreon-storage' < centreon/centreon/www/install/createTablesCentstorage.sql
# we install gorgone because we want all dependancy to come from the package manager to be sure they work.
# locally you should use the code in the repository, which is controlled in robot execution by the argument -v 'gorgone_binary:...'
# by default and on the CI the binary used is the one installed by the package manager (from freshly built package)
apt update
apt install -y centreon-gorgone
cd /centreon-collect/
```

### Execute all tests
Launch robot tests with parameters to connect to the db and use the local gorgone binary : 
```
robot --loglevel TRACE -v 'gorgone_binary:/centreon-collect/gorgone/gorgoned' -v 'DBHOST:mariadb' -v 'DBNAME:centreon' -v 'DBNAME_STORAGE:centreon-storage' -v 'DBUSER:robottest' /centreon-collect/gorgone/tests/robot/tests/
```

### Database TLS

Every gorgone started by the tests connects to the database in the mode given by the `DB_TLS_MODE` robot variable
(or environment variable): `none` (default), `tls-no-verify` or `tls-verify`. The database server must offer TLS,
and for `tls-verify` its certificate must be signed by `DB_TLS_CA_FILE` and valid for `DBHOST`.

`.github/docker/docker-compose.db-tls.yml` sets this up: it creates the certificates, enables TLS on the database
server, and creates the `gorgone` database account with `REQUIRE SSL`, so a gorgone connecting in clear fails the
tests. The robot tests themselves use the `robottest` account (`DBUSER`), which never uses TLS:
```
DB_TLS_MODE=tls-verify GORGONE_IMAGE=docker.centreon.com/centreon/gorgone-testing-alma9:develop \
FEATURE=gorgone/tests/robot/tests/core/push.robot \
docker compose -f .github/docker/docker-compose.yml -f .github/docker/docker-compose.db-tls.yml up --exit-code-from gorgone
docker compose -f .github/docker/docker-compose.yml -f .github/docker/docker-compose.db-tls.yml down -v
```
On Debian, `tls-verify` needs DBD::mysql 4.055 or later.

### Filter tests by tags

You can use tag to run only some test with, for exemple running only the test that are considered to long to be executed on each PR :  `--include long_tests`
Or to filter them instead : `--exclude long_tests`.


### Restart the host

After a reboot, you don't have to redo everything before running tests again : 
```
docker start mariadb
docker start gorgone-bookworm
docker exec -it gorgone-bookworm bash
```

### debug

No magic here, but you want at least to install the following binary to look at the file and see gorgone status : 
```
apt install -y vim nano htop top strace
```

#### debug installation

Be careful that gorgone don't stop if a module failed to start, it will only put a message in the logs.
You should check both the central and the poller log to check if a module failed to start

Maybe you installed an old version of centreon-gorgone which don't have all the dependency, for exemple rrd and Mojo-ioloop-signal :
```
apt install -y librrds-perl libmojo-ioloop-signal-perl centreon-perl-libs-common
```

For centreon-perl-libs-common, it is not present in 24.10 repository. on alma use any newer repo (like 25.03). 
For debian if you can't get the package you could copy the files yourself in the docker container :
```bash
mkdir -p /usr/share/perl5/centreon/ && cp -r /centreon-collect/perl-libs/lib/centreon/common /usr/share/perl5/centreon/
```

#### perl Debug

You can use perl debug mechanism on gorgone to add breakpoint or to see the code coverage : 
```bash
apt install -y cpanminus libdevel-cover-perl
cpanm Devel::Camelcadedb
```

To see the code coverage, run your robot test with this variable environment : 
`PERL5OPT=-MDevel::Cover`

To use Intellij debugger, you can use this in your docker container to make the container listen on port 7765. 
Then use your ide to connect to the ip 127.0.0.1:7765 :

```bash
GORGONENAME='push_zmq_gorgone_central' ; PERL5_DEBUG_HOST=0.0.0.0 PERL5_DEBUG_PORT=7765 PERL5_DEBUG_ROLE=server perl -d:Camelcadedb /centreon-collect/gorgone/gorgoned --config="/etc/centreon-gorgone/$GORGONENAME/includer.yaml" --severity='debug'
```

You should probably run another gorgone without the debugger to act as a poller (or central if you want to debug the poller).
Configuration is generated by robot tests.