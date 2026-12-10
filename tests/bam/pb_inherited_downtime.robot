*** Settings ***
Documentation       Centreon Broker and BAM with bbdo version 3.0.1

Resource            ../resources/import.resource
Resource            ../resources/bam_downtimes.resource

Suite Setup         Ctn Clean Before Suite
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn BAM Setup
Test Teardown       Ctn Save Logs If Failed


*** Test Cases ***
BEBAMIDTU1
    [Documentation]    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' with one service is configured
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
    Log To Console    Configuring core logger to info
    Ctn Broker Config Log    central    core    info
    Ctn Broker Config Log    rrd    core    info
    Ctn Broker Config Log    module0    core    info
    Log To Console    core logger configured
    Ctn Config BBDO3    ${1}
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
    Ctn Wait For Engine To Be Ready    ${start}    1

    # KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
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
    Should Be True    ${result}    No downtime should still be running.
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime as it should not

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIDTU2
    [Documentation]    Given BBDO version 3.0.1 is in use
    ...    And a 'worst' type BA with one service is configured
    ...    And The BA is in critical state due to its service
    ...    When a downtime is set on this service
    ...    Then an inherited downtime is set to the BA
    ...    When Engine is restarted
    ...    And Broker is restarted
    ...    Then both downtimes are still present with no duplicates
    ...    When the downtime is removed from the service
    ...    Then the inherited downtime is deleted
    [Tags]    broker    downtime    engine    bam    start    stop
    Ctn Clear Commands Status
    Ctn Clear Downtimes
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    module0    neb    trace
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    debug
    Ctn Config BBDO3    1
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
    Ctn Start Broker
    ${start}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    # KPI set to critical
    Log To Console    KPI set to critical
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    # The BA should become critical
    Log To Console    The BA should become critical
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected

    # A downtime is put on service_314
    Log To Console    A downtime is put on service_314
    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be

    Log To Console    An inherited downtime is propagated to the BA ba_1
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should

    # There are still two downtimes: the one on the ba and the one on the kpi.
    Log To Console    We should have two downtimes (1)
    ${result}    Ctn Number Of Downtimes Is    2    30
    Should Be True    ${result}    We should only have two downtimes

    FOR    ${i}    IN RANGE    2
        Sleep    5
        # Engine is restarted
        Ctn Stop Engine
        ${start}    Ctn Get Round Current Date
        Ctn Start Engine
        Ctn Wait For Engine To Be Ready    ${start}    1

        Log To Console    We should have two downtimes (2)
        ${result}    Ctn Number Of Downtimes Is    2    30
        Should Be True    ${result}    We should only have two downtimes

        # Broker is restarted
        Log To Console    Broker is stopped (step ${i})
        Ctn Kindly Stop Broker
        Log To Console    Broker is started
        Ctn Start Broker

        Log To Console    We should have two downtimes (3)
        ${result}    Ctn Number Of Downtimes Is    2    30
        Should Be True    ${result}    We should only have two downtimes
    END

    # There are still two downtimes: the one on the ba and the one on the kpi.
    Log To Console    We should still have two downtimes (4)
    ${result}    Ctn Number Of Downtimes Is    2    60
    Should Be True    ${result}    We should only have two downtimes

    # The downtime is deleted
    Ctn Delete Service Downtime    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The service (host_16, service_314) is in downtime and should not.
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 is in downtime as it should not

    # We should have no more downtime
    ${result}    Ctn Number Of Downtimes Is    0    60
    Should Be True    ${result}    We should have no more downtime

    Log To Console    Broker is stopped (end of BEBAMIDTU2)
    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True

BEBAMIGNDTU1
    [Documentation]    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' with two services is configured
    ...    And the downtime policy on this BA is "Ignore the indicator in the calculation"
    ...    And the BA is in critical state due to its second service
    ...    When two downtimes are set on this second service
    ...    Then the BA is OK, because the policy ignores the service in downtime
    ...    And the BA does not inherit any downtime
    ...    When the first downtime is deleted
    ...    Then the BA is still OK
    ...    When the second downtime is deleted
    ...    Then the BA is critical
    [Tags]    broker    downtime    engine    bam
    Ctn Clear Commands Status
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    trace
    Ctn Broker Config Flush Log    module0    0
    Ctn Broker Config Log    module0    neb    trace
    Ctn Broker Config Log    central    core    info
    Ctn Broker Config Log    rrd    core    info
    Ctn Broker Config Log    module0    core    info
    Ctn Config Broker Sql Output    central    unified_sql
    Ctn Config BBDO3    1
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

    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    # KPI set to ok
    Ctn Process Service Result Hard    host_16    service_313    0    output critical for 313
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

    ${result}    Ctn Check Ba Status With Timeout    test    0    60
    Should Be True    ${result}    The BA is not OK whereas the service_314 is still in downtime.
    Log To Console    The BA is still OK

    ${result}    Ctn Check Downtimes With Timeout    1    60
    Should Be True    ${result}    We should have one running downtime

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

BEBAMIGNDTU2
    [Documentation]    Given BBDO version 3.0.1 is configured
    ...    And a BA of type "worst" with two services is set up
    ...    And the downtime policy on this BA is "Ignore the indicator in the calculation"
    ...    And the BA is in a critical state due to the second critical service
    ...    When two downtimes are applied to the second critical service
    ...    Then the BA state should be OK due to the policy on indicators
    ...    When the first downtime reaches its end
    ...    Then the BA state should still be OK
    ...    When the second downtime reaches its end
    ...    Then the BA should be in a critical state
    [Tags]    broker    downtime    engine    bam
    Ctn Clear Commands Status
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Broker Config Log    module0    core    error
    Ctn Broker Config Log    central    core    error
    Ctn Broker Config Log    central    bam    trace
    Ctn Config Broker    rrd
    Ctn Config BBDO3    1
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
    Ctn Wait For Engine To Be Ready    ${start}    1

    # KPI set to ok
    Ctn Process Service Result Hard    host_16    service_313    0    output critical for 313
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
    Ctn Schedule Service Downtime    host_16    service_314    90
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314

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

    # The second downtime finishes
    ${result}    Ctn Check Ba Status With Timeout    test    2    90
    Should Be True    ${result}    The critical service is no more in downtime, the BA should be critical.
    Log To Console    The BA is now critical (no more downtime)

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIDTU3
    [Documentation]    Given BBDO version 3.0.1 is running
    ...    And the central Broker and the Engine Broker module have the poller_id 1 and the uid 1001
    ...    And the BAM virtual host of the Engine configuration is named '_Module_BAM_1'
    ...    And a BA of type 'worst' with one service is in critical state due to its service
    ...    When a downtime is set on this service
    ...    Then BAM sends the inherited downtime to '_Module_BAM_1001' and Engine sets it on the BA
    ...    When the downtime is removed from the service
    ...    Then BAM deletes the inherited downtime on '_Module_BAM_1001' and Engine removes it from the BA
    [Tags]    broker    downtime    engine    bam    MON-214276
    Ctn Clear Commands Status
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    Ctn Config BBDO3    ${1}
    Ctn Config Engine    ${1}
    # Both Brokers keep poller_id=1 and get a uid that overrides it: BAM names
    # the virtual host '_Module_BAM_1001' in its external commands, while the
    # Engine configuration still names it '_Module_BAM_1'.
    Ctn Broker Config Add Item    central    uid    ${1001}
    Ctn Broker Config Add Item    module0    uid    ${1001}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}
    Ctn Add Bam Config To Broker    central
    # The central Broker loads the BAs of its poller_id(), which is the uid.
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam_poller_relations SET poller_id=1001
    Disconnect From Database

    ${cmd_1}    Ctn Get Service Command Id    314
    Ctn Set Command Status    ${cmd_1}    2
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected

    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    1    60
    Should Be True    ${result}    The service (host_16, service_314) is not in downtime as it should be

    # BAM targets the virtual host named after the uid
    ${content}    Create List    EXTERNAL COMMAND: SCHEDULE_SVC_DOWNTIME;_Module_BAM_1001;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    60
    Should Be True    ${result}    No inherited downtime command on '_Module_BAM_1001' received by Engine.

    # Engine resolves '_Module_BAM_1001' to '_Module_BAM_1' and sets the downtime.
    # The BA is looked up by its service: both host names may be stored in the
    # hosts table, by Engine and by BAM.
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT d.internal_id FROM downtimes d INNER JOIN services s ON d.host_id=s.host_id AND d.service_id=s.service_id WHERE s.description='ba_1' AND d.deletion_time IS NULL
    ...    ==
    ...    1
    ...    retry_timeout=60s
    ...    retry_pause=2s
    ...    assertion_message=The inherited downtime is not set on the BA ba_1
    Disconnect From Database
    ${result}    Ctn Check Downtimes With Timeout    2    60
    Should Be True    ${result}    Two downtimes are expected: one on service_314 and one inherited by ba_1.

    Ctn Delete Service Downtime    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The service (host_16, service_314) is in downtime and should not.

    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1001;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    60
    Should Be True    ${result}    No inherited downtime deletion on '_Module_BAM_1001' received by Engine.

    ${result}    Ctn Check Downtimes With Timeout    0    60
    Should Be True
    ...    ${result}
    ...    The inherited downtime of ba_1 should be deleted, no downtime should still be running.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL1
    [Documentation]    Scenario: a short downtime ending inside a long one on a BA
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' with one service is in critical state due to its service
    ...    And a fixed downtime of one hour is set on the BA
    ...    When a fixed downtime of 30 seconds is also set on the BA and ends
    ...    And the service of the BA becomes warning
    ...    Then the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    # The long downtime is set on the BA.
    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should be
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND end_time IS NULL AND in_downtime=1
    ...    ==    1    retry_timeout=60s    retry_pause=2s
    ...    assertion_message=The current reporting event of the BA should be in downtime
    Disconnect From Database

    # The short downtime is set on the BA, then ends by itself.
    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    30
    ${result}    Ctn Check Downtimes With Timeout    2    60
    Should Be True    ${result}    Two downtimes are expected on ba_1.
    ${result}    Ctn Check Downtimes With Timeout    1    90
    Should Be True    ${result}    The short downtime on ba_1 should be over, the long one still running.

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL2
    [Documentation]    Scenario: a short downtime ending inside a long one on a service of a BA that inherits downtimes
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    When a fixed downtime of 30 seconds is also set on one service and ends
    ...    And the services of the BA become warning
    ...    Then the inherited downtime of the BA is not deleted
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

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

BEBAMDTOVL3
    [Documentation]    Scenario: Broker restarts during overlapping downtimes on a service of a BA that inherits downtimes
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    And a fixed downtime of 180 seconds is also set on one service
    ...    When Broker is restarted while Engine keeps running
    ...    And the short downtime ends
    ...    And the services of the BA become warning
    ...    Then the inherited downtime of the BA is not deleted
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

    Ctn Set Long Downtimes On The Services And Wait For The Inherited One

    Ctn Schedule Service Fixed Downtime    host_16    service_314    180
    ${result}    Ctn Check Downtimes With Timeout    4    60
    Should Be True    ${result}    Four downtimes are expected: two long, one short and the inherited one.

    # Broker restarts alone: Engine announces no downtime again.
    Ctn Kindly Stop Broker    no_rrd_test=True
    Ctn Start Broker

    Ctn Wait For The End Of The Short Downtime On service_314    240s

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314    host_16    service_303
    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    1
    Should Not Be True    ${result}    BAM should not have deleted the inherited downtime of ba_1.

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True

BEBAMDTOVL4
    [Documentation]    Scenario: the inherited downtime of a BA ends while a downtime set on the BA runs
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its critical service
    ...    And a fixed downtime of one hour is set on the service
    ...    And the BA inherits a downtime
    ...    And a fixed downtime of one hour is also set on the BA
    ...    When the service becomes OK
    ...    Then BAM deletes the inherited downtime of the BA, and only this one
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    Ctn Schedule Service Fixed Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its service
    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    2    60
    Should Be True    ${result}    The BA ba_1 should have two downtimes: the inherited one and its own one.

    Ctn BA Should Still Be In Downtime After A KPI Change    ${0}    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    Only the inherited downtime of ba_1 should be deleted, not its own one.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL5
    [Documentation]    Scenario: Broker restarts during overlapping downtimes on a BA
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' with one service is in critical state due to its service
    ...    And a fixed downtime of one hour is set on the BA
    ...    And a fixed downtime of 180 seconds is also set on the BA
    ...    When Broker is restarted while Engine keeps running
    ...    And the short downtime ends
    ...    And the service of the BA becomes warning
    ...    Then the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should be
    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    180
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    2    60
    Should Be True    ${result}    Two downtimes are expected on ba_1.

    # Broker restarts alone: Engine announces no downtime again.
    Ctn Kindly Stop Broker
    Ctn Start Broker

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    240
    Should Be True    ${result}    The short downtime on ba_1 should be over, the long one still running.

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL6
    [Documentation]    Scenario: Engine restarts, then Broker is reloaded, during overlapping downtimes on a service of a BA that inherits downtimes
    ...    Given BBDO version 3.0.1 is running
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
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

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

BEBAMDTOVL7
    [Documentation]    Scenario: Broker is reloaded, then Engine restarts, during overlapping downtimes on a service of a BA that inherits downtimes
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    And a fixed downtime of 180 seconds is also set on one service
    ...    When Broker is reloaded
    ...    And Engine is restarted after it
    ...    And the short downtime ends
    ...    And the services of the BA become warning
    ...    Then the BA still has one inherited downtime, not deleted nor duplicated
    ...    And the BA is still in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

    Ctn Set Long Downtimes On The Services And Wait For The Inherited One
    Ctn Schedule Service Fixed Downtime    host_16    service_314    180
    ${result}    Ctn Check Downtimes With Timeout    4    60
    Should Be True    ${result}    Four downtimes are expected: two long, one short and the inherited one.

    Ctn Reload Broker
    Ctn Stop Engine
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1

    Ctn Wait For The End Of The Short Downtime On service_314    240s

    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314    host_16    service_303
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should still have exactly one inherited downtime.
    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    1
    Should Not Be True    ${result}    BAM should not have deleted the inherited downtime of ba_1.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL8
    [Documentation]    Scenario: a downtime of a service of a BA that inherits downtimes ends while Engine is stopped
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on one service
    ...    And a fixed downtime of 60 seconds is set on the other service
    ...    And the BA inherits a downtime
    ...    When Engine is stopped until the end of the 60 seconds downtime
    ...    And Engine is started again, then Broker is reloaded
    ...    And the services of the BA become warning
    ...    Then the BA has no downtime
    ...    And the BA is not in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

    Ctn Schedule Service Fixed Downtime    host_16    service_303    3600
    Ctn Schedule Service Fixed Downtime    host_16    service_314    60
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its services

    Ctn Stop Engine
    # The downtime of service_314 must end while Engine is stopped.
    Sleep    65s
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1
    Ctn Reload Broker

    # Engine announces again the downtime of service_303 only: the one of
    # service_314 is over. The BA must not be in downtime any more.
    Ctn Check BA Downtime After A KPI Change    ${1}    ${0}    host_16    service_314    host_16    service_303
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The BA ba_1 should have no downtime.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL9
    [Documentation]    Scenario: a downtime set by a user on a BA survives an Engine restart
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' with one service is in critical state due to its service
    ...    And a fixed downtime of one hour is set by a user on the BA
    ...    When Engine is restarted, then Broker is reloaded, as from the Centreon interface
    ...    And the service of the BA becomes warning
    ...    Then the BA still has its downtime
    ...    And the BA is still in downtime, in mod_bam and in its reporting events
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    Ctn Schedule Service Fixed Downtime    _Module_BAM_1    ba_1    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 is not in downtime as it should be

    Ctn Restart Engine And Reload Broker

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The downtime set on ba_1 did not survive the Engine restart.
    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL10
    [Documentation]    Scenario: a BA stops inheriting downtimes while Engine is stopped
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtime of its critical service
    ...    And a fixed downtime of one hour is set on the service
    ...    And the BA inherits a downtime
    ...    When Engine is stopped
    ...    And the BA is set to ignore the downtimes of its KPIs
    ...    And Broker is restarted, then Engine is started again
    ...    Then BAM removes the inherited downtime that Engine kept
    ...    And the BA is not in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    Ctn Schedule Service Fixed Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its service

    Ctn Stop Engine
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam SET inherit_kpi_downtimes='0' WHERE name='test'
    Disconnect From Database
    Ctn Kindly Stop Broker
    Ctn Start Broker
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    120
    Should Be True    ${result}    The inherited downtime of ba_1 should be removed.
    Ctn Check BA Downtime After A KPI Change    ${1}    ${0}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL11
    [Documentation]    Scenario: an Engine reload does not duplicate the inherited downtime of a BA
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtime of its critical service
    ...    And a fixed downtime of one hour is set on the service
    ...    And the BA inherits a downtime
    ...    When Engine is reloaded
    ...    And the service of the BA becomes warning
    ...    Then the BA still has exactly one inherited downtime
    ...    And the BA is still in downtime, in mod_bam and in its reporting events
    [Tags]    broker    downtime    engine    bam    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    Ctn Schedule Service Fixed Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its service

    ${reload}    Ctn Get Round Current Date
    Ctn Reload Engine
    Ctn Wait For Engine To Be Ready    ${reload}    1

    # The KPI change makes Broker process everything Engine sent after its reload.
    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT d.internal_id FROM downtimes d INNER JOIN services s ON d.host_id=s.host_id AND d.service_id=s.service_id WHERE s.description='ba_1' AND d.deletion_time IS NULL
    ...    ==
    ...    1
    ...    assertion_message=The Engine reload duplicated the inherited downtime of ba_1
    Disconnect From Database

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMDTOVL12
    [Documentation]    Scenario: Engine crashes while a downtime of a service of a BA that inherits downtimes ends
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on one service
    ...    And a fixed downtime of 60 seconds is set on the other service
    ...    And the BA inherits a downtime
    ...    And Engine has written its retention
    ...    When Engine is killed until the end of the 60 seconds downtime
    ...    And Engine is started again, then Broker is reloaded
    ...    And the services of the BA become warning
    ...    Then the one hour downtime is still running
    ...    And the BA is not in downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

    Ctn Schedule Service Fixed Downtime    host_16    service_303    3600
    Ctn Schedule Service Fixed Downtime    host_16    service_314    60
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its services

    # A crash keeps the retention of the last save only.
    ${save}    Ctn Get Round Current Date
    Ctn Save State Information
    ${content}    Create List    EXTERNAL COMMAND: SAVE_STATE_INFORMATION
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${save}    ${content}    60
    Should Be True    ${result}    Engine did not save its retention.
    Ctn Kill Engine
    # The downtime of service_314 must end while Engine is down.
    Sleep    65s
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1
    Ctn Reload Broker

    Ctn Check BA Downtime After A KPI Change    ${1}    ${0}    host_16    service_314    host_16    service_303
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_303    1    60
    Should Be True    ${result}    The one hour downtime of service_303 should still run.

    Ctn Stop Engine
    Ctn Kindly Stop Broker

BEBAMIDTU4
    [Documentation]    Given BBDO version 3.0.1 is running
    ...    And the Engine Broker module has the poller_id 1 and the uid 1001
    ...    And the BAM virtual host of the Engine configuration is named '_Module_BAM_1'
    ...    And the BAM virtual host has a downtime and the BA service ba_1 a persistent comment
    ...    And Engine is stopped
    ...    And the retention file names the BAM virtual host '_Module_BAM_1001'
    ...    When Engine starts
    ...    Then the downtime and the comment are restored on '_Module_BAM_1'
    [Tags]    broker    downtime    engine    bam    retention    MON-218420
    Ctn Clear Commands Status
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Config BBDO3    ${1}
    Ctn Config Engine    ${1}
    Ctn Broker Config Add Item    central    uid    ${1001}
    Ctn Broker Config Add Item    module0    uid    ${1001}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    @{svc}    Set Variable    ${{ [("host_16", "service_314")] }}
    Ctn Create Ba With Services    test    worst    ${svc}
    Ctn Add Bam Config To Broker    central
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam_poller_relations SET poller_id=1001
    Disconnect From Database

    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    # Downtimes of BA services are not saved in the retention file: the
    # downtime is set on the virtual host itself.
    Ctn Schedule Host Downtime    ${0}    _Module_BAM_1    3600    admin    downtime kept across restarts
    ${content}    Create List    HOST DOWNTIME ALERT: _Module_BAM_1;STARTED
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    60
    Should Be True    ${result}    The downtime on _Module_BAM_1 has not started.

    Ctn Add Svc Comment    _Module_BAM_1    ba_1    1    admin    comment kept across restarts
    ${content}    Create List    EXTERNAL COMMAND: ADD_SVC_COMMENT;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    60
    Should Be True    ${result}    The comment on ba_1 has not been received by Engine.

    Ctn Stop Engine
    ${result}    Ctn Grep Retention    ${0}    comment_data=comment kept across restarts
    Should Not Be Empty    ${result}    The comment of ba_1 is not in the retention file.
    ${result}    Ctn Grep Retention    ${0}    ^comment=downtime kept across restarts$
    Should Not Be Empty    ${result}    The downtime of _Module_BAM_1 is not in the retention file.

    # The retention file now names the virtual host after the uid, as if the
    # Engine configuration had used it when the file was saved.
    Ctn Rename Host In Retention Dat    ${0}    _Module_BAM_1    _Module_BAM_1001

    ${start}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1
    Ctn Stop Engine

    # Restored entries are saved again under the configured host name.
    ${result}    Ctn Grep Retention    ${0}    ^comment_data=comment kept across restarts$
    Should Not Be Empty    ${result}    The comment of ba_1 has not been restored from the retention file.
    ${result}    Ctn Grep Retention    ${0}    ^comment=downtime kept across restarts$
    Should Not Be Empty    ${result}    The downtime of _Module_BAM_1 has not been restored from the retention file.
    ${result}    Ctn Grep Retention    ${0}    ^host_name=_Module_BAM_1001$
    Should Be Empty    ${result}    No entry should be saved under '_Module_BAM_1001'.

    Ctn Kindly Stop Broker

BEBAMDTOVL14
    [Documentation]    Scenario: Broker is killed while a downtime of a service of a BA that inherits downtimes is removed
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its two critical services
    ...    And a fixed downtime of one hour is set on both services
    ...    And the BA inherits a downtime
    ...    And a fixed downtime of 180 seconds is also set on one service
    ...    When Broker is killed
    ...    And the 180 seconds downtime is removed
    ...    And Broker is started again
    ...    And the services of the BA become warning
    ...    Then the inherited downtime of the BA is not deleted
    ...    And the BA is still in downtime, in mod_bam and in its reporting events
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup
    ...    ${{ [("host_16", "service_314"), ("host_16", "service_303")] }}

    Ctn Set Long Downtimes On The Services And Wait For The Inherited One
    Ctn Schedule Service Fixed Downtime    host_16    service_314    180
    ${result}    Ctn Check Downtimes With Timeout    4    60
    Should Be True    ${result}    Four downtimes are expected: two long, one short and the inherited one.
    ${short}    Ctn Downtime Id Of Service    180

    Ctn Kill Broker
    Ctn Delete Service Downtime By Id    ${short}
    Ctn Start Broker

    Ctn Wait For The End Of The Short Downtime On service_314    120s
    Ctn BA Should Still Be In Downtime After A KPI Change    ${1}    host_16    service_314    host_16    service_303
    ${content}    Create List    EXTERNAL COMMAND: DEL_SVC_DOWNTIME_FULL;_Module_BAM_1;ba_1;
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    1
    Should Not Be True    ${result}    BAM should not have deleted the inherited downtime of ba_1.

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True

BEBAMDTOVL16
    [Documentation]    Scenario: Broker restarts while Engine is stopped, and a downtime of a service of a BA that inherits downtimes ends meanwhile
    ...    Given BBDO version 3.0.1 is running
    ...    And a BA of type 'worst' inheriting the downtimes of its critical service
    ...    And a fixed downtime of 60 seconds is set on the service
    ...    And the BA inherits a downtime
    ...    When Engine is stopped
    ...    And Broker is restarted
    ...    And the downtime of the service ends while Engine is stopped
    ...    And Engine is started again
    ...    Then BAM deletes the inherited downtime of the BA
    ...    And the BA is out of downtime, in mod_bam and in its current reporting event
    [Tags]    broker    downtime    engine    bam    start    stop    MON-212913
    ${start}    Ctn Overlapping Downtimes Setup    ${{ [("host_16", "service_314")] }}

    ${dt_end}    Evaluate    time.time() + 60    modules=time
    Ctn Schedule Service Fixed Downtime    host_16    service_314    60
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its service

    # The storage database holds the downtimes of the stopped Engine as ended:
    # only the BAM cache tells the new Broker that they wait for Engine.
    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True
    ${restart}    Ctn Get Round Current Date
    Ctn Start Broker
    ${content}    Create List    restored, waiting for Engine
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${restart}    ${content}    60
    Should Be True    ${result}    BAM should have restored the downtime waiting for Engine from its cache.

    ${left}    Evaluate    max(0, ${dt_end} + 10 - time.time())    modules=time
    Sleep    ${left}
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    0    60
    Should Be True    ${result}    The inherited downtime of ba_1 should be deleted.
    Ctn Check BA Downtime After A KPI Change    ${1}    ${0}    host_16    service_314

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True


*** Keywords ***
Ctn BAM Setup
    Ctn Stop Processes
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    ${date}    Get Current Date    result_format=epoch
    Log To Console    Cleaning downtimes at date=${date}
    Execute SQL String
    ...    UPDATE downtimes SET deletion_time=${date}, actual_end_time=${date} WHERE deletion_time IS NULL
    Execute SQL String    UPDATE services SET scheduled_downtime_depth=0
    Execute SQL String    UPDATE hosts SET scheduled_downtime_depth=0
    Execute SQL String    UPDATE resources SET in_downtime=0
    Disconnect From Database
