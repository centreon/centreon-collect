*** Settings ***
Documentation       Start and stop gorgone

Resource            ${CURDIR}${/}..${/}..${/}resources${/}import.resource
Test Timeout        220s

*** Variables ***
@{process_list}    push_zmq_gorgone_central    push_zmq_gorgone_poller_2

*** Test Cases ***
connect 1 poller to a central
    [Teardown]    Stop Gorgone And Remove Gorgone Config    @{process_list}    sql_file=${ROOT_CONFIG}database/delete_pollers.sql

    Log To Console    \nStarting the gorgone setup
    Setup Two Gorgone Instances    communication_mode=push_zmq     central_name=push_zmq_gorgone_central    poller_name=push_zmq_gorgone_poller_2

    Log To Console    End of tests.

check central don't eat cpu when poller is not connected
    [Tags]    long_tests    MON-130747
    ${central_name}=    Set Variable    ${communication_mode}_zmq_gorgone_central
    [Teardown]    Stop Gorgone And Remove Gorgone Config    ${central_name}    sql_file=${ROOT_CONFIG}database/delete_pollers.sql

    Gorgone Execute Sql    ${ROOT_CONFIG}database/insert_central.sql

    ${poller_id_copy}=    Create List    ${poller_id}
    ${replace_from}=    Create List    @POLLERID@
    @{central_push_config}=    Create List    ${push_central_config}    ${gorgone_core_config}

    Setup Gorgone Config
    ...    ${central_push_config}
    ...    gorgone_name=${central_name}
    ...    sql_file=${ROOT_CONFIG}/database/insert_push_poller.sql
    ...    replace_from=${replace_from}
    ...    replace_to=${poller_id_copy}

    Start Gorgone    debug    ${central_name}
    Wait Until Port Is Bind    ${Capi_port}
    ${none}=    GET  http://127.0.0.1:${Capi_port}/api/internal/nodes/${poller_id}/ping

    Ctn Wait Until Poller Fail To Connect    1
    Ctn Check Cpu Over Window
    Examples:    communication_mode    poller_id    --
        ...    push_zmq        2
        ...    push_zmq        299123456
        ...    push_zmq_uid    2
        ...    push_zmq_uid    299123456

*** Keywords ***
Ctn Check Cpu Over Window
    [Documentation]    The busy loop this case guards against keeps a proxy process near 100% of a core: 25% leaves room for runner noise.
    [Arguments]    ${window}=30    ${process_whitelist}=gorgone-proxy    ${max_cpu_percent}=25
    ${cpu_percent}    Ctn Get Max Cpu Percent    ${process_whitelist}    ${window}
    Should Be True    ${cpu_percent} >= 0    No ${process_whitelist} process found
    Should Be True    ${cpu_percent} < ${max_cpu_percent}    Gorgone consume too much cpu : ${cpu_percent}% of one core over ${window}s

    
Ctn Wait Until Poller Fail To Connect
    [Arguments]    ${nb_fail}=1    ${poller_id}=2

    ${response}     Set Variable    ${EMPTY}
    FOR    ${i}    IN RANGE    35
        Sleep    5
        ${response}=    GET  http://127.0.0.1:8085/api/internal/constatus
        Log    ${response.json()}
        IF    not ${response.json()}[data]
            CONTINUE
        END
        IF    ${response.json()}[data][${poller_id}][ping_failed] >= ${nb_fail} or ${response.json()}[data][${poller_id}][ping_ok] > 0
            BREAK
        END
    END
    Log To Console    json response : ${response.json()}
    Should Be True    ${i} < 34    timeout after ${i} time waiting for poller status in gorgone rest api (/api/internal/constatus)
    Should Be True    ${nb_fail} == ${response.json()}[data][${poller_id}][ping_failed]    there was failed ping between the central and the poller ${poller_id}
    Should Be True    0 == ${response.json()}[data][${poller_id}][ping_ok]    there was successful ping between the central and the poller ${poller_id}
    Log To Console    ${nb_fail} failed ping between the central and the poller ${poller_id}
