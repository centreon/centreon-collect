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
    UPDATE_CA_WITH_FINGER_PRINT{"download ca"}
    CAN_WRITE_CA{"CMA is allowed to persist CA"}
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
    CLIENT_CONNECT_TLS -->|Fail| CLIENT_CONNECT_TLS_SKIP_VERIFY_CA
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA -->|Success| FINGER_PRINT_CONFIGURED
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST -->|Success| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_SUCCESS
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA -->|Success| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_SUCCESS
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA -->|Failure| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_FAILURE
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_SUCCESS --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_CA_SUCCESS --> CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST_CA_SUCCESS --> CLIENT_EXCHANGE_GRPC
    FINGER_PRINT_CONFIGURED -->|Yes| CAN_WRITE_CA
    CAN_WRITE_CA -->|No| FINGER_PRINT_NOT_WRITABLE
    CAN_WRITE_CA -->|Yes| UPDATE_CA_WITH_FINGER_PRINT
    UPDATE_CA_WITH_FINGER_PRINT -->|Finger print does nto match| FAIL_TO_CHECK_NEW_CA_WITH_FINGER_PRINT
    UPDATE_CA_WITH_FINGER_PRINT -->|New CA OK| CLIENT_CONNECT_TLS_NEW_CA
    FINGER_PRINT_CONFIGURED -->|No| CLIENT_CONNECT_TLS_SKIP_VERIFY_CA_SUCCESS
    CLIENT_CONNECT_TLS_NEW_CA -->|Success| CLIENT_EXCHANGE_GRPC
    CLIENT_CONNECT_TLS_NEW_CA -->|Fail| CLIENT_CONNECT_TLS_SKIP_VERIFY_HOST
    SERVER_TLS_ACTIVATED -->|Yes| START_TLS_SERVER
    SERVER_TLS_ACTIVATED -->|No| WAIT_INCOMMING_CONNECTION
    START_TLS_SERVER -->|Failure| TLS_SERVER_FAILURE
    START_TLS_SERVER -->|Success| WAIT_INCOMMING_CONNECTION
    WAIT_INCOMMING_CONNECTION -->|No connection after 60s| NOTHING_CONNECT_TO_CMA
    WAIT_INCOMMING_CONNECTION -->|connection accepted| CLIENT_EXCHANGE_GRPC

```
