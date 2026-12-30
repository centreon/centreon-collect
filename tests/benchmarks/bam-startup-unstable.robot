*** Settings ***
Documentation     How long cbd takes to load a BAM configuration, step by step, as the
...               platform grows.
...
...               It is a benchmark, not a test: it gives figures and does not judge them.
...               "unstable" in the name of the file and in the tags keeps it out of the CI.
...               See README.md in this directory.

Resource          ../resources/import.resource
Library           bam_config_gen.py
Library           bam_load_timings.py

Suite Setup       Ctn Clean Before Suite
Suite Teardown    Ctn Clean After Suite
Test Setup        Ctn Stop Processes
Test Teardown     Ctn Stop Processes


*** Variables ***
${nb_hosts}          ${500}
${svc_by_host}       ${20}
${nb_ba}             ${100}
${kpi_per_ba}        ${5}
${boolexp_per_ba}    ${1}
${nb_meta}           ${100}
${nb_starts}         ${5}
${ready_timeout}     120


*** Test Cases ***
BENCH_BAM_STARTUP
    [Documentation]    Scenario: Measure the BAM configuration load of a central cbd
    ...    Given a configuration database with many services, and some BAs that use a few of them
    ...    When the central cbd is started several times, with no poller
    ...    Then the median duration of each step of the load is displayed
    ...    And the median memory of cbd is displayed too
    [Tags]    broker    bam    bench    unstable    MON-219280
    Ctn Bam Startup Bench Configure
    ${params}    Ctn Bam Bench Populate    ${nb_hosts}    ${svc_by_host}    ${nb_ba}
    ...    ${kpi_per_ba}    ${boolexp_per_ba}    ${nb_meta}
    Log To Console    \nDatabase: ${params}

    # The first start fills the caches of the database: it is not counted.
    Ctn Bam Startup Bench Measure

    ${measures}    Create List
    FOR    ${idx}    IN RANGE    ${nb_starts}
        ${measure}    Ctn Bam Startup Bench Measure
        Log To Console    Start ${idx + 1}: ${measure}
        Append To List    ${measures}    ${measure}
    END
    ${medians}    Ctn Bench Medians    ${measures}
    Log To Console    Median of ${nb_starts} starts: ${medians}


*** Keywords ***
Ctn Bam Startup Bench Configure
    [Documentation]    Configure a central broker with BAM. No Engine is started, but its
    ...    directories have to exist: BAM is configured with its command file.
    Ctn Config Engine    ${1}    ${1}    ${1}
    Ctn Config Broker    module
    Ctn Config Broker    central
    Ctn Config Broker    rrd
    Ctn Add Bam Config To Broker    central
    Ctn Config BBDO3    ${1}
    # The steps are logged by the bam logger at info. The others are turned down, so that
    # their logs are not measured.
    Ctn Broker Config Log    central    bam    info
    Ctn Broker Config Log    central    sql    error
    Ctn Broker Config Log    central    core    error
    Ctn Broker Config Flush Log    central    0

Ctn Bam Startup Bench Measure
    [Documentation]    Start the central broker, wait for its BAM configuration, stop it, and
    ...    return the duration of the steps and the memory used.
    Ctn Clear Retention
    Ctn Clear Broker Logs
    ${start}    Ctn Get Round Current Date
    Ctn Start Broker    only_central=True
    ${content}    Create List    bam configuration loaded.
    ${result}    Ctn Find In Log With Timeout    ${centralLog}    ${start}    ${content}    ${ready_timeout}
    Should Be True    ${result}    cbd should have loaded its BAM configuration

    ${pid}    Get Process Id    b1
    ${memory}    Ctn Bench Process Memory    ${pid}
    ${measure}    Ctn Bench Bam Load Timings    ${centralLog}
    Should Not Be Empty    ${measure}    The log of cbd should contain all the steps of the BAM load
    Set To Dictionary    ${measure}    &{memory}
    Ctn Kindly Stop Broker    only_central=True    no_rrd_test=True
    RETURN    ${measure}
