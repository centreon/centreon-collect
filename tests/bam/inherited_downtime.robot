*** Settings ***
Documentation       Centreon Broker and BAM

Resource            ../resources/import.resource
Resource            ../resources/bam_downtimes.resource

Suite Setup         Ctn Clean Before Suite
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn BAM Setup
Test Teardown       Ctn Save Logs If Failed


*** Test Cases ***
BEBAMIDT1
    [Documentation]    Given a BA of type 'worst' with one service is configured
    ...    And The BA is in critical state due to its service
    ...    When a downtime is set on this service
    ...    Then an inherited downtime is set to the BA
    ...    When the downtime is removed from the service
    ...    Then the inherited downtime is deleted from the BA
    [Tags]    broker    downtime    engine    bam
    Ctn Clear Commands Status
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}
    Ctn Add Bam Config To Broker    central
    # Command of service_314 is set to critical
    ${cmd_1}    Ctn Get Service Command Id    314
    Log To Console    service_314 has command id ${cmd_1}
    Ctn Set Command Status    ${cmd_1}    2
    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    ${1}

    # KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for service_314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    # The BA should become critical
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected

    # A downtime is put on service_314
    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should

    # The downtime is deleted
    Ctn Delete Service Downtime    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The service (host_16, service_314) is in downtime and should not.

    ${result}    Ctn Check Downtimes With Timeout    0    60
    Should Be True    ${result}    We should have no more running downtimes

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime as it should not

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIDT2
    [Documentation]    Given a BA of type 'worst' with one service is configured
    ...    And the BA is in critical state due to its service
    ...    And a downtime is set on this service
    ...    Then an inherited downtime is set to the BA
    ...    When Engine is restarted
    ...    And Broker is restarted
    ...    Then both downtimes are still present with no duplicates
    ...    When the downtime is removed from the service
    ...    Then the inherited downtime is deleted
    [Tags]    broker    downtime    engine    bam    start    stop
    Ctn Clear Commands Status
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}
    Ctn Add Bam Config To Broker    central
    # Command of service_314 is set to critical
    ${cmd_1}    Ctn Get Service Command Id    314
    Log To Console    service_314 has command id ${cmd_1}
    Ctn Set Command Status    ${cmd_1}    2
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}

    # KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for service_314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    # The BA should become critical
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected

    # A downtime is put on service_314
    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be

    ${result}    Ctn Check Downtimes With Timeout    2    60
    Should Be True    ${result}    We should have one running downtime

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should

    FOR    ${i}    IN RANGE    2
        # Engine is restarted
        Ctn Stop Engine
        ${start}    Ctn Get Round Current Date
        Ctn Start Engine
        Ctn Wait For Engine To Be Ready    ${start}

        # Broker is restarted
        Log To Console    Broker is stopped (step ${i})
        Ctn Kindly Stop Broker
        Log To Console    Broker is started
        Ctn Start Broker
    END

    # There are still two downtimes: the one on the ba and the one on the kpi.
    ${result}    Ctn Check Downtimes With Timeout    2    60
    Should Be True    ${result}    We should have two downtimes

    # The downtime is deleted
    Ctn Delete Service Downtime    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The service (host_16, service_314) is in downtime but should not.

    ${result}    Ctn Check Downtimes With Timeout    0    60
    Should Be True    ${result}    We should have no more downtime

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime as it should not

    Log To Console    Broker is stopped (end of BEBAMIDT2)
    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIGNDT1
    [Documentation]    A BA of type 'worst' with two services is configured.
    ...    The downtime policy on this ba is "Ignore the indicator in the calculation".
    ...    The BA is in critical state, because of the second critical service.
    ...    Then we apply two downtimes on this last one.
    ...    The BA state is ok because of the policy on indicators.
    ...    A first downtime is cancelled, the BA is still OK,
    ...    but when the second downtime is cancelled, the BA should be CRITICAL.
    [Tags]    broker    downtime    engine    bam
    Ctn Clear Commands Status
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    trace
    Ctn Broker Config Source Log    central    true
    Ctn Broker Config Flush Log    module0    0
    Ctn Broker Config Log    module0    neb    trace
    Ctn Config Broker    rrd
    Ctn Config Engine    ${1}
    Ctn Engine Config Set Value    ${0}    log_legacy_enabled    ${0}
    Ctn Engine Config Set Value    ${0}    log_v2_enabled    ${1}
    Ctn Engine Config Set Value    ${0}    log_level_functions    trace
    Ctn Engine Config Set Value    ${0}    log_flush_period    0    True

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_313"), ("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}    ignore
    Ctn Add Bam Config To Broker    central

    # Command of service_313 is set to ok
    ${cmd_1}    Ctn Get Service Command Id    313
    Log To Console    service_313 has command id ${cmd_1}
    Ctn Set Command Status    ${cmd_1}    0

    # Command of service_314 is set to critical
    ${cmd_2}    Ctn Get Service Command Id    314
    Log To Console    service_314 has command id ${cmd_2}
    Ctn Set Command Status    ${cmd_2}    2

    Ctn Start Broker
    ${start}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}

    # KPI set to ok
    Ctn Process Service Result Hard    host_16    service_313    0    output critical for service_313
    ${result}    Ctn Check Service Status With Timeout    host_16    service_313    0    60    HARD
    Should Be True    ${result}    The service (host_16,service_313) is not OK as expected

    # KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for service_314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    # The BA should become critical
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected
    Log To Console    The BA is critical.

    # Two downtimes are applied on service_314
    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be
    Log To Console    One downtime applied to service_314.

    Ctn Schedule Service Downtime    host_16    service_314    1800
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    2    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be
    Log To Console    Two downtimes applied to service_314.

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime but should not
    Log To Console    The BA is configured to ignore kpis in downtime

    ${result}    Ctn Check Ba Status With Timeout    test    0    60
    Should Be True    ${result}    The service in downtime should be ignored while computing the state of this BA.
    Log To Console    The BA is OK, since the critical service is in downtime.

    # The first downtime is deleted
    Ctn Delete Service Downtime    host_16    service_314

    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) does not contain 1 downtime as it should
    Log To Console    Still one downtime applied to service_314.

    ${result}    Ctn Check Downtimes With Timeout    1    60
    Should Be True    ${result}    We should have one downtime

    ${result}    Ctn Check Ba Status With Timeout    test    0    60
    Should Be True    ${result}    The BA is not OK whereas the service_314 is still in downtime.
    Log To Console    The BA is still OK

    # The second downtime is deleted
    Ctn Delete Service Downtime    host_16    service_314

    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The service (host_16, service_314) does not contain 0 downtime as it should
    Log To Console    No more downtime applied to service_314.

    ${result}    Ctn Check Downtimes With Timeout    0    60
    Should Be True    ${result}    We should have no more running downtimes

    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The critical service is no more in downtime, the BA should be critical.
    Log To Console    The BA is now critical (no more downtime)

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIGNDT2
    [Documentation]    A BA of type 'worst' with two services is configured.
    ...    The downtime policy on this ba is "Ignore the indicator in the calculation".
    ...    The BA is in critical state, because of the second critical service.
    ...    Then we apply two downtimes on this last one.
    ...    The BA state is ok because of the policy on indicators.
    ...    The first downtime reaches its end, the BA is still OK,
    ...    but when the second downtime reaches its end, the BA should be CRITICAL.
    [Tags]    broker    downtime    engine    bam
    Ctn Clear Commands Status
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Broker Config Log    central    core    error
    Ctn Broker Config Log    central    bam    trace
    Ctn Config Broker    rrd
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_313"), ("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}    ignore
    Ctn Add Bam Config To Broker    central
    # Command of service_314 is set to critical
    ${cmd_1}    Ctn Get Service Command Id    313
    Log To Console    service_314 has command id ${cmd_1}
    Ctn Set Command Status    ${cmd_1}    0
    ${cmd_2}    Ctn Get Service Command Id    314
    Log To Console    service_314 has command id ${cmd_2}
    Ctn Set Command Status    ${cmd_2}    2
    Ctn Start Broker
    ${start}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}

    # KPI set to ok
    Ctn Process Service Result Hard    host_16    service_313    0    output critical for service_313
    ${result}    Ctn Check Service Status With Timeout    host_16    service_313    0    60    HARD
    Should Be True    ${result}    The service (host_16,service_313) is not OK as expected

    # KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    # The BA should become critical
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected
    Log To Console    The BA is critical.

    # Two downtimes are applied on service_314
    Ctn Schedule Service Downtime    host_16    service_314    60
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be
    Log To Console    One downtime applied to service_314.

    Ctn Schedule Service Downtime    host_16    service_314    30
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    2    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be
    Log To Console    Two downtimes applied to service_314.

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime but should not
    Log To Console    The BA is configured to ignore kpis in downtime

    ${result}    Ctn Check Ba Status With Timeout    test    0    60
    Should Be True    ${result}    The service in downtime should be ignored while computing the state of this BA.
    Log To Console    The BA is OK, since the critical service is in downtime.

    # The first downtime should reach its end

    Log To Console    After 30s, the first downtime should be finished.
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) does not contain 1 downtime as it should
    Log To Console    Still one downtime applied to service_314.

    Log To Console    After 30s, the second downtime should be finished.
    ${result}    Ctn Check Ba Status With Timeout    test    0    60
    Should Be True    ${result}    The BA is not OK whereas the service_314 is still in downtime.
    Log To Console    The BA is still OK

    ${result}    Ctn Check Downtimes With Timeout    0    60
    Should Be True    ${result}    We should have no more running downtimes

    # The second downtime finishes
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The critical service is no more in downtime, the BA should be critical.
    Log To Console    The BA is now critical (no more downtime)

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVLB2
    [Documentation]    Scenario: a short downtime ending inside a long one on a service of a BA that inherits downtimes
    ...    Given BBDO version 2 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    When a fixed downtime of 30 seconds is also set on one service and ends
    ...    And the services of the BA become warning
    ...    Then the inherited downtime of the BA is not deleted
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}    ${False}

    Ctn Set Long Downtimes On The Services And Wait For The Inherited One

    # The short downtime is set on service_314, then ends by itself.
    Ctn Schedule Service Fixed Downtime    host_16    service_314    30
    ${result}    Ctn Check Downtimes With Timeout    4    60
    Should Be True    ${result}    Four downtimes are expected: two long, one short and the inherited one.
    Ctn Wait For The End Of The Short Downtime On service_314    90s

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314    host_16    service_303
    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    1
    Should Not Be True    ${result}    BAM should not have deleted the inherited downtime of ba_1.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVLB6
    [Documentation]    Scenario: Engine restarts, then Broker is reloaded, during overlapping downtimes on a service of a BA that inherits downtimes
    ...    Given BBDO version 2 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    And a fixed downtime of 180 seconds is also set on one service
    ...    When Engine is restarted, as from the Centreon interface
    ...    And Broker is reloaded after it
    ...    And the short downtime ends
    ...    And the services of the BA become warning
    ...    Then the BA still has one inherited downtime, not deleted nor duplicated
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}    ${False}

    Ctn Set Long Downtimes On The Services And Wait For The Inherited One
    Ctn Schedule Service Fixed Downtime    host_16    service_314    180
    ${result}    Ctn Check Downtimes With Timeout    4    60
    Should Be True    ${result}    Four downtimes are expected: two long, one short and the inherited one.

    Ctn Restart Engine And Reload Broker

    Ctn Wait For The End Of The Short Downtime On service_314    240s

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314    host_16    service_303
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should still have exactly one inherited downtime.
    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    1
    Should Not Be True    ${result}    BAM should not have deleted the inherited downtime of ba_1.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVLB9
    [Documentation]    Scenario: a downtime set by a user on a BA survives an Engine restart
    ...    Given BBDO version 2 is running
    ...    And a BA of type 'worst' with one service is in critical state due to its service
    ...    And a fixed downtime of one hour is set by a user on the BA
    ...    When Engine is restarted, then Broker is reloaded, as from the Centreon interface
    ...    And the service of the BA becomes warning
    ...    Then the BA still has its downtime
    ...    And the BA is still in downtime, in mod_bam and in its reporting events
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}    ${False}

    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should be

    Ctn Restart Engine And Reload Broker

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The downtime set on ba_1 did not survive the Engine restart.
    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker


*** Keywords ***
Ctn BAM Setup
    Ctn Stop Processes
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    ${date}    Get Current Date    result_format=epoch
    Log To Console    date=${date}
    Execute SQL String
    ...    UPDATE downtimes SET deletion_time=${date}, actual_end_time=${date} WHERE deletion_time IS NULL
    Disconnect From Database
