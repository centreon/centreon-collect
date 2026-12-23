*** Settings ***
Documentation       Diagnostic mode of the centreon monitoring agent (centagent --diagnostic)

Library             DateTime
Library             String

Resource            ../resources/import.resource

Library             ../resources/Agent.py

Suite Setup         Ctn Create Diagnostic Certs And Init
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn Stop Processes
Test Teardown       Ctn Stop Engine Broker And Save Logs


*** Test Cases ***
BEOTEL_CMA_DIAG_DIRECT_TLS
    [Documentation]    Given Engine with a full TLS otel server and a trusted token
    ...    And an agent configured with the CA of Engine and this token
    ...    When the agent is run with --diagnostic
    ...    Then every step passes, the configuration of host_1 is received and the exit code is 0
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    ${token}    Ctn Create Jwt Token    ${3600}
    Ctn Config Engine And Broker For Diagnostic    ${token}
    Ctn Config Centreon Agent    ${None}    ${None}    /tmp/server_grpc.crt    ${token}
    Ctn Log Agent To Stdout
    Ctn Start Engine And Wait Tls Server

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    0    the diagnostic should pass
    Should Contain    ${result.stdout}    TLS connection established, the server certificate is verified
    ...    msg=the TLS connection should be verified
    Should Contain    ${result.stdout}    configuration received from Engine
    ...    msg=the configuration of host_1 should be received

BEOTEL_CMA_DIAG_DIRECT_REFUSED
    [Documentation]    Given no Engine running
    ...    And an agent configured in direct mode with TLS
    ...    When the agent is run with --diagnostic
    ...    Then the diagnostic reports that nothing listens on the endpoint and the exit code is 1
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    ${token}    Ctn Create Jwt Token    ${3600}
    Ctn Config Centreon Agent    ${None}    ${None}    /tmp/server_grpc.crt    ${token}
    Ctn Log Agent To Stdout

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    1    the diagnostic should fail
    Should Contain    ${result.stdout}    refused: nothing is listening at this address and port
    ...    msg=the connection should be refused

BEOTEL_CMA_DIAG_DIRECT_UNKNOWN_CA
    [Documentation]    Given Engine with a full TLS otel server
    ...    And an agent configured with a CA that did not sign the Engine certificate
    ...    When the agent is run with --diagnostic
    ...    Then the diagnostic reports that the server certificate is not certified by this CA,
    ...    still gets the configuration without verifying the CA, and the exit code is 1
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    ${token}    Ctn Create Jwt Token    ${3600}
    Ctn Config Engine And Broker For Diagnostic    ${token}
    Ctn Config Centreon Agent    ${None}    ${None}    /tmp/diagnostic_other_ca.crt    ${token}
    Ctn Log Agent To Stdout
    Ctn Start Engine And Wait Tls Server

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    1    the diagnostic should fail
    Should Contain    ${result.stdout}    the server certificate is not certified by /tmp/diagnostic_other_ca.crt
    ...    msg=the CA problem should be reported
    Should Contain    ${result.stdout}    configuration received from Engine
    ...    msg=the exchange should still be tried

BEOTEL_CMA_DIAG_DIRECT_FINGERPRINT
    [Documentation]    Given Engine with a full TLS otel server exposing its CA
    ...    And an agent configured with the fingerprint of this CA and no CA file
    ...    When the agent is run with --diagnostic
    ...    Then the CA is downloaded and matches the fingerprint, the TLS connection succeeds with it,
    ...    the agent configuration file is not modified and the exit code is 0
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    ${token}    Ctn Create Jwt Token    ${3600}
    Ctn Config Engine And Broker For Diagnostic    ${token}
    ${fingerprint}    Ctn Get Cert Fingerprint    /tmp/server_grpc.crt
    Ctn Config Centreon Agent    ${None}    ${None}    ${None}    ${token}    fingerprint=${fingerprint}
    Ctn Log Agent To Stdout
    # the diagnostic checks that the account of the agent service can save the CA path in this file
    Run Process    chmod    666    ${EtcRoot}/centreon-engine/centagent0.json
    ${conf_before}    Get File    ${EtcRoot}/centreon-engine/centagent0.json
    Ctn Start Engine And Wait Tls Server

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    0    the diagnostic should pass
    Should Contain    ${result.stdout}    the CA downloaded from Engine matches the fingerprint
    ...    msg=the CA should match the fingerprint
    Should Contain    ${result.stdout}    TLS connection established with the downloaded CA
    ...    msg=the TLS connection should use the downloaded CA
    ${conf_after}    Get File    ${EtcRoot}/centreon-engine/centagent0.json
    Should Be Equal    ${conf_before}    ${conf_after}    the diagnostic should not modify the configuration

BEOTEL_CMA_DIAG_EXPIRED_TOKEN
    [Documentation]    Given an agent configured with an expired token
    ...    When the agent is run with --diagnostic
    ...    Then the diagnostic reports the expired token and the exit code is 1
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    ${token}    Ctn Create Jwt Token    ${-3600}
    Ctn Config Centreon Agent    ${None}    ${None}    /tmp/server_grpc.crt    ${token}
    Ctn Log Agent To Stdout

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    1    the diagnostic should fail
    Should Contain    ${result.stdout}    the token of the agent expired    msg=the expired token should be reported

BEOTEL_CMA_DIAG_LOG_FILE_WRITABLE
    [Documentation]    Given an agent configured to log to a file
    ...    And a log directory where the account of the agent service can write
    ...    When the agent is run with --diagnostic
    ...    Then the diagnostic reports that the log file is writable, goes on with the next steps
    ...    and does not create the log file
    [Tags]    agent    MON-212982
    Ctn Skip On Wsl
    ${log_file}    Ctn Config Agent Log File In Directory    777

    # no Engine is running: the exit code is not the one of the log file step
    ${result}    Ctn Run Agent Diagnostic
    Should Contain    ${result.stdout}    log file ${log_file} is writable
    ...    msg=the log file should be reported as writable
    Should Contain    ${result.stdout}    the token of the agent is valid
    ...    msg=the diagnostic should go on after the log file step
    File Should Not Exist    ${log_file}    the diagnostic should not create the log file

BEOTEL_CMA_DIAG_LOG_FILE_NOT_WRITABLE
    [Documentation]    Given an agent configured to log to a file
    ...    And a log directory where only its owner, not the account of the agent service, can write
    ...    When the agent is run with --diagnostic
    ...    Then the diagnostic reports that the log file can't be written, stops there and the exit code is 1
    [Tags]    agent    MON-212982
    Ctn Skip On Wsl
    ${log_file}    Ctn Config Agent Log File In Directory    755

    ${result}    Ctn Run Agent Diagnostic
    Should Be Equal As Integers    ${result.rc}    1    the diagnostic should fail
    Should Contain    ${result.stdout}    the agent can't write its log file ${log_file}
    ...    msg=the log file should be reported as not writable
    Should Not Contain    ${result.stdout}    the token of the agent
    ...    msg=the diagnostic should stop at the log file step

BEOTEL_CMA_DIAG_REVERSE
    [Documentation]    Given an agent configured in reverse mode
    ...    And Engine configured to connect to this agent
    ...    When the agent is run with --diagnostic and Engine starts
    ...    Then Engine connects, the configuration of host_1 is received and the exit code is 0
    [Tags]    agent    engine    opentelemetry    MON-212982
    Ctn Skip On Wsl
    Ctn Config Engine    ${1}    ${2}    ${2}
    ${host_host_name}    Ctn Host Hostname
    ${config_content}    Catenate
    ...    {"max_length_grpc_log":0,"centreon_agent":{"export_period":5, "reverse_connections":[{"host": "${host_host_name}","port": 4320}]}}
    Ctn Add Otl ServerModule    0    ${config_content}
    Ctn Config Otl Host Check For Diagnostic
    Ctn Config Reverse Centreon Agent
    Ctn Log Agent To Stdout

    Start Process
    ...    /usr/bin/centagent
    ...    --diagnostic
    ...    ${EtcRoot}/centreon-engine/centagent0.json
    ...    alias=centagent_diagnostic
    Ctn Start Broker
    Ctn Start Engine

    # the diagnostic waits at most 60s for Engine, then 30s for the configuration
    ${result}    Wait For Process    centagent_diagnostic    timeout=120s    on_timeout=kill
    Log    ${result.stdout}
    Should Be Equal As Integers    ${result.rc}    0    the diagnostic should pass
    Should Contain    ${result.stdout}    connection from Engine accepted
    ...    msg=Engine should connect to the agent
    Should Contain    ${result.stdout}    configuration received from Engine
    ...    msg=the configuration of host_1 should be received


*** Keywords ***
Ctn Create Diagnostic Certs And Init
    [Documentation]    Create the certificate of Engine, and a CA that did not sign it
    ${host_name}    Ctn Host Hostname
    Ctn Create Key And Certificate    ${host_name}    /tmp/server_grpc.key    /tmp/server_grpc.crt
    Ctn Create Key And Certificate    ${host_name}    /tmp/diagnostic_other_ca.key    /tmp/diagnostic_other_ca.crt
    Ctn Clean Before Suite

Ctn Skip On Wsl
    [Documentation]    The diagnostic is run on the Linux side only
    ${run_env}    Ctn Run Env
    Pass Execution If    "${run_env}" == "WSL"    This test is only for linux

Ctn Log Agent To Stdout
    [Documentation]    The diagnostic checks that the account of the agent service can write the log file,
    ...    but the log directory of the tests belongs to the user running robot
    Ctn Config Centreon Agent Set Value    log_type    stdout

Ctn Config Agent Log File In Directory
    [Documentation]    Configure the agent to log in an empty directory that has these permissions,
    ...    and return the path of the log file. The directory belongs to the user running robot,
    ...    the diagnostic checks the rights of the account centreon-monitoring-agent.
    [Arguments]    ${mode}
    ${log_dir}    Set Variable    /tmp/cma_diagnostic_log
    Remove Directory    ${log_dir}    recursive=True
    Create Directory    ${log_dir}
    ${chmod}    Run Process    chmod    ${mode}    ${log_dir}
    Should Be Equal As Integers    ${chmod.rc}    0    chmod ${mode} ${log_dir} should succeed
    ${token}    Ctn Create Jwt Token    ${3600}
    Ctn Config Centreon Agent    ${None}    ${None}    /tmp/server_grpc.crt    ${token}
    Ctn Config Centreon Agent Set Value    log_file    ${log_dir}/centreon-agent.log
    RETURN    ${log_dir}/centreon-agent.log

Ctn Config Otl Host Check For Diagnostic
    [Documentation]    host_1 is checked by the agent
    Ctn Config Add Otl Connector
    ...    0
    ...    OTEL connector
    ...    opentelemetry --processor=centreon_agent --extractor=attributes --host_path=resource_metrics.resource.attributes.host.name --service_path=resource_metrics.resource.attributes.service.name
    Ctn Engine Config Replace Value In Hosts    ${0}    host_1    check_command    otel_check_icmp
    ${echo_command}    Ctn Echo Command    "OK - 127.0.0.1"
    Ctn Engine Config Add Command    ${0}    otel_check_icmp    ${echo_command}    OTEL connector
    Ctn Set Hosts Passive    ${0}    host_1
    Ctn Config Broker    central
    Ctn Config Broker    module
    Ctn Config Broker    rrd
    Ctn Config BBDO3    1
    Ctn Clear Retention

Ctn Config Engine And Broker For Diagnostic
    [Documentation]    Engine with a full TLS otel server on port 4318 trusting ${token}
    [Arguments]    ${token}
    Ctn Config Engine    ${1}    ${2}    ${2}
    Ctn Add Otl ServerModule
    ...    0
    ...    {"otel_server":{"host": "0.0.0.0","port": 4318, "encryption": "full", "public_cert": "/tmp/server_grpc.crt", "private_key": "/tmp/server_grpc.key"}, "centreon_agent":{"export_period":5}, "max_length_grpc_log":0}
    Ctn Config Otl Host Check For Diagnostic
    Ctn Add Token Otl Server Module    0    ${token}

Ctn Start Engine And Wait Tls Server
    [Documentation]    Start Broker and Engine, and wait for the TLS otel server of Engine
    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    ${content}    Create List    encrypted server listening on 0.0.0.0:4318
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    20
    Should Be True    ${result}    "encrypted server listening on 0.0.0.0:4318" should be available.

Ctn Run Agent Diagnostic
    [Documentation]    Run centagent --diagnostic on the agent configuration and return the process result
    ${result}    Run Process
    ...    /usr/bin/centagent
    ...    --diagnostic
    ...    ${EtcRoot}/centreon-engine/centagent0.json
    ...    timeout=180s
    ...    on_timeout=kill
    Log    ${result.stdout}
    RETURN    ${result}
