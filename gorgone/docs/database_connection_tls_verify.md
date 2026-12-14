# Database connection with TLS and certificate verification

Functions of `gorgone::class::db` and `centreon::common::mysqltls` used to connect to the database when the DSN has
`mysql_ssl=1;mysql_ssl_ca_file=...;mysql_ssl_verify_server_cert=1`.
The DSN is not changed by gorgone: DBD::mysql and the client library verify the certificate.

See [configuration](configuration.md#database) for the DSN options.

```mermaid
flowchart TD
    A["query() / do()"] -->|"no connection yet"| B["connect()"]
    B --> D["tls_dsn(dsn)"]
    D --> E["parse_dsn()"]
    E --> F{"mysql_ssl=1 and<br/>mysql_ssl_verify_server_cert=1?"}
    F -->|yes| G["returns the DSN unchanged<br/>no fingerprint probe"]
    G --> H["DBI->connect('DBI:' . dsn, user, password, ...)"]
    H --> I["DBD::mysql<br/>Debian 13: 4.055 (Centreon repository)<br/>Alma 9: 4.053 / Alma 10: 5.007"]
    I --> J["client library<br/>MariaDB Connector/C: verify_server_cert<br/>libmysqlclient: ssl-mode VERIFY_IDENTITY"]
    J --> T1{"server offers TLS<br/>(CLIENT_SSL)?"}
    T1 -->|no| X1["refused, no credential sent"]
    T1 -->|yes| T2["SSLRequest and TLS handshake"]
    T2 --> T3{"certificate signed by mysql_ssl_ca_file<br/>and matching the host?"}
    T3 -->|no| X2["refused before authentication"]
    T3 -->|yes| T4["authentication inside TLS"]
    T4 --> OK["status 0"]
    X1 --> R["log the error, set lastError<br/>retry if force is set, else status -1"]
    X2 --> R
    R -.->|"force"| B
```
