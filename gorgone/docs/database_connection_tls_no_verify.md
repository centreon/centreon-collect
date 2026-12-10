# Database connection with TLS without certificate verification

Functions of `gorgone::class::db` and `gorgone::class::mysqltls` used to connect to the database when the DSN has
`mysql_ssl=1` without `mysql_ssl_verify_server_cert=1` and without `mysql_ssl_optional=1`.

The connection is encrypted but the server certificate is not verified, and it is refused if the database server does
not offer TLS. How this is obtained depends on the client library loaded by DBD::mysql:

- with MariaDB Connector/C (Debian) over TCP, gorgone reads the fingerprint of the server certificate first, without
  sending credentials, and pins it for the connection with the `tls-fp` option;
- with libmysqlclient (EL), or over a Unix socket, the library enforces TLS by itself and the DSN is not changed.

See [configuration](configuration.md#database) for the DSN options.

```mermaid
flowchart TD
    A["query() / do()"] -->|"no connection yet"| B["connect()"]
    B --> D["tls_dsn(dsn)"]
    D --> E["parse_mysql_dsn()"]
    E --> F{"mysql_ssl=1, without verify_server_cert<br/>and without mysql_ssl_optional?"}
    F -->|"no: other mode"| G0["returns the DSN unchanged<br/>see the other connection diagrams"]
    F -->|yes| LIB["mysql_client_library()<br/>DBI->install_driver, reads /proc/self/maps"]
    LIB --> L{"client library loaded<br/>by DBD::mysql"}
    L -->|"not found"| X0["error: cannot find the MySQL client library"]
    L -->|"libmysqlclient (EL)"| G1["returns the DSN unchanged"]
    L -->|"MariaDB Connector/C (Debian)"| H["parse_mysql_host()"]
    H --> HC{"host understood?"}
    HC -->|no| X4["error: cannot read the host of the DSN"]
    HC -->|yes| S{"Unix socket?<br/>no host, localhost or mysql_socket"}
    S -->|yes| G2["returns the DSN unchanged"]
    S -->|"no: TCP"| FP["get_server_fingerprint(host, port, timeout)"]
    FP --> P1["TCP connection, read the server handshake"]
    P1 --> P2{"server offers TLS?<br/>CLIENT_SSL capability"}
    P2 -->|no| X1["error: the server does not offer TLS<br/>no credential sent"]
    P2 -->|yes| P3["send SSLRequest, TLS handshake without verification,<br/>read the SHA-256 fingerprint<br/>no credential sent"]
    P3 --> O{"mysql_read_default_file or<br/>mysql_read_default_group in the DSN?"}
    O -->|yes| X2["error: cannot be used with this mode"]
    O -->|no| OF["write a temporary option file, mode 0600<br/>[gorgone] tls-fp=fingerprint"]
    OF --> DSN["rebuild the DSN without mysql_ssl*<br/>add mysql_read_default_file and mysql_read_default_group"]
    DSN --> C1["DBI->connect('DBI:' . dsn, user, password, ...)<br/>MariaDB Connector/C"]
    C1 --> M{"certificate fingerprint<br/>equals tls-fp?"}
    M -->|no| X3["refused before authentication"]
    M -->|yes| AUTH["authentication inside TLS"]
    G1 --> C2["DBI->connect('DBI:' . dsn, user, password, ...)<br/>libmysqlclient enforces TLS by itself"]
    G2 --> C3["DBI->connect('DBI:' . dsn, user, password, ...)<br/>DBD::mysql 4.055 enforces TLS by itself"]
    C2 --> T5{"server offers TLS?"}
    C3 --> T5
    T5 -->|no| X5["refused before authentication"]
    T5 -->|yes| AUTH
    AUTH --> OK["status 0"]
    X0 --> R["log the error, set lastError<br/>retry if force is set, else status -1"]
    X4 --> R
    X1 --> R
    X2 --> R
    X3 --> R
    X5 --> R
    R -.->|"force"| B
```
