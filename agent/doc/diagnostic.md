# Ajout d'un mode diagnostic à cma (argument --diagnostic)

```mermaid
flowchart TB
    START(["CMA is not working as expected"])
    D1{"config parse"}
    BAD_CONFIG["display error"]
    CUSTOM_CMD_READABLE{"custom script configured and readable"}
    CUSTOM_CMD_NOT_READABLE["display custom script error"]
    LOG_TO_FILE{"log to a file"}
    CAN_CMA_WRITE_LOG_FILE{"CMA can write to log file"}
    CMA_LOG_NOT_WRITABLE["display cma log file is not writable by cma"]
    IS_REVERSE{"reverse connection"}
    TOKEN_VALIDITY{"Is token expired"}
    INVALID_TOKEN["display expired token"]
    TRY_LISTEN{"Can Listen on Port and interface"}
    CANT_LISTEN["Something lese is listening or interface is not available, stop cma and redo the test"]
    TRY_CONNECT{try to connect}
    CONNECT_TIMEOUT["display firewall event and suggest to check with telnet"]
    CONNECT_REFUSED["display nothing is listening at this address/port"]
    CLIENT_TLS_ACTIVATED{"client tls activated"}
    SERVER_TLS_ACTIVATED{"server tls activated"}
    IS_TLS_SERVER1{"Is tls activated on server"}
    IS_TLS_SERVER2{"Is tls activated on server"}
    TLS_ACTIVATED_ON_SERVER["tls activated on server => activate it in cma"]
    CLIENT_EXCHANGE_GRPC{"try grpc exchange"}
    RECEIVE_CONF{"Configuration received"}
    EMPTY_CONF["Display connection established, but host not configured in centreon"]
    TLS_NO_ACTIVATED_ON_SERVER["tls disabled on server => activate it on Engine"]
    FINGER_PRINT_CONFIGURED{"Is Finger print configured"}
    FINGER_PRINT_NOT_WRITABLE["display ca can not be written to disk"]
    UPDATE_CA_WITH_FINGER_PRINT{"download ca and keep it in memory"}
    CAN_WRITE_CA{"CMA is allowed to persist CA (checked, nothing is written)"}
    GRPC_EXCHANGE_FAILURE["display can't exchange with engine => check who is listening on server"]
    CLIENT_CONNECT_TLS{"try to connect with tls"}
    CLIENT_CONNECT_TLS_NEW_CA{"try to connect with tls with new ca"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST{"try to connect with tls without verify host"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA{"try to connect with tls without verify ca"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA{"try to connect with tls without verify ca nor host"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_SUCCESS["display endpoint is not in server certificate"]
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA_SUCCESS["display server certificate is not certified by ca"]
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_SUCCESS["display server certificate is not certified by ca and endpoint is not in server certificate"]
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_FAILURE["can not connect to server even with skipping verifying server certificate"]
    USE_CA_NAME1{"encryption insecure and ca_name set"}
    USE_CA_NAME2{"encryption insecure and ca_name set"}
    USE_CA_NAME3{"encryption insecure and ca_name set"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME{"try to connect with tls without verify name"}
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME_CA{"try to connect with tls without verify ca nor name"}
    CA_NAME_NOT_IN_CERTIFICATE["display ca_name is not in server certificate => set ca_name to a name of the certificate"]
    CA_NAME_NOT_CHECKED["display server certificate is not certified by ca, ca_name can only be checked with the right ca"]
    NOT_CERTIFIED_BY_NEW_CA["display server certificate is not certified by the downloaded ca"]
    FAIL_TO_CHECK_NEW_CA_WITH_FINGER_PRINT["display downloaded ca does not match fingerprint => check finger print"]
    START_TLS_SERVER{"Start tls server"}
    TLS_SERVER_FAILURE["display fail to start tls server => check certificatet"]
    WAIT_INCOMMING_CONNECTION{"Wait incomming connection"}
    NOTHING_CONNECT_TO_CMA["display nothing had tried to connect to cma => check engine configuration"]

    START --> D1
    D1 -->|pas correct| BAD_CONFIG
    D1 -->|correct| CUSTOM_CMD_READABLE
    CUSTOM_CMD_READABLE -->|Yes or not configured| LOG_TO_FILE
    CUSTOM_CMD_READABLE -->|No| CUSTOM_CMD_NOT_READABLE
    LOG_TO_FILE -->|Yes| CAN_CMA_WRITE_LOG_FILE
    LOG_TO_FILE -->|No| TOKEN_VALIDITY
    CAN_CMA_WRITE_LOG_FILE -->|No| CMA_LOG_NOT_WRITABLE
    CAN_CMA_WRITE_LOG_FILE -->|Yes| TOKEN_VALIDITY
    TOKEN_VALIDITY -->|No| IS_REVERSE
    TOKEN_VALIDITY -->|Yes| INVALID_TOKEN
    IS_REVERSE -->|Yes| TRY_LISTEN
    IS_REVERSE -->|No| TRY_CONNECT

    TRY_LISTEN -->|No| CANT_LISTEN
    TRY_LISTEN -->|Yes| SERVER_TLS_ACTIVATED
    TRY_CONNECT -->|time out| CONNECT_TIMEOUT
    TRY_CONNECT -->|refused| CONNECT_REFUSED
    TRY_CONNECT -->|success| CLIENT_TLS_ACTIVATED
    CLIENT_TLS_ACTIVATED -->|No| IS_TLS_SERVER1
    IS_TLS_SERVER1 -->|Yes| TLS_ACTIVATED_ON_SERVER
    IS_TLS_SERVER1 -->|No| CLIENT_EXCHANGE_GRPC
    CLIENT_EXCHANGE_GRPC -->|Success| RECEIVE_CONF
    CLIENT_EXCHANGE_GRPC -->|Failure| GRPC_EXCHANGE_FAILURE
    RECEIVE_CONF -->|Empty| EMPTY_CONF
    RECEIVE_CONF -->|Conf received| SUCCESS
    CLIENT_TLS_ACTIVATED -->|Yes| IS_TLS_SERVER2
    IS_TLS_SERVER2 -->|No| TLS_NO_ACTIVATED_ON_SERVER
    IS_TLS_SERVER2 -->|Yes| CLIENT_CONNECT_TLS
    CLIENT_CONNECT_TLS -->|Success| CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS -->|Fail| USE_CA_NAME1
    USE_CA_NAME1 -->|No| CLIENT_CONNECT_TLS_SKIP_VERIFY_CA
    USE_CA_NAME1 -->|Yes| CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME -->|Success| CA_NAME_NOT_IN_CERTIFICATE
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME_CA
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME_CA -->|Success| FINGER_PRINT_CONFIGURED
    CLIENT_CONNECT_TLS_SKIP_VERIFY_NAME_CA -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_FAILURE
    CA_NAME_NOT_IN_CERTIFICATE --> CLIENT_EXCHANGE_GRPC
    CA_NAME_NOT_CHECKED --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA -->|Success| FINGER_PRINT_CONFIGURED
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST -->|Success| USE_CA_NAME2
    USE_CA_NAME2 -->|No| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_SUCCESS
    USE_CA_NAME2 -->|Yes| CA_NAME_NOT_IN_CERTIFICATE
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA -->|Success| USE_CA_NAME3
    USE_CA_NAME3 -->|No| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_SUCCESS
    USE_CA_NAME3 -->|Yes| NOT_CERTIFIED_BY_NEW_CA
    NOT_CERTIFIED_BY_NEW_CA --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_FAILURE
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_SUCCESS --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA_SUCCESS --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_SUCCESS --> CLIENT_EXCHANGE_GRPC
    FINGER_PRINT_CONFIGURED -->|Yes| CAN_WRITE_CA
    CAN_WRITE_CA -->|No| FINGER_PRINT_NOT_WRITABLE
    CAN_WRITE_CA -->|Yes| UPDATE_CA_WITH_FINGER_PRINT
    UPDATE_CA_WITH_FINGER_PRINT -->|Finger print does nto match| FAIL_TO_CHECK_NEW_CA_WITH_FINGER_PRINT
    UPDATE_CA_WITH_FINGER_PRINT -->|New CA OK| CLIENT_CONNECT_TLS_NEW_CA
    FINGER_PRINT_CONFIGURED -->|No, ca_name not used| CLIENT_CONNECT_TLS_SKIP_VERIFY_CA_SUCCESS
    FINGER_PRINT_CONFIGURED -->|No, ca_name used| CA_NAME_NOT_CHECKED
    CLIENT_CONNECT_TLS_NEW_CA -->|Success| CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_NEW_CA -->|Fail| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST
    SERVER_TLS_ACTIVATED -->|Yes| START_TLS_SERVER
    SERVER_TLS_ACTIVATED -->|No| WAIT_INCOMMING_CONNECTION
    START_TLS_SERVER -->|Failure| TLS_SERVER_FAILURE
    START_TLS_SERVER -->|Success| WAIT_INCOMMING_CONNECTION
    WAIT_INCOMMING_CONNECTION -->|No connection after 60s| NOTHING_CONNECT_TO_CMA
    WAIT_INCOMMING_CONNECTION -->|connection accepted| CLIENT_EXCHANGE_GRPC

```

## TLS probes

Each probe opens the connection (TCP and TLS handshake) without any RPC: no
token is sent. The gRPC exchange that follows a relaxed probe sends the token
to a server that is not verified, and the report warns about it.

| Probe | Security mode (`common::grpc::grpc_config`) | CA chain | Expected name in the server certificate |
|---|---|---|---|
| try to connect with tls | configured mode (`full` or `insecure`) | verified | endpoint host, or `ca_name` in `insecure` mode |
| without verify ca | `TLS_SKIP_VERIFY_CA` | not verified | endpoint host |
| without verify host / name | `TLS_SKIP_VERIFY_HOST` | verified | not checked |
| without verify ca nor host / name | `TLS_SKIP_VERIFY_CA_AND_HOST` | not verified | not checked |

In `insecure` mode with `ca_name` set, `ca_name` is the expected name, so the
`TLS_SKIP_VERIFY_CA` probe, which checks the endpoint host, is not used: the
CA is tested first with `TLS_SKIP_VERIFY_HOST`. When the CA is wrong and no
fingerprint is configured, `ca_name` can't be checked.

The CA downloaded with the fingerprint is checked like the CA bootstrap does,
and kept in memory: the diagnostic writes nothing.

## Empty configuration in reverse mode

Engine may send a first configuration before it receives the name of the host
(when it starts, for instance): this configuration contains no check. In
reverse mode, the diagnostic waits up to 5s for a complete one before it
reports that the host is not configured.

## Rights on files

The diagnostic is run by root or an administrator, the service by another
account. Readable, writable and executable mean: for the account of the
service (`centreon-monitoring-agent` on Linux, the account of the service on
Windows, `LocalSystem` by default), computed from the permissions of the files
(Linux: owner, group, mode bits and the directories above; Windows: access
control lists with the groups of the account), never by opening them.
