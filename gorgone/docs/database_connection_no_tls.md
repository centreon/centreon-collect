# Database connection without TLS

Functions of `gorgone::class::db` and `centreon::common::mysqltls` used to connect to the database when the DSN has no `mysql_ssl` option.
`connect()` is called by `query()` and `do()` when there is no connection yet.

See [configuration](configuration.md#database) for the DSN options.

```mermaid
flowchart TD
    A["query() / do()"] -->|"no connection yet"| B["connect()"]
    B --> C{"dsn set?"}
    C -->|"no: legacy db/host/port"| L["DBI->connect('DBI:mysql:db:host:port')"]
    C -->|yes| D["tls_dsn(dsn)"]
    D --> E["parse_dsn()"]
    E --> F{"mysql_ssl set?"}
    F -->|"no"| G["returns the DSN unchanged"]
    G --> H["DBI->connect('DBI:' . dsn, user, password, ...)"]
    L --> I
    H --> I["DBD::mysql<br/>MariaDB Connector/C (Debian) / libmysqlclient (EL)"]
    I --> J["clear TCP or Unix socket connection<br/>handshake and authentication"]
    J --> K{"connected?"}
    K -->|yes| OK["status 0"]
    K -->|no| R["log the error, set lastError<br/>retry if force is set, else status -1"]
    R -.->|"force"| B
```
