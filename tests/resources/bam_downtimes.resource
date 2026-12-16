*** Settings ***
Documentation       Keywords of the BAM downtime tests (MON-212913): a 'worst' BA named 'test'
...                 (ba_1) on critical services of host_16, downtimes that overlap, and checks of
...                 the BA downtime in mod_bam and in its reporting events.

Resource            import.resource


*** Keywords ***
Ctn BAM Downtimes Setup
    [Documentation]    Test setup of the BAM downtime tests: stop the processes, end the downtimes left
    ...    in the database by a previous test and reset the downtime depths of the hosts, the
    ...    services and the resources.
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

Ctn Overlapping Downtimes Setup
    [Documentation]    Configure Engine and Broker with a 'worst' BA named 'test' (ba_1) on the given
    ...    services, all critical, start them and wait for the BA to be critical.
    ...    BBDO 3 unless ${bbdo3} is false. Returns the start date.
    [Arguments]    ${svc}    ${bbdo3}=${True}
    Ctn Clear Commands Status
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    IF    ${bbdo3}    Ctn Config BBDO3    ${1}
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    Ctn Create Ba With Services    test    worst    ${svc}
    Ctn Add Bam Config To Broker    central

    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    DELETE FROM mod_bam_reporting_ba_events_durations
    Execute SQL String    DELETE FROM mod_bam_reporting_ba_events
    Disconnect From Database

    FOR    ${hst_svc}    IN    @{svc}
        ${id}    Evaluate    int("${hst_svc}[1]".split("_")[1])
        ${cmd}    Ctn Get Service Command Id    ${id}
        Ctn Set Command Status    ${cmd}    2
    END
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    FOR    ${hst_svc}    IN    @{svc}
        Ctn Process Service Result Hard    ${hst_svc}[0]    ${hst_svc}[1]    2    output critical
        ${result}    Ctn Check Service Status With Timeout    ${hst_svc}[0]    ${hst_svc}[1]    2    60    HARD
        Should Be True    ${result}    The service ${hst_svc} is not CRITICAL as expected
    END
    ${result}    Ctn Check Ba Status With Timeout    test    2    60
    Should Be True    ${result}    The BA ba_1 is not CRITICAL as expected
    RETURN    ${start}

Ctn Set Long Downtimes On The Services And Wait For The Inherited One
    [Documentation]    Set a fixed downtime of one hour on service_314 and service_303 of host_16,
    ...    then wait for the downtime inherited by ba_1.
    Ctn Schedule Service Fixed Downtime    host_16    service_314    3600
    Ctn Schedule Service Fixed Downtime    host_16    service_303    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_1    1    60
    Should Be True    ${result}    The BA ba_1 should inherit a downtime from its services
    ${result}    Ctn Check Downtimes With Timeout    3    60
    Should Be True    ${result}    Three downtimes are expected: two on the services and the inherited one.
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND end_time IS NULL AND in_downtime=1
    ...    ==    1    retry_timeout=60s    retry_pause=2s
    ...    assertion_message=The current reporting event of the BA should be in downtime
    Disconnect From Database

Ctn BA Should Still Be In Downtime After A KPI Change
    [Documentation]    Put the given services (host, service pairs) in the given state (0 OK, 1 WARNING),
    ...    which is also the new state of the BA 'test' (ba_1), and check that the BA is in downtime.
    [Arguments]    ${state}    @{hst_svc}
    Ctn Check BA Downtime After A KPI Change    ${state}    ${1}    @{hst_svc}

Ctn Check BA Downtime After A KPI Change
    [Documentation]    Put the given services (host, service pairs) in the given state (0 OK, 1 WARNING),
    ...    which is also the new state of the BA 'test' (ba_1): the BA opens a new reporting event.
    ...    Then check that in_downtime of the BA is the expected one (0 or 1) in mod_bam and in this
    ...    new event. Without this change, a BA in the wrong downtime state could not be told apart
    ...    from a BA whose new event is not written yet.
    [Arguments]    ${state}    ${in_downtime}    @{hst_svc}
    FOR    ${hst}    ${svc}    IN    @{hst_svc}
        ${id}    Evaluate    int("${svc}".split("_")[1])
        ${cmd}    Ctn Get Service Command Id    ${id}
        Ctn Set Command Status    ${cmd}    ${state}
        Ctn Process Service Result Hard    ${hst}    ${svc}    ${state}    output for state ${state}
        ${result}    Ctn Check Service Status With Timeout    ${hst}    ${svc}    ${state}    60    HARD
        Should Be True    ${result}    The service (${hst}, ${svc}) is not in state ${state} as expected
    END
    ${result}    Ctn Check Ba Status With Timeout    test    ${state}    60
    Should Be True    ${result}    The BA ba_1 is not in state ${state} as expected

    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND end_time IS NULL AND status=${state}
    ...    ==    1    retry_timeout=60s    retry_pause=2s
    ...    assertion_message=The BA should have a current reporting event in state ${state}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND end_time IS NULL AND status=${state} AND in_downtime=${in_downtime}
    ...    ==
    ...    1
    ...    assertion_message=The current reporting event of the BA should have in_downtime=${in_downtime}
    Disconnect From Database

    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam WHERE name='test' AND in_downtime=${in_downtime}
    ...    ==    1
    ...    assertion_message=The BA should have in_downtime=${in_downtime} in mod_bam
    Disconnect From Database
    IF    ${in_downtime}    Ctn BA Should Have Stayed In Downtime

Ctn Wait For The End Of The Short Downtime On service_314
    [Documentation]    Wait until service_314 of host_16 has only one downtime left, the long one.
    ...    The other downtimes are not counted: when BAM wrongly leaves the inherited downtime,
    ...    it is deleted at the same time.
    [Arguments]    ${timeout}
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT d.internal_id FROM downtimes d INNER JOIN hosts h ON d.host_id=h.host_id INNER JOIN services s ON d.host_id=s.host_id AND d.service_id=s.service_id WHERE h.name='host_16' AND s.description='service_314' AND d.deletion_time IS NULL
    ...    ==
    ...    1
    ...    retry_timeout=${timeout}
    ...    retry_pause=2s
    ...    assertion_message=The short downtime on service_314 should be over, the long one still running
    Disconnect From Database

Ctn BA Should Have Stayed In Downtime
    [Documentation]    Check in mod_bam_reporting_ba_events that the BA 'test' (ba_1) has not been
    ...    out of downtime since its first event in downtime: no event out of downtime ends
    ...    after it or is still open. This is what the availability reports read. An event in
    ...    downtime overwritten by an event out of downtime with the same start time (D7) is
    ...    caught too.
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_event_id FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND in_downtime=0 AND (end_time IS NULL OR end_time > (SELECT MIN(start_time) + 1 FROM mod_bam_reporting_ba_events WHERE ba_id=1 AND in_downtime=1))
    ...    ==
    ...    0
    ...    assertion_message=The BA has been out of downtime in the reporting while it should be in downtime
    Disconnect From Database

Ctn Downtime Id Of Service
    [Documentation]    Return the Engine id of the running downtime of the given duration (seconds)
    ...    on service_314 of host_16.
    [Arguments]    ${duration}
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    ${rows}    Query
    ...    SELECT d.internal_id FROM downtimes d INNER JOIN services s ON d.host_id=s.host_id AND d.service_id=s.service_id WHERE s.description='service_314' AND d.duration=${duration} AND d.deletion_time IS NULL
    Disconnect From Database
    Should Not Be Empty    ${rows}    No running downtime of ${duration} s on service_314
    RETURN    ${rows}[0][0]

Ctn Restart Engine And Reload Broker
    [Documentation]    Restart Engine, then reload Broker, as the Centreon interface does when it
    ...    deploys a configuration.
    Ctn Stop Engine
    ${restart}    Ctn Get Round Current Date
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${restart}    1
    Ctn Reload Broker
