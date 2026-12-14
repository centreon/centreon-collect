*** Settings ***
Documentation       Centreon Broker and BAM with bbdo version 3.0.1: downtimes inherited by BAs when
...                 Broker restarts, is killed or reloads, the BAM configuration changing or not

Resource            ../resources/import.resource
Resource            ../resources/bam_downtimes.resource

Suite Setup         Ctn Clean Before Suite
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn BAM Downtimes Setup
Test Teardown       Ctn Save Logs If Failed


*** Test Cases ***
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

BEBAMIDTCHAIN1
    [Documentation]    Scenario: two existing BAs start inheriting downtimes after Broker reloads, and a downtime on the service is inherited by both BAs
    ...    Given BBDO version 3.0.1 is running
    ...    And two BAs 'ba-up' and 'ba-down' ignoring downtimes, with no KPI
    ...    When service_314 becomes the KPI of 'ba-down', and 'ba-down' the KPI of 'ba-up'
    ...    And both BAs are set to inherit the downtimes of their KPIs
    ...    And Broker is reloaded several times, as an export of the configuration does
    ...    And service_314 becomes critical
    ...    Then both BAs become critical
    ...    When a downtime is set on service_314
    ...    Then service_314 is in downtime in the resources table
    ...    And both BAs inherit a downtime
    [Tags]    broker    downtime    engine    bam    reload    MON-219701
    Ctn Clear Commands Status
    Ctn Clear Downtimes
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    module0    neb    trace
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    debug
    Ctn Broker Config Log    central    core    debug
    Ctn Config BBDO3    1
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    # Two BAs without KPI, as the e2e scenario finds them: created by an earlier scenario.
    ${ba_down}    Ctn Create Ba    ba-down    worst    100    100    ignore_all
    ${ba_up}    Ctn Create Ba    ba-up    worst    100    100    ignore_all
    Ctn Add Bam Config To Broker    central

    ${cmd_1}    Ctn Get Service Command Id    314
    Ctn Set Command Status    ${cmd_1}    0
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    ${result}    Ctn Check Ba Status With Timeout    ba-down    0    60
    Should Be True    ${result}    The BA ba-down is not OK as expected
    ${result}    Ctn Check Ba Status With Timeout    ba-up    0    60
    Should Be True    ${result}    The BA ba-up is not OK as expected

    # The user adds the KPIs to the existing BAs and makes them inherit downtimes, then exports
    # the configuration: Broker is reloaded, not restarted.
    Ctn Add Service Kpi    host_16    service_314    ${ba_down[0]}    100    100    100
    Ctn Add Ba Kpi    ${ba_down[0]}    ${ba_up[0]}    100    100    100
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam SET inherit_kpi_downtimes='1' WHERE name IN ('ba-down', 'ba-up')
    Disconnect From Database
    FOR    ${i}    IN RANGE    3
        # The dates are rounded to the second: the line of the previous reload must not be found.
        Sleep    1s
        ${reload}    Ctn Get Round Current Date
        Ctn Reload Engine
        Ctn Reload Broker
        ${content}    Create List    BAM: configuration applied
        ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${reload}    ${content}    60
        Should Be True    ${result}    BAM should have applied its configuration again after reload ${i}.
    END

    Ctn Set Command Status    ${cmd_1}    2
    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected

    ${result}    Ctn Check Ba Status With Timeout    ba-down    2    60
    Ctn Dump Ba On Error    ${result}    ${ba_down[0]}
    Should Be True    ${result}    The BA ba-down did not see its new KPI service_314 after the reloads
    ${result}    Ctn Check Ba Status With Timeout    ba-up    2    60
    Ctn Dump Ba On Error    ${result}    ${ba_up[0]}
    Should Be True    ${result}    The BA ba-up did not see its new KPI ba-down after the reloads

    Ctn Schedule Service Downtime    host_16    service_314    3600
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT id FROM resources WHERE parent_name='host_16' AND name='service_314' AND in_downtime=1
    ...    ==    1    retry_timeout=60s    retry_pause=2s
    ...    assertion_message=service_314 is not in downtime in the resources table
    Disconnect From Database

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    1    60
    Should Be True    ${result}    The BA ba-down did not inherit the downtime of service_314
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_up[0]}    1    60
    Should Be True    ${result}    The BA ba-up did not inherit the downtime of ba-down

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True

BEBAMIDTCHAIN2
    [Documentation]    Scenario: a BA that starts inheriting downtimes after Broker reloads gets the downtime its KPI already has
    ...    Given BBDO version 3.0.1 is running
    ...    And service_314 is the KPI of 'ba-down', that inherits the downtimes of its KPIs
    ...    And 'ba-down' is the KPI of 'ba-up', that ignores downtimes
    ...    And service_314 is critical and in downtime, 'ba-down' has inherited this downtime
    ...    When 'ba-up' is set to inherit the downtimes of its KPIs
    ...    And Broker is reloaded, as an export of the configuration does
    ...    Then 'ba-up' inherits the downtime of 'ba-down' without waiting for a change of its KPIs
    ...    And 'ba-down' still has one downtime only
    [Tags]    broker    downtime    engine    bam    reload    MON-219701
    Ctn Clear Commands Status
    Ctn Clear Downtimes
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    module0    neb    trace
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    debug
    Ctn Broker Config Log    central    core    debug
    Ctn Config BBDO3    1
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    ${ba_down}    Ctn Create Ba    ba-down    worst    100    100    inherit
    ${ba_up}    Ctn Create Ba    ba-up    worst    100    100    ignore_all
    Ctn Add Service Kpi    host_16    service_314    ${ba_down[0]}    100    100    100
    Ctn Add Ba Kpi    ${ba_down[0]}    ${ba_up[0]}    100    100    100
    Ctn Add Bam Config To Broker    central

    ${cmd_1}    Ctn Get Service Command Id    314
    Ctn Set Command Status    ${cmd_1}    2
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected
    ${result}    Ctn Check Ba Status With Timeout    ba-down    2    60
    Ctn Dump Ba On Error    ${result}    ${ba_down[0]}
    Should Be True    ${result}    The BA ba-down is not CRITICAL as expected

    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    1    60
    Should Be True    ${result}    The BA ba-down did not inherit the downtime of service_314
    ${result}    Ctn Check Ba Status With Timeout    ba-up    2    60
    Ctn Dump Ba On Error    ${result}    ${ba_up[0]}
    Should Be True    ${result}    The BA ba-up is not CRITICAL as expected
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT id FROM resources WHERE parent_name='_Module_BAM_1' AND name='ba-up' AND in_downtime=0
    ...    ==    1    retry_timeout=30s    retry_pause=2s
    ...    assertion_message=ba-up ignores downtimes, it should not be in downtime yet
    Disconnect From Database

    # The user makes ba-up inherit the downtimes, then exports the configuration.
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam SET inherit_kpi_downtimes='1' WHERE name='ba-up'
    Disconnect From Database
    # The dates are rounded to the second: the line of an earlier reload must not be found.
    Sleep    1s
    ${reload}    Ctn Get Round Current Date
    Ctn Reload Engine
    Ctn Reload Broker
    ${content}    Create List    BAM: configuration applied
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${reload}    ${content}    60
    Should Be True    ${result}    BAM should have applied its configuration again after the reload.

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_up[0]}    1    60
    Should Be True    ${result}    The BA ba-up did not inherit the downtime of ba-down at the reload
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    1    30
    Should Be True    ${result}    The BA ba-down should still have one downtime only

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True

BEBAMIDTTYPE1
    [Documentation]    Scenario: a BA in inherited downtime whose type changes at a reload of Broker leaves downtime with its KPI
    ...    Given BBDO version 3.0.1 is running
    ...    And service_314 is the KPI of 'ba-down', of type worst, that inherits the downtimes of its KPIs
    ...    And service_314 is critical and in downtime, 'ba-down' has inherited this downtime
    ...    When the type of 'ba-down' becomes best
    ...    And Broker is reloaded, as an export of the configuration does
    ...    Then 'ba-down' still has one downtime only
    ...    When the downtime of service_314 is removed
    ...    Then 'ba-down' is no longer in downtime
    [Tags]    broker    downtime    engine    bam    reload    MON-219701
    Ctn Clear Commands Status
    Ctn Clear Downtimes
    Ctn Clear Retention
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    module0    neb    trace
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    sql    debug
    Ctn Broker Config Log    central    core    debug
    Ctn Config BBDO3    1
    Ctn Config Engine    ${1}

    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine

    ${ba_down}    Ctn Create Ba    ba-down    worst    100    100    inherit
    Ctn Add Service Kpi    host_16    service_314    ${ba_down[0]}    100    100    100
    Ctn Add Bam Config To Broker    central

    ${cmd_1}    Ctn Get Service Command Id    314
    Ctn Set Command Status    ${cmd_1}    2
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}    1

    Ctn Process Service Result Hard    host_16    service_314    2    output critical for 314
    ${result}    Ctn Check Service Status With Timeout    host_16    service_314    2    60    HARD
    Should Be True    ${result}    The service (host_16,service_314) is not CRITICAL as expected
    ${result}    Ctn Check Ba Status With Timeout    ba-down    2    60
    Ctn Dump Ba On Error    ${result}    ${ba_down[0]}
    Should Be True    ${result}    The BA ba-down is not CRITICAL as expected

    Ctn Schedule Service Downtime    host_16    service_314    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    1    60
    Should Be True    ${result}    The BA ba-down did not inherit the downtime of service_314

    # The user changes the type of ba-down, then exports the configuration: the BA is created again.
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    UPDATE mod_bam SET state_source=1 WHERE name='ba-down'
    Disconnect From Database
    # The dates are rounded to the second: the line of an earlier reload must not be found.
    Sleep    1s
    ${reload}    Ctn Get Round Current Date
    Ctn Reload Engine
    Ctn Reload Broker
    ${content}    Create List    BAM: configuration applied
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${reload}    ${content}    60
    Should Be True    ${result}    BAM should have applied its configuration again after the reload.

    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    1    30
    Should Be True    ${result}    The BA ba-down should still have one downtime only

    Ctn Delete Service Downtime Full    ${0}    host_16    service_314
    ${result}    Ctn Check Service Downtime With Timeout    host_16    service_314    0    60
    Should Be True    ${result}    The downtime of service_314 should be removed
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba_down[0]}    0    60
    Should Be True    ${result}    The inherited downtime of ba-down should be removed from Engine
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam WHERE ba_id=${ba_down[0]} AND in_downtime=0
    ...    ==    1    retry_timeout=60s    retry_pause=2s
    ...    assertion_message=ba-down should have left downtime with its KPI
    Disconnect From Database
    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT ba_id FROM mod_bam_reporting_ba_events WHERE ba_id=${ba_down[0]} AND end_time IS NULL AND in_downtime=0
    ...    ==
    ...    1
    ...    retry_timeout=60s
    ...    retry_pause=2s
    ...    assertion_message=the current event of ba-down should not be in downtime
    Disconnect From Database

    Ctn Stop Engine
    Ctn Kindly Stop Broker    no_rrd_test=True
