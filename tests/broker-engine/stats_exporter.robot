*** Settings ***
Documentation       Broker stats_exporter output: Broker and poller health exported to a Python OTLP collector.
...                 Run from tests/ after ./init-proto.sh. Requires Broker's stats_exporter module.

Resource            ../resources/import.resource
Library             ../resources/Otlp.py

Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn Config Stats Exporter Stack
Test Teardown       Ctn Stop Stats Exporter Stack
Test Tags           broker    engine    stats_exporter    MON-209753


*** Test Cases ***
BESE_POLLERS_OK
    [Documentation]    Scenario: Connected pollers are exported healthy
    ...    Given a central Broker with a stats_exporter output and two pollers
    ...    When both pollers are started
    ...    Then centreon.pollers reports 2 pollers ok
    ...    And each poller is exported connected, running, with its Engine version and a heartbeat
    ...    And Broker exports its own uptime
    ...    And the input of the pollers is exported connected
    ...    And the events received from each poller are exported
    Ctn Start Stats Exporter Stack
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    2    ${{ {"state": "ok"} }}    60
    Should Be True    ${result}    Both pollers should be exported ok.
    FOR    ${name}    IN    Poller0    Poller1
        ${poller}    Create Dictionary    centreon.poller.name=${name}
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.connected    1    ${poller}    30
        Should Be True    ${result}    ${name} should be exported connected.
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.running    1    ${poller}    30
        Should Be True    ${result}    ${name} should be exported running.
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.info    1    ${poller}    30
        Should Be True    ${result}    ${name} should be exported with its Engine version.
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.heartbeat.last_received    ${None}    ${poller}    60
        Should Be True    ${result}    ${name} should be exported with the time of its last heartbeat.
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.events.received    ${None}    ${poller}    30
        ...    at_least=1
        Should Be True    ${result}    ${name} should be exported with the events received from it.
    END
    ${result}    Ctn Wait For Otlp Metric    process.uptime    timeout=30
    Should Be True    ${result}    Broker should export its uptime.
    ${input}    Create Dictionary    centreon.broker.endpoint=central-broker-master-input
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.endpoint.connected    1    ${input}    30
    Should Be True    ${result}    The input of the pollers should be exported connected.

BESE_POLLER_STOPPED
    [Documentation]    Scenario: A poller stopped cleanly is a graceful disconnection
    ...    Given two pollers exported ok
    ...    When Engine of Poller1 is stopped with SIGTERM
    ...    Then Poller1 is exported disconnected, not running, with one graceful disconnection
    ...    And centreon.pollers reports 1 poller ok and 1 poller stopped
    Ctn Start Stats Exporter Stack
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    2    ${{ {"state": "ok"} }}    60
    Should Be True    ${result}    Both pollers should be exported ok.
    Send Signal To Process    SIGTERM    e1
    ${process}    Wait For Process    e1    timeout=60s
    Should Not Be Equal    ${process}    ${None}    Engine of Poller1 should stop.
    ${poller}    Create Dictionary    centreon.poller.name=Poller1
    ${result}    Ctn Wait For Otlp Metric    centreon.poller.connected    0    ${poller}    30
    Should Be True    ${result}    Poller1 should be exported disconnected.
    ${result}    Ctn Wait For Otlp Metric    centreon.poller.running    0    ${poller}    30
    Should Be True    ${result}    Poller1 should be exported not running.
    ${graceful}    Create Dictionary    centreon.poller.name=Poller1    reason=graceful
    ${result}    Ctn Wait For Otlp Metric    centreon.poller.disconnections    1    ${graceful}    30
    Should Be True    ${result}    Poller1 should count one graceful disconnection.
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    1    ${{ {"state": "stopped"} }}    30
    Should Be True    ${result}    One poller should be exported stopped.
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    1    ${{ {"state": "ok"} }}    30
    Should Be True    ${result}    One poller should stay ok.

BESE_POLLER_KILLED
    [Documentation]    Scenario: A poller killed is an abnormal disconnection
    ...    Given two pollers exported ok
    ...    When Engine of Poller0 is killed with SIGKILL
    ...    Then Poller0 is exported disconnected with one abnormal disconnection
    ...    And centreon.pollers reports 1 poller disconnected
    Ctn Start Stats Exporter Stack
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    2    ${{ {"state": "ok"} }}    60
    Should Be True    ${result}    Both pollers should be exported ok.
    Send Signal To Process    SIGKILL    e0
    ${process}    Wait For Process    e0    timeout=60s
    Should Not Be Equal    ${process}    ${None}    Engine of Poller0 should be killed.
    ${abnormal}    Create Dictionary    centreon.poller.name=Poller0    reason=abnormal
    ${result}    Ctn Wait For Otlp Metric    centreon.poller.disconnections    1    ${abnormal}    60
    Should Be True    ${result}    Poller0 should count one abnormal disconnection.
    ${result}    Ctn Wait For Otlp Metric    centreon.pollers    1    ${{ {"state": "disconnected"} }}    30
    Should Be True    ${result}    One poller should be exported disconnected.

BESE_BROKER_STOPPED
    [Documentation]    Scenario: A stopped Broker is detected by the silence of its metrics
    ...    Given Broker exports process.uptime every second
    ...    When Broker is stopped
    ...    Then no more process.uptime point reaches the collector
    Ctn Start Stats Exporter Stack
    ${result}    Ctn Wait For Otlp Metric    process.uptime    timeout=30
    Should Be True    ${result}    Broker should export its uptime.
    Ctn Kindly Stop Broker    only_central=${True}
    # The export interval is 1 s: 5 s without a point proves the silence.
    ${result}    Ctn Otlp Metric Is Silent    process.uptime    5
    Should Be True    ${result}    No process.uptime point should arrive once Broker is stopped.

BESE_TLS_EXPORT
    [Documentation]    Scenario: The stats_exporter output exports over TLS
    ...    Given the collector only accepts TLS, with a self-signed certificate for 127.0.0.1
    ...    And the stats_exporter output has encryption on and ca_certificate set to that certificate
    ...    When Broker starts
    ...    Then process.uptime reaches the collector
    ${cert}    Set Variable    ${EtcRoot}/centreon-broker/stats-collector.crt
    ${key}    Set Variable    ${EtcRoot}/centreon-broker/stats-collector.key
    Ctn Create Key And Certificate    localhost    ${key}    ${cert}    ${True}
    ${collector}    Ctn Start Otlp Collector    ${BROKER_LOG}/stats_exporter.jsonl    ${cert}    ${key}
    Ctn Broker Config Output Set    central    robot-stats    endpoint    ${collector}
    Ctn Broker Config Output Set    central    robot-stats    encryption    true
    Ctn Broker Config Output Set    central    robot-stats    ca_certificate    ${cert}
    Ctn Start Stats Exporter Stack
    ${result}    Ctn Wait For Otlp Metric    process.uptime    timeout=30
    Should Be True    ${result}    Broker should export its uptime over TLS.

BESE_RRD_BROKER
    [Documentation]    Scenario: The stats_exporter output on central-rrd
    ...    Given the central Broker writes to the database and to central-rrd, and both have a stats_exporter output
    ...    When the stack is started
    ...    And a service check result with metrics is received
    ...    Then the central Broker exports its RRD output connected, with the events it wrote
    ...    And the central Broker exports the duration of its SQL statements
    ...    And central-rrd exports its input from the central Broker connected, with the values written to RRD files
    ...    And neither Broker counts the other as a poller
    [Teardown]    Ctn Stop Stats Exporter Stack    only_central=${False}
    Ctn Config Broker    rrd
    Ctn Broker Config Add Item    rrd    bbdo_version    3.0.1
    # The same transport whatever the variant of the run.
    Ctn Config Broker Bbdo Output    central    bbdo_client    5670    tcp    localhost
    Ctn Config Broker Bbdo Input    rrd    bbdo_server    5670    tcp
    ${stats_output}    Catenate
    ...    {"name": "robot-stats-rrd", "type": "stats_exporter", "endpoint": "${COLLECTOR}", "export_interval": "1"}
    Ctn Broker Config Add Output    rrd    ${stats_output}
    Ctn Config Broker Sql Output    central    unified_sql
    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    ${2}
    ${central_rrd}    Create Dictionary    centreon.broker.endpoint=centreon-broker-master-rrd
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.endpoint.connected    1    ${central_rrd}    60
    Should Be True    ${result}    The RRD output of the central Broker should be exported connected.
    ${written}    Create Dictionary    centreon.broker.endpoint=centreon-broker-master-rrd    direction=written
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.endpoint.events    ${None}    ${written}    30
    ...    at_least=1
    Should Be True    ${result}    The events written to central-rrd should be exported.
    ${rrd_input}    Create Dictionary    centreon.broker.endpoint=central-rrd-master-input
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.endpoint.connected    1    ${rrd_input}    30
    Should Be True    ${result}    central-rrd should export its input connected.
    Ctn Process Service Check Result With Metrics    host_1    service_1    1    warning    3
    ${rrd_updates}    Create Dictionary    centreon.broker.endpoint=central-rrd-master-output
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.rrd.updates    ${None}    ${rrd_updates}    60
    ...    at_least=1
    Should Be True    ${result}    central-rrd should export the values written to RRD files.
    ${statements}    Create Dictionary    kind=statement
    ${result}    Ctn Wait For Otlp Metric    centreon.broker.sql.query.duration    ${None}    ${statements}    30
    ...    at_least=1
    Should Be True    ${result}    The central Broker should export the duration of its SQL statements.
    FOR    ${broker}    IN    central-broker-master    central-rrd-master
        ${peer}    Create Dictionary    centreon.peer.name=${broker}
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.connected    ${None}    ${peer}    1
        Should Not Be True    ${result}    ${broker} is a Broker of the same server, not a poller.
        ${result}    Ctn Wait For Otlp Metric    centreon.poller.events.received    ${None}    ${peer}    1
        Should Not Be True    ${result}    The events of ${broker} are not those of a poller.
    END


*** Keywords ***
Ctn Config Stats Exporter Stack
    [Documentation]    Given two pollers sending a heartbeat every 5 s
    ...    And a central Broker whose only output is a stats_exporter to the local collector, exporting every second
    Ctn Stop Processes
    Ctn Clear Retention
    Ctn Clear Engine Logs
    Ctn Clear Broker Logs
    Ctn Config Engine    ${2}    ${2}    ${1}    check_active=${False}
    Ctn Config Broker    central
    Ctn Config Broker    module    ${2}
    Ctn Config BBDO3    ${2}    only_engine=${True}
    Ctn Broker Config Add Item    central    bbdo_version    3.0.1
    ${collector}    Ctn Start Otlp Collector    ${BROKER_LOG}/stats_exporter.jsonl
    Set Test Variable    ${COLLECTOR}    ${collector}
    ${output}    Create Dictionary    name=robot-stats    type=stats_exporter    endpoint=${collector}
    ...    export_interval=1
    ${outputs}    Create List    ${output}
    Ctn Broker Config Add Item    central    output    ${outputs}
    Ctn Broker Config Log    central    stats    debug
    Ctn Broker Config Log    central    core    debug
    FOR    ${poller}    IN RANGE    2
        Ctn Broker Config Output Set    module${poller}    central-module-master-output    retry_interval    1
        Ctn Engine Config Set Value    ${poller}    instance_heartbeat_interval    5    True
    END

Ctn Start Stats Exporter Stack
    ${start}    Get Current Date
    Ctn Start Broker    only_central=${True}
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    ${2}

Ctn Stop Stats Exporter Stack
    [Arguments]    ${only_central}=${True}
    TRY
        ${engine_started}    Run Keyword And Return Status    Get Process Object    e0
        IF    ${engine_started}
            Ctn Stop Engine Broker And Save Logs    only_central=${only_central}
        ELSE
            Ctn Save Logs If Failed
        END
    FINALLY
        Ctn Stop Otlp Collector
    END
