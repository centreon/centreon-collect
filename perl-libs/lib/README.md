# centreon-perl-libs / centreon-perl-libs-common

This directory contains the common Perl libraries used by Centreon.

## centreon-perl-libs-common

This package contain libraries located in centreon::common namespace.
they are generic library used by multiples centreon modules.

### Database connection

The Perl tools connect to the Centreon databases with the same configuration as Gorgone: the file
`/etc/centreon/config.d/10-database.yaml`, written by the Centreon installation wizard.

```yaml
database:
  db_configuration:
    dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/etc/ssl/certs/ca.pem;mysql_ssl_verify_server_cert=1"
    username: "centreon"
    password: "secret"
  db_realtime:
    dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon_storage;..."
    username: "centreon"
    password: "secret"
```

- `centreon::common::dbconfig` reads this file. A value can be a path of a secret stored in the vault
  (`secret::hashicorp_vault::...`), as in Gorgone.
- `centreon::common::db` connects with the DSN (`dsn` option). The `mysql_ssl*` options of the DSN
  are the ones of Gorgone, with the same three modes whatever the operating system: no TLS, TLS without
  verification of the server certificate (`mysql_ssl=1`), TLS with verification (`mysql_ssl=1`,
  `mysql_ssl_ca_file` and `mysql_ssl_verify_server_cert=1`). `centreon::common::mysqltls` makes them
  behave the same on every system: see `gorgone/docs/configuration.md`.
- The tools that read their configuration with `centreon::script` use it through `db_options()`.
- Where `10-database.yaml` does not exist, the tools keep using the legacy configuration file,
  `/etc/centreon/conf.pm` (`centreon_db`, `centstorage_db`, `db_host`, `db_port`, `db_user`, `db_passwd`).
  If it exists but cannot be read or is not valid, the tools stop: they never fall back to `conf.pm`.
- The file is owned by the web server user and readable by its group, to which the `centreon`,
  `centreon-gorgone` and `centreon-broker` users belong.

### tests

to execute the test, see t/ directory in the package.
First install the dependency : 
```bash
# distro package to install :  
openssl-dev
# cpan package to install :
Test2::V0 Test2::Plugin::NoWarnings Crypt::OpenSSL::AES
```

run the following command passing the path to t/ folder as argument :
```bash
prove -r t/
```


## centreon-perl-libs

This package contain libraries associated to specific binary, they are located in centreon::[area] namespace.

for exemple the package centreon-trap contain a binary calling centreon::trap namespace which contain all the logic.


