*** Settings ***
Documentation     Centreon Broker RRD retention: points older than the last update of their RRD file are buffered and merged into it.
...               unified_sql drops a status older than the previous one of its service, so the late points of these tests come from
...               RRD files ahead of the stream: another writer has updated them with rrdtool.

Resource          ../resources/import.resource

Suite Setup       Ctn Clean Before Suite With rrdcached
Suite Teardown    Ctn Clean After Suite With rrdcached
Test Setup        Ctn Stop Processes
Test Teardown     Ctn Stop Engine Broker And Save Logs


*** Test Cases ***
BERRDLATE1
    [Documentation]    Given a passive service whose RRD files are written by librrd
    ...    And RRD files updated by another writer after the last result of the service
    ...    When the service receives a result older than this update, in a row without point
    ...    Then the RRD output buffers the metric and the status of this result
    ...    And it merges them into their RRD files
    ...    And the row of the metric gets the value of the result
    [Tags]    rrd    retention    bbdo3    MON-206113    MON-219368
    Ctn Late Point Is Merged    ${EMPTY}

BERRDLATE2
    [Documentation]    Given a passive service whose RRD files are written through rrdcached
    ...    And RRD files updated by another writer after the last result of the service
    ...    When the service receives a result older than this update, in a row without point
    ...    Then the RRD output buffers the metric and the status of this result
    ...    And it merges them into their RRD files
    ...    And the row of the metric gets the value of the result
    [Tags]    rrd    retention    rrdcached    bbdo3    MON-206113    MON-219368
    Ctn Late Point Is Merged    ${BROKER_LIB}/rrdcached.sock

BERRDDUP1
    [Documentation]    Given a passive service with its RRD files
    ...    And RRD files updated by another writer after the last result of the service
    ...    When the service receives a result at the time of this update
    ...    Then the RRD output logs an error for this duplicate
    ...    And it does not buffer it
    [Tags]    rrd    retention    bbdo3    MON-206113    MON-219368
    Ctn Config Rrd Retention    ${EMPTY}
    ${start}    Ctn Start Rrd Retention Test
    ${now}    Evaluate    int(time.time()) // 300 * 300    modules=time
    ${metric_id}    ${index}    Ctn Send Results In Order    ${now}    ${start}
    Ctn Update Rrd Files    ${metric_id}    ${index}    ${now - 600}    ${EMPTY}

    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=7    check_time=${now - 600}
    ${content}    Create List
    ...    RRD: ignored update error in file '${VarRoot}/lib/centreon/metrics/${metric_id}.rrd'
    ...    RRD: ignored update error in file '${VarRoot}/lib/centreon/status/${index}.rrd'
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The duplicates should be logged as errors.

    ${content}    Create List    RRD: late point at
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    1
    Should Not Be True    ${result}    A duplicate should not be buffered.
    [Teardown]    Run Keywords
    ...    Ctn Stop Engine Broker And Save Logs    no_rrd_test=True
    ...    AND    Remove File    ${rrdLog}

BERRDRESTART1
    [Documentation]    Given a passive service with its RRD files
    ...    And a late result buffered by the RRD output
    ...    When the RRD broker is stopped
    ...    Then the buffers are written to their files
    ...    When the RRD broker is started again
    ...    Then the buffers are merged into their RRD files once orphaned
    [Tags]    rrd    retention    bbdo3    MON-206113    MON-219368
    Ctn Config Rrd Retention    ${EMPTY}
    # The buffers must not be merged before the stop: no size threshold, an
    # episode left incomplete (the RRD files are updated at now, the late point
    # at now - 600 does not reach it), and an orphan interval long enough for
    # the stop, short enough for the restart.
    Ctn Broker Config Output Set    rrd    central-rrd-master-output    retention_merge_samples_threshold    100
    Ctn Broker Config Output Set    rrd    central-rrd-master-output    retention_buffer_orphan_interval    20
    ${start}    Ctn Start Rrd Retention Test
    ${now}    Evaluate    int(time.time()) // 300 * 300    modules=time
    ${metric_id}    ${index}    Ctn Send Results In Order    ${now}    ${start}
    Ctn Update Rrd Files    ${metric_id}    ${index}    ${now}    ${EMPTY}
    ${rrd}    Set Variable    ${VarRoot}/lib/centreon/metrics/${metric_id}.rrd
    ${metric_buffer}    Set Variable    ${VarRoot}/lib/centreon/metrics/${metric_id}.prot
    ${status_buffer}    Set Variable    ${VarRoot}/lib/centreon/status/${index}.prot

    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=1000    check_time=${now - 600}
    ${content}    Create List    RRD: late point at ${now - 600} for '${rrd}', older than its last update ${now}
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The late metric should be buffered.

    Ctn Kindly Stop Broker
    File Should Exist    ${metric_buffer}    The metric buffer should be written at stop.
    File Should Exist    ${status_buffer}    The status buffer should be written at stop.

    ${start}    Get Current Date
    Ctn Start Broker
    ${content}    Create List    RRD: 2 retention buffers found on disk
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The buffers should be found at start.

    # Merges are evaluated when the output receives events. One result per
    # second: RRD files have a resolution of one second, two results in the
    # same second would be duplicates.
    FOR    ${i}    IN RANGE    60
        Ctn Process Service Check Result    host_1    service_1    0    ok | metric=5    check_time=${{int(time.time())}}
        Sleep    1s
        ${exists}    Run Keyword And Return Status    File Should Exist    ${metric_buffer}
        IF    not ${exists}    BREAK
    END
    File Should Not Exist    ${metric_buffer}    The metric buffer should be merged.
    Wait Until Removed    ${status_buffer}    timeout=30s
    ${max}    Ctn Get Rrd Max Value    ${rrd}    ${now - 900}    ${now - 600}
    Should Be Equal As Numbers    ${max}    1000    msg=The late metric should be in its row of the RRD file.


*** Keywords ***
Ctn Config Rrd Retention
    [Documentation]    One Engine with passive services, BBDO 3, RRD output on librrd or on rrdcached (its socket in ${daemon}), a merge as soon as a point is buffered.
    [Arguments]    ${daemon}
    Ctn Config Engine    ${1}
    Ctn Config Broker    rrd
    IF    "${daemon}" != ""    Ctn Add Path To Rrd Output    rrd    ${daemon}
    Ctn Config Broker    central
    Ctn Config Broker    module
    Ctn Config BBDO3    ${1}
    Ctn Broker Config Output Set    rrd    central-rrd-master-output    retention_merge_samples_threshold    1
    Ctn Broker Config Log    central    sql    error
    Ctn Broker Config Log    rrd    rrd    debug
    Ctn Broker Config Log    rrd    core    error
    Ctn Broker Config Flush Log    central    0
    Ctn Broker Config Flush Log    rrd    0
    Ctn Set Services Passive    ${0}    service_1
    Ctn Clear Retention
    # New metric and index ids, without RRD files nor buffers left by a
    # previous test: the times of their points are chosen by the test.
    Ctn Clear Metrics
    Remove Files    ${VarRoot}/lib/centreon/status/*

Ctn Start Rrd Retention Test
    [Documentation]    Start Broker and Engine, return the start date.
    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    ${1}
    RETURN    ${start}

Ctn Send Results In Order
    [Documentation]    Send results to service_1 at now - 1200 and now - 900, wait for them in the RRD output. Return the metric id and the index id.
    [Arguments]    ${now}    ${start}
    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=2    check_time=${now - 1200}
    ${metrics}    Ctn Get Metrics For Service    1    metric
    Should Not Be Equal    ${metrics}    ${None}    No metric found for service_1.
    ${metric_id}    Set Variable    ${metrics[0]}
    ${index}    Ctn Get Service Index    1    1
    ${content}    Create List    RRD: new pb data for metric ${metric_id} (time ${now - 1200})
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The first metric should reach the RRD output.

    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=2    check_time=${now - 900}
    ${content}    Create List    RRD: new pb data for metric ${metric_id} (time ${now - 900})
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The second metric should reach the RRD output.
    RETURN    ${metric_id}    ${index}

Ctn Update Rrd Files
    [Documentation]    Another writer updates the metric and status RRD files at time t, through rrdcached when its socket is given.
    [Arguments]    ${metric_id}    ${index}    ${t}    ${daemon}
    ${result}    Ctn Rrd Update    ${VarRoot}/lib/centreon/metrics/${metric_id}.rrd    ${t}    4    ${daemon}
    Should Be True    ${result}    The metric RRD file should be updated at ${t}.
    ${result}    Ctn Rrd Update    ${VarRoot}/lib/centreon/status/${index}.rrd    ${t}    100    ${daemon}
    Should Be True    ${result}    The status RRD file should be updated at ${t}.

Ctn Late Point Is Merged
    [Documentation]    Body of BERRDLATE1 and BERRDLATE2: ${daemon} is the socket of rrdcached, empty for librrd.
    [Arguments]    ${daemon}
    Ctn Config Rrd Retention    ${daemon}
    ${start}    Ctn Start Rrd Retention Test
    ${now}    Evaluate    int(time.time()) // 300 * 300    modules=time
    ${metric_id}    ${index}    Ctn Send Results In Order    ${now}    ${start}
    Ctn Update Rrd Files    ${metric_id}    ${index}    ${now - 300}    ${daemon}
    ${rrd}    Set Variable    ${VarRoot}/lib/centreon/metrics/${metric_id}.rrd
    ${status_rrd}    Set Variable    ${VarRoot}/lib/centreon/status/${index}.rrd

    # Without this result, the row ending at now - 600 has the value written
    # at now - 300, 4.
    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=1000    check_time=${now - 600}
    ${content}    Create List
    ...    RRD: late point at ${now - 600} for '${rrd}', older than its last update ${now - 300}: buffered for merge
    ...    RRD: late point at ${now - 600} for '${status_rrd}', older than its last update ${now - 300}: buffered for merge
    ...    RRD: 1 points merged into '${rrd}'
    ...    RRD: 1 points merged into '${status_rrd}'
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The late metric and status should be buffered and merged.

    ${max}    Ctn Get Rrd Max Value    ${rrd}    ${now - 900}    ${now - 600}
    Should Be Equal As Numbers    ${max}    1000    msg=The late metric should be in its row of the RRD file.

    # The next result is written directly.
    Ctn Process Service Check Result    host_1    service_1    0    ok | metric=5    check_time=${now}
    ${content}    Create List    RRD: new pb data for metric ${metric_id} (time ${now})
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    60
    Should Be True    ${result}    The next metric should reach the RRD output.
    ${content}    Create List    RRD: late point at ${now} for
    ${result}    Ctn Find In Log With Timeout    ${rrdLog}    ${start}    ${content}    1
    Should Not Be True    ${result}    The next metric should be written directly.
