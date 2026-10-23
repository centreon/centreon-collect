# Gorgone database TLS end to end test (MON-211445)

Gorgone runs from the source code mounted in a gorgone testing image (the Perl drivers of one OS) and connects
to a MariaDB or MySQL server with TLS. The `nodes` module reads the `centreon` database as soon as it starts.

| File                     | Role                                                                             |
| :----------------------- | :------------------------------------------------------------------------------- |
| `docker-compose.yml`     | `db` (MariaDB or MySQL with TLS) and `gorgone` (testing image, code mounted)     |
| `gen-certs.sh`           | test CA, server certificate for `db`/`mariadb`, and an unrelated `wrong-ca.pem` |
| `db-init/01-centreon.sh` | minimal `centreon` database and `centreon` user (`REQUIRE SSL` when TLS is ON)  |
| `gorgone-entrypoint.sh`  | writes the gorgone configuration with `GORGONE_DSN` and starts gorgoned         |
| `check-tls.sh`           | TLS cipher of the `centreon` sessions, read on the server side                  |
| `run-scenarios.sh`       | runs every DSN in the 3 database modes (ON, OFF, NOTLS) and reports the results |

Variables:

| Variable          | Default                                                            | Description                                         |
| :---------------- | :----------------------------------------------------------------- | :-------------------------------------------------- |
| `DB_IMAGE`        | `mariadb:11.8`                                                     | `mariadb:10.11`, `mariadb:11.8`, `mysql:8.0`, `mysql:8.4` |
| `DB_TLS_REQUIRED` | `ON`                                                               | `ON`: `require_secure_transport` + `REQUIRE SSL`    |
| `DB_EXTRA_ARGS`   | empty                                                              | extra server options, e.g. no TLS at all: `--ssl=OFF` (MariaDB), `--tls-version=` (MySQL) |
| `GORGONE_IMAGE`   | `docker.centreon.com/centreon/gorgone-testing-trixie:develop`      | OS of gorgone: `gorgone-testing-{trixie,alma9,alma10}` |
| `GORGONE_DSN`     | `mysql:` DSN with TLS and CA verification                          | DSN used by gorgone                                 |
| `GORGONE_SRC`     | `../../..` (the `gorgone` directory of this repository)            | gorgone source code to test                         |

All commands are run from this directory.

## Run every scenario

```shell
./gen-certs.sh                 # once
./run-scenarios.sh             # modes ON, OFF and NOTLS (or ./run-scenarios.sh ON|OFF|NOTLS)

# another OS and/or database server
GORGONE_IMAGE=docker.centreon.com/centreon/gorgone-testing-alma9:develop DB_IMAGE=mysql:8.4 ./run-scenarios.sh
```

The `expected` column is the behaviour with the fix and the drivers of the OS (DBD::mysql is built against
MariaDB Connector/C on Debian, against libmysqlclient on Alma Linux). The `detail` column gives the error or the
TLS cipher seen by the server. Scenarios using a driver missing from the gorgone image are reported as `SKIP`.

To compare with the code before the fix:

```shell
mkdir -p /tmp/gorgone-develop
git -C ../../.. archive origin/develop -- gorgoned gorgone | tar -x -C /tmp/gorgone-develop
GORGONE_SRC=/tmp/gorgone-develop ./run-scenarios.sh
```

## Manual run

```shell
# clean environment (the database is only initialised on the first start)
docker compose down -v

# MySQL 8.4 with TLS required
export DB_IMAGE=mysql:8.4 DB_TLS_REQUIRED=ON
docker compose up -d --wait db

# gorgone on Alma Linux 9 with a TLS DSN (keep the same DB_* variables, or the database is recreated)
GORGONE_IMAGE=docker.centreon.com/centreon/gorgone-testing-alma9:develop \
GORGONE_DSN='mysql:host=db;port=3306;database=centreon;mysql_ssl=1;mysql_ssl_ca_file=/certs/ca.pem;mysql_ssl_verify_server_cert=1' \
    docker compose up -d --no-deps --force-recreate gorgone
docker compose logs -f gorgone     # "[nodes] retrieved 1 nodes from DB" = connected
./check-tls.sh                     # cipher of the gorgone session, "(clear)" = no TLS

# same database, gorgone on Debian 13 (DBD::mysql 4.053: "Enforcing SSL encryption is not supported")
GORGONE_IMAGE=docker.centreon.com/centreon/gorgone-testing-trixie:develop \
    docker compose up -d --no-deps --force-recreate gorgone

# database without TLS at all: always restart from a clean database
docker compose down -v
DB_TLS_REQUIRED=OFF DB_EXTRA_ARGS='--tls-version=' docker compose up -d --wait db

# stop and remove everything
docker compose down -v
```
