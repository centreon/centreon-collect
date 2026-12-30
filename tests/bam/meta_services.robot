*** Settings ***
Documentation       Centreon Broker and BAM with bbdo version 3.0.1 on meta-service KPIs

Resource            ../resources/import.resource
Resource            ../resources/bam_downtimes.resource

Suite Setup         Ctn Clean Before Suite
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn Meta Services Setup
Test Teardown       Ctn Stop Engine Broker And Save Logs


*** Test Cases ***
BA_META_SERVICES
    [Documentation]    Scenario: Each meta-service KPI follows its own meta-service
    ...    Given two meta-services, meta_1 and meta_2
    ...    And a BA "first" of type "worst" with a KPI on meta_1
    ...    And a BA "second" of type "worst" with a KPI on meta_2
    ...    And a BA "both" of type "worst" with a KPI on each of them
    ...    When meta_1 is CRITICAL and meta_2 is OK
    ...    Then "first" and "both" are CRITICAL and "second" is OK
    ...    When meta_1 is OK and meta_2 is CRITICAL
    ...    Then "second" and "both" are CRITICAL and "first" is OK
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta_1}    Ctn Create Meta Service    first meta
    ${meta_2}    Ctn Create Meta Service    second meta
    ${first}    Ctn Create Ba    first    worst    100    100
    ${second}    Ctn Create Ba    second    worst    100    100
    ${both}    Ctn Create Ba    both    worst    100    100

    # The KPIs are not created in the order of the meta-services, so that the ID
    # of a KPI is never the one of its meta-service.
    Ctn Add Meta Service Kpi    ${meta_2}    ${second[0]}    40    30    20
    Ctn Add Meta Service Kpi    ${meta_1}    ${first[0]}    40    30    20
    Ctn Add Meta Service Kpi    ${meta_1}    ${both[0]}    40    30    20
    Ctn Add Meta Service Kpi    ${meta_2}    ${both[0]}    40    30    20

    Ctn Start Broker And Engine

    FOR    ${state_1}    ${state_2}    IN
    ...    2    0
    ...    0    2
        Ctn Set Meta Service State    ${meta_1}    ${state_1}
        Ctn Set Meta Service State    ${meta_2}    ${state_2}
        Ctn Ba Should Be In State    first    ${first[0]}    ${state_1}
        Ctn Ba Should Be In State    second    ${second[0]}    ${state_2}
        Ctn Ba Should Be In State    both    ${both[0]}    2
    END

BA_META_SERVICE_IMPACT
    [Documentation]    Scenario: A meta-service KPI applies the impact of its state to a BA of type "impact"
    ...    Given a BA of type "impact", WARNING under 70 and CRITICAL under 30
    ...    And a meta-service KPI with the impacts 80 (critical), 40 (warning) and 50 (unknown)
    ...    When the meta-service is WARNING
    ...    Then the BA is WARNING with a level of 60
    ...    When the meta-service is UNKNOWN
    ...    Then the BA is WARNING with a level of 50
    ...    When the meta-service is CRITICAL
    ...    Then the BA is CRITICAL with a level of 20
    ...    When the meta-service is OK
    ...    Then the BA is OK with a level of 100
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta}    Ctn Create Meta Service    first meta
    ${ba}    Ctn Create Ba    test    impact    30    70
    Ctn Add Meta Service Kpi    ${meta}    ${ba[0]}    80    40    50
    Ctn Start Broker And Engine

    FOR    ${state}    ${ba_state}    ${level}    IN
    ...    1    1    60
    ...    3    1    50
    ...    2    2    20
    ...    0    0    100
        Ctn Set Meta Service State    ${meta}    ${state}
        Ctn Ba Should Be In State    test    ${ba[0]}    ${ba_state}
        Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
        Check Row Count
        ...    SELECT ba_id FROM mod_bam WHERE ba_id=${ba[0]} AND current_level=${level}
        ...    ==
        ...    1
        ...    retry_timeout=30s
        ...    retry_pause=1s
        ...    assertion_message=The level of the BA should be ${level} when the meta-service is in state ${state}
        Disconnect From Database
    END

BA_META_SERVICE_CHANGED
    [Documentation]    Scenario: A meta-service KPI is moved to another meta-service, then Broker is reloaded
    ...    Given a BA of type "worst" with one KPI on meta_1
    ...    And meta_1 is CRITICAL, so the BA is CRITICAL
    ...    When the KPI is modified to point to meta_2, keeping its id
    ...    And Broker is reloaded
    ...    Then the BA follows the states of meta_2
    ...    And meta_1 no longer impacts the BA
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta_1}    Ctn Create Meta Service    first meta
    ${meta_2}    Ctn Create Meta Service    second meta
    ${ba}    Ctn Create Ba    test    worst    100    100
    Ctn Add Meta Service Kpi    ${meta_1}    ${ba[0]}    40    30    20
    Ctn Start Broker And Engine

    Ctn Set Meta Service State    ${meta_1}    2
    Ctn Ba Should Be In State    test    ${ba[0]}    2

    Ctn Execute On Conf Db    UPDATE mod_bam_kpi SET meta_id=${meta_2} WHERE id_ba=${ba[0]}
    ${start}    Ctn Get Round Current Date
    Ctn Reload Broker
    ${content}    Create List    BAM: configuration applied
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${start}    ${content}    60
    Should Be True    ${result}    BAM did not apply its configuration again after cbd reload.

    Ctn Set Meta Service State    ${meta_2}    0
    Ctn Ba Should Be In State    test    ${ba[0]}    0

    # meta_1 is CRITICAL again before meta_2 becomes WARNING. BAM handles the
    # events in order: a BA WARNING, not CRITICAL, proves that meta_1 no longer
    # impacts it.
    Ctn Set Meta Service State    ${meta_1}    2
    Ctn Set Meta Service State    ${meta_2}    1
    Ctn Ba Should Be In State    test    ${ba[0]}    1

BA_META_SERVICE_DEACTIVATED
    [Documentation]    Scenario: The KPI of a meta-service whose virtual service is deactivated is ignored
    ...    Given a BA of type "worst" with a KPI on meta_1 and a KPI on meta_2
    ...    And the virtual service of meta_2 is deactivated
    ...    When Broker loads the BAM configuration
    ...    Then the KPI of meta_2 is ignored
    ...    And the BA stays OK when meta_2 is CRITICAL
    ...    And the BA is CRITICAL when meta_1 is CRITICAL
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta_1}    Ctn Create Meta Service    first meta
    ${meta_2}    Ctn Create Meta Service    second meta
    ${ba}    Ctn Create Ba    test    worst    100    100
    Ctn Add Meta Service Kpi    ${meta_1}    ${ba[0]}    40    30    20
    Ctn Add Meta Service Kpi    ${meta_2}    ${ba[0]}    40    30    20
    Ctn Execute On Conf Db
    ...    UPDATE service SET service_activate='0' WHERE service_description='meta_${meta_2}'

    ${start}    Ctn Start Broker And Engine
    ${content}    Create List    ignoring kpi '2' linked to a deactivated service
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${start}    ${content}    60
    Should Be True    ${result}    The KPI of meta_${meta_2} should be ignored

    Ctn Set Meta Service State    ${meta_2}    2
    Ctn Set Meta Service State    ${meta_1}    0
    Ctn Ba Should Be In State    test    ${ba[0]}    0

    Ctn Set Meta Service State    ${meta_1}    2
    Ctn Ba Should Be In State    test    ${ba[0]}    2

BA_META_SERVICE_WITHOUT_VIRTUAL_SERVICE
    [Documentation]    Scenario: BAM is stopped when the virtual service of a meta-service is missing
    ...    Given a BA of type "worst" with a KPI on a meta-service
    ...    And the virtual service of this meta-service is missing in the database
    ...    When Broker loads the BAM configuration
    ...    Then an error names the meta-service and the KPI that uses it
    ...    And the BAM endpoint is stopped by this configuration error
    ...    When the virtual service is added and Broker is restarted
    ...    Then BAM loads its configuration
    ...    And the BA follows the meta-service
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    # The first meta-service is not used: it gives different IDs to the KPI and
    # to its meta-service, so that the error cannot mix them up.
    Ctn Create Meta Service    first meta
    ${meta}    Ctn Create Meta Service    second meta
    ${ba}    Ctn Create Ba    test    worst    100    100
    Ctn Add Meta Service Kpi    ${meta}    ${ba[0]}    40    30    20
    # Renamed and not removed, so that its ID and its host are kept.
    Ctn Execute On Conf Db
    ...    UPDATE service SET service_description='missing' WHERE service_description='meta_${meta}'

    ${start}    Ctn Start Broker And Engine
    ${content}    Create List
    ...    failover: configuration error: BAM: could not retrieve KPI configuration from DB: could not retrieve virtual meta-service's service: virtual service of meta-service ${meta} used by KPI 1 does not exist
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${start}    ${content}    60
    Should Be True    ${result}    An error should tell that the virtual service of meta_${meta}, used by the KPI 1, does not exist

    Ctn Kindly Stop Broker
    Ctn Execute On Conf Db
    ...    UPDATE service SET service_description='meta_${meta}' WHERE service_description='missing'
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    ${content}    Create List    BAM: configuration applied
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${start}    ${content}    60
    Should Be True    ${result}    BAM should load its configuration once the virtual service exists

    Ctn Set Meta Service State    ${meta}    2
    Ctn Ba Should Be In State    test    ${ba[0]}    2

BA_META_SERVICE_DOWNTIME
    [Documentation]    Scenario: A BA inherits the downtime of its meta-service
    ...    Given a BA of type "worst" that inherits the downtimes, with a KPI on a meta-service
    ...    And the meta-service is CRITICAL, so the BA is CRITICAL
    ...    When a downtime is set on the virtual service of the meta-service
    ...    Then the BA is in downtime
    ...    When this downtime is deleted
    ...    Then the BA is no longer in downtime
    [Tags]    broker    downtime    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta}    Ctn Create Meta Service    first meta
    ${ba}    Ctn Create Ba    test    worst    100    100
    Ctn Add Meta Service Kpi    ${meta}    ${ba[0]}    40    30    20
    Ctn Start Broker And Engine

    Ctn Set Meta Service State    ${meta}    2
    Ctn Ba Should Be In State    test    ${ba[0]}    2

    Ctn Schedule Service Fixed Downtime    _Module_Meta    meta_${meta}    3600
    ${result}    Ctn Check Service Downtime With Timeout    _Module_Meta    meta_${meta}    1    60
    Should Be True    ${result}    The service meta_${meta} should be in downtime
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba[0]}    1    60
    Should Be True    ${result}    The BA should inherit the downtime of meta_${meta}

    Ctn Delete Service Downtime Full    ${0}    _Module_Meta    meta_${meta}
    ${result}    Ctn Check Service Downtime With Timeout    _Module_Meta    meta_${meta}    0    60
    Should Be True    ${result}    The service meta_${meta} should no longer be in downtime
    ${result}    Ctn Check Service Downtime With Timeout    _Module_BAM_1    ba_${ba[0]}    0    60
    Should Be True    ${result}    The BA should no longer be in downtime

BA_META_SERVICE_DIMENSION
    [Documentation]    Scenario: A meta-service KPI is declared in the BAM reporting tables
    ...    Given a BA with a KPI on a meta-service
    ...    When Broker loads the BAM configuration
    ...    Then mod_bam_reporting_kpi contains this KPI with the ID and the name of the meta-service, and its impacts
    [Tags]    broker    engine    bam    MON-219280
    Ctn Meta Services Init

    ${meta}    Ctn Create Meta Service    first meta
    ${ba}    Ctn Create Ba    test    worst    100    100
    Ctn Add Meta Service Kpi    ${meta}    ${ba[0]}    40    30    20
    Ctn Start Broker And Engine

    Connect To Database    pymysql    ${DBName}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Check Row Count
    ...    SELECT kpi_id FROM mod_bam_reporting_kpi WHERE ba_id=${ba[0]} AND ba_name='test' AND kpi_name='first meta' AND meta_service_id=${meta} AND meta_service_name='first meta' AND impact_critical=40 AND impact_warning=30 AND impact_unknown=20
    ...    ==
    ...    1
    ...    retry_timeout=60s
    ...    retry_pause=1s
    ...    assertion_message=The KPI of the meta-service should be in mod_bam_reporting_kpi
    Disconnect From Database


*** Keywords ***
Ctn Meta Services Setup
    [Documentation]    Stop the processes, end the downtimes and empty the BAM reporting tables.
    Ctn BAM Downtimes Setup
    Connect To Database    pymysql    ${DBName}    ${DBUserRoot}    ${DBPassRoot}    ${DBHost}    ${DBPort}
    Execute SQL String    SET GLOBAL FOREIGN_KEY_CHECKS=0
    Execute SQL String    DELETE FROM mod_bam_reporting_kpi
    Execute SQL String    DELETE FROM mod_bam_reporting_timeperiods
    Execute SQL String    DELETE FROM mod_bam_reporting_relations_ba_timeperiods
    Execute SQL String    DELETE FROM mod_bam_reporting_ba_events
    Execute SQL String    ALTER TABLE mod_bam_reporting_ba_events AUTO_INCREMENT = 1
    Execute SQL String    SET GLOBAL FOREIGN_KEY_CHECKS=1
    Disconnect From Database

Ctn Meta Services Init
    [Documentation]    Configure Engine and Broker with BAM, without any BA.
    Ctn Clear Commands Status
    Ctn Clear Retention
    Ctn Clear Db Conf    mod_bam
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Broker Config Log    central    bam    trace
    Ctn Broker Config Log    central    config    trace
    Ctn Broker Config Flush Log    central    0
    Ctn Config BBDO3    ${1}
    Ctn Config Engine    ${1}
    Ctn Clone Engine Config To Db
    Ctn Add Bam Config To Engine
    Ctn Add Bam Config To Broker    central

Ctn Start Broker And Engine
    [Documentation]    Start Broker and Engine, wait for Engine to be ready. Returns the start date.
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker
    Ctn Start Engine
    Ctn Wait For Engine To Be Ready    ${start}
    RETURN    ${start}

Ctn Set Meta Service State
    [Documentation]    Put the virtual service of a meta-service in the given HARD state.
    [Arguments]    ${meta}    ${state}
    Ctn Process Service Result Hard    _Module_Meta    meta_${meta}    ${state}    output for meta_${meta}
    ${result}    Ctn Check Service Status With Timeout    _Module_Meta    meta_${meta}    ${state}    60    HARD
    Should Be True    ${result}    The service meta_${meta} should be in state ${state}

Ctn Ba Should Be In State
    [Documentation]    Wait for the BA to be in the given state.
    [Arguments]    ${name}    ${ba_id}    ${state}
    ${result}    Ctn Check Ba Status With Timeout    ${name}    ${state}    60
    Ctn Dump Ba On Error    ${result}    ${ba_id}
    Should Be True    ${result}    The BA ${name} should be in state ${state}

Ctn Execute On Conf Db
    [Documentation]    Execute a query on the configuration database.
    [Arguments]    ${query}
    Connect To Database    pymysql    ${DBNameConf}    ${DBUser}    ${DBPass}    ${DBHost}    ${DBPort}
    Execute SQL String    ${query}
    Disconnect From Database
