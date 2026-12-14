# Configuration

| Directive     | Description                                                             |
| :------------ | :---------------------------------------------------------------------- |
| name          | Name of the configuration                                               |
| description   | Short string to decribe the configuration                               |
| configuration | First configuration entry point                                         |
| centreon      | Entry point to set Centreon configuration                               |
| database      | Entry point to set Centreon databases data source names and credentials |
| gorgonecore   | Entry point to set Gorgone main configuration                           |
| modules       | Table to load and configuration Gorgone modules                         |

## *database*

Usefull in a Centreon Central installation to access Centreon databases.

| Directive | Description                      |
| :-------- | :------------------------------- |
| dsn       | Data source name of the database |
| username  | Username to access the database  |
| password  | Username's password              |

#### Example

```yaml
configuration:
  centreon:
    database:
      db_configuration:
        dsn: "mysql:host=localhost;dbname=centreon"
        username: centreon
        password: centreon
      db_realtime:
        dsn: "mysql:host=localhost;dbname=centreon_storage"
        username: centreon
        password: centreon
```

To use a TLS connection to Centreon databases, the following options can be added to the DSN:

| Options                      | Description                                                      |
| :--------------------------- | :--------------------------------------------------------------- |
| mysql_ssl                    | Must be set to 1 to enable TLS                                   |
| mysql_ssl_optional           | Set to 1, with `mysql_ssl=1`, to use TLS only if the server offers it, and a clear connection otherwise. Has no effect without `mysql_ssl=1` |
| mysql_ssl_ca_file            | Path to the Certificate Authority (CA) file                      |
| mysql_ssl_ca_path            | Path to a directory of CA certificates                           |
| mysql_ssl_verify_server_cert | Set to 1 to also check that the server certificate matches the host, requires `mysql_ssl_ca_file` or `mysql_ssl_ca_path` |
| mysql_ssl_client_cert        | Path to the client certificate                                   |
| mysql_ssl_client_key         | Path to the client's private key                                 |

`mysql_ssl_verify_server_cert=1` requires `mysql_ssl_ca_file` or `mysql_ssl_ca_path`: the CA certificates of the
operating system are not used by default. To use them, give the system CA bundle in `mysql_ssl_ca_file`, or the
system CA directory in `mysql_ssl_ca_path`:

| Operating system  | `mysql_ssl_ca_file`                  | `mysql_ssl_ca_path`                              |
| :---------------- | :----------------------------------- | :----------------------------------------------- |
| Debian            | `/etc/ssl/certs/ca-certificates.crt` | `/etc/ssl/certs`                                 |
| AlmaLinux, RHEL   | `/etc/pki/tls/certs/ca-bundle.crt`   | `/etc/pki/ca-trust/extracted/pem/directory-hash` |

Four connection modes are available on all supported operating systems:

| Mode                     | DSN options                                                        | Behavior |
| :----------------------- | :----------------------------------------------------------------- | :------- |
| No TLS                   | none                                                               | Clear connection, even if the server offers TLS |
| TLS if available         | `mysql_ssl=1;mysql_ssl_optional=1`                                 | Encrypted connection if the server offers TLS, clear connection otherwise. The server certificate is not verified |
| TLS without verification | `mysql_ssl=1`                                                      | Encrypted connection, the server certificate is not verified |
| TLS with verification    | `mysql_ssl=1;mysql_ssl_ca_file=...;mysql_ssl_verify_server_cert=1` | Encrypted connection, the server certificate must be signed by the CA and match the host |

With `mysql_ssl=1` and without `mysql_ssl_optional=1`, the connection is refused if the database server does not offer
TLS, before any credential is sent. With `mysql_ssl_optional=1`, it is made in clear in that case, credentials
included.

TLS without verification only protects against passive listening: anyone able to intercept the connection can
present their own certificate. Use it only when the certificate cannot be verified.

On Debian (DBD::mysql built against MariaDB Connector/C), in this mode, for a TCP connection:

- before each connection, gorgone reads the fingerprint of the server certificate and pins it for the connection
  (MariaDB Connector/C `tls-fp` option). Each connection therefore counts one more `Aborted_connects` on the
  database server;
- `mysql_read_default_file` cannot be used;
- `mysql_ssl_ca_file` is not used without `mysql_ssl_verify_server_cert=1`. On EL, DBD::mysql is built against
  libmysqlclient, which enforces TLS by itself, and checks the certificate against `mysql_ssl_ca_file` when it is set.

On Debian, TLS with verification requires DBD::mysql 4.055 or later, provided by the Centreon repository:
DBD::mysql 4.053 (Debian 13) fails with `SSL connection error: Enforcing SSL encryption is not supported`
(Debian bug #1032074).

#### Example

```yaml
configuration:
  centreon:
    database:
      db_configuration:
        dsn: "mysql:host=db.example.com;port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/etc/centreon/ca.pem;mysql_ssl_verify_server_cert=1"
        username: centreon
        password: centreon
      db_realtime:
        dsn: "mysql:host=db.example.com;port=3306;dbname=centreon_storage;mysql_ssl=1;mysql_ssl_ca_file=/etc/centreon/ca.pem;mysql_ssl_verify_server_cert=1"
        username: centreon
        password: centreon
```

#### Connection flow

Functions of `gorgone::class::db` and `centreon::common::mysqltls` used to connect to the database:

- [connection without TLS](database_connection_no_tls.md)
- [connection with TLS without certificate verification](database_connection_tls_no_verify.md)
- [connection with TLS and certificate verification](database_connection_tls_verify.md)

## *gorgonecore*

| Directive             | Description                                                             | Default value                                  |
| :-------------------- | :---------------------------------------------------------------------- | :--------------------------------------------- |
| internal_com_type     | Type of the internal ZMQ socket                                         | `ipc`                                          |
| internal_com_path     | Path to the internal ZMQ socket                                         | `/tmp/gorgone/routing.ipc`                     |
| internal_com_crypt    | Crypt internal communication                                            | `true`                                         |
| internal_com_cipher   | Internal communication cipher                                           | `AES`                                          |
| internal_com_padding  | Internal communication padding                                          | `1` (mean: PKCS5)                              |
| internal_com_keysize  | Internal communication key size                                         | `32` (bytes)                                   |
| internal_com_rotation | Internal communication time before key rotation                         | `1440` (minutes)                               |
| external_com_type     | Type of the external ZMQ socket                                         | `tcp`                                          |
| external_com_path     | Path to the external ZMQ socket                                         | `*:5555`                                       |
| external_com_cipher   | Cipher used for encryption                                              | `AES`                                          |
| external_com_keysize  | Size in bytes of the symmetric encryption key                           | `32`                                           |
| external_com_padding  | External communication padding                                          | `1` (mean: PKCS5)                              |
| external_com_rotation | External communication time before key rotation                         | `1440` (minutes)                               |
| timeout               | Time in seconds before killing child processes when stopping Gorgone    | `50`                                           |
| gorgone_db_type       | Type of the Gorgone database                                            | `SQLite`                                       |
| gorgone_db_name       | Path and name of the database                                           | `dbname=/var/lib/centreon-gorgone/history.sdb` |
| gorgone_db_host       | Hostname/IP address of the server hosting the database                  |                                                |
| gorgone_db_port       | Port of the database listener                                           |                                                |
| gorgone_db_user       | Username to access the database                                         |                                                |
| gorgone_db_password   | Username's password                                                     |                                                |
| hostname              | Hostname of the server running Gorgone                                  | Result of *hostname* system function.          |
| id                    | Identifier of server running Gorgone                                    | None. Must be unique over all Gorgone daemons. |
| privkey               | Path to the Gorgone core private key                                    | `keys/rsakey.priv.pem`                         |
| pubkey                | Path to the Gorgone core public key                                     | `keys/rsakey.pub.pem`                          |
| fingerprint_mode      | Validation mode of zmq nodes to connect (can be: always, first, strict) | `first`                                        |
| fingerprint_mgr       | Hash of the definition class to store fingerprints                      |                                                |
| authorized_clients    | Table of string-formated JWK thumbprints of clients public key          |                                                |
| proxy_name            | Name of the proxy module definition                                     | `proxy` (loaded internally)                    |

### Note on id and uid

initially, poller where identified by their id (an auto-incremented integer in the centreon.nagios_server.id database column). This is still supported, but the preferred method is to use the `uid` column (a unique 64 bit integer) for identification. The `uid` is more robust and avoids issues with id collisions or changes.

Both `id` and `uid` are supported in the gorgonecore->id configuration directive. 

the nodes modules, when reading the Centreon database, will send both id and uid information to other modules. in each module, both id and uid can be used to identify a node (for exemple in the rest api, both id and uid can be used interchangeably). 

The `uid` is preferred, but the `id` is still supported for backward compatibility.

#### Example

```yaml
configuration:
  gorgone:
    gorgonecore:
      internal_com_type: ipc
      internal_com_path: /tmp/gorgone/routing.ipc
      external_com_type: tcp
      external_com_path: "*:5555"
      timeout: 50
      gorgone_db_type: SQLite
      gorgone_db_name: dbname=/var/lib/centreon-gorgone/history.sdb
      gorgone_db_host:
      gorgone_db_port:
      gorgone_db_user:
      gorgone_db_password:
      hostname:
      id:
      privkey: keys/central/privkey.pem
      cipher: "Cipher::AES"
      keysize: 32
      vector: 0123456789012345
      fingerprint_mode: first
      fingerprint_mgr:
        package: gorgone::class::fingerprint::backend::sql
      authorized_clients:
        - key: pnI6EWkiTbazjikJXRkLmjml5wvVECYtQduJUjS4QK4
      proxy_name: proxy
```

## *centreon vault*

Centreon Vault is a tool that secures the passwords present in the Centreon configuration.\

It stores passwords in a vault and retrieves them when needed by each component.\

Gorgone allows you to use a vault to store any string in the configuration. It cannot store an array or a hash.


To use Vault, read the official documentation to set up Vault and the configuration file in `/var/lib/centreon/vault/vault.json`\

Then replace any password present in the Gorgone configuration with a Vault string. See the official format here : 


https://github.com/centreon/centreon-collect/blob/develop/perl-libs/lib/centreon/common/centreonvault.pm#L391

## *modules*

See the *configuration* titles of the modules documentations listed [here](../docs/modules.md).

## environment variables

Gorgone can be configured with environment variables. This is useful when using Gorgone in a containerized environment, for example.

The order of precedence for configuration values is the following (from lowest to highest) : default values, configuration files, long environment variables, short environment variables, command line arguments.
Each higer level of precedence will override the previous one.

2 type of variables are supported. The command line arguments can be set with this format : 
`GORGONE_CONFIG`, `GORGONE_VAULT_FILE`, `GORGONE_LOG_FILE`, `GORGONE_LOG_LEVEL`. See `gorgone --help` for an updated list of supported arguments.

the configuration files variables can be set with the format `GORGONE__GORGONE__MODULES__PULLWSS__ADDRESS=1.1.1.1` to set the address directive of the pullwss module for exemple. The format is `GORGONE__` followed by the path to the directive in the configuration file, with each level separated by 2 underscore `__`. for a complete list of available directives, see individual module documentation.

you can use environment variable for the database configuration too : `GORGONE__CENTREON__DATABASE__DB_CONFIGURATION__USERNAME='centreon'`

some configuration can be made with shorter variable name : 

| short name        | full name                                   |
|:------------------|:--------------------------------------------|
| GORGONE_UID       | GORGONE__GORGONE__GORGONE_CORE__ID          |
| GORGONE_TOKEN     | GORGONE__GORGONE__MODULES__PULLWSS__TOKEN   | 
| CENTRAL_HOST      | GORGONE__GORGONE__MODULES__PULLWSS__ADDRESS | 
| CENTRAL_PORT      | GORGONE__GORGONE__MODULES__PULLWSS__PORT    |

