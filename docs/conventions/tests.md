# Robot test conventions

Component file of [`global.md`](global.md), which applies first. When a Robot test is required, how CI runs it and how to run it locally: [`../testing.md`](../testing.md).

These rules apply to the Robot suites (`tests/**/*.robot`) and to their keywords (`tests/resources/`). CMA suites (`cma*.robot`) also follow [`cma.md`](cma.md).

## Formatting

- Robot: `robocop format <changed files>`, run from `tests/` so that `tests/robocop.toml` applies: it keeps tags such as `MON-12345` in upper case. Format the files you change only; read again the lines split with `...`. `robottidy` is deprecated.
- Python keywords: autopep8.

## Writing a suite

```robot
*** Settings ***
Documentation       <What the suite covers>

Resource            ../resources/import.resource
Library             ../resources/Agent.py           # extra keyword libraries if needed

Suite Setup         Ctn Clean Before Suite
Suite Teardown      Ctn Clean After Suite
Test Setup          Ctn Stop Processes
Test Teardown       Ctn Stop Engine Broker And Save Logs

*** Test Cases ***
<SUITE_PREFIX><NUMBER_OR_NAME>
    [Documentation]    Given <state>
    ...    When <action>
    ...    Then <expected result>
    [Tags]    <component>    <feature>    MON-12345
    Ctn Config Engine    ${1}
    Ctn Config Broker    central
    ...
    ${start}    Get Current Date
    Ctn Start Broker
    Ctn Start Engine
    ${result}    Ctn Find In Log With Timeout    ${engineLog0}    ${start}    ${content}    60
    Should Be True    ${result}    <message naming what was expected>
```

- Copy the `*** Settings ***` of a neighbouring suite of the same area: setup and teardown stop the processes and save their logs for the CI report.
- Test case name: upper case, with the prefix used by the suite, unique in the repository. A new case goes in the `*** Test Cases ***` section, which a `*** Keywords ***` section often follows: a case written after it is parsed as a keyword and never runs.
- `[Documentation]` in Given / When / Then form. `[Tags]`: the components involved, the feature, and the Jira key of the change.
- Each case configures what it needs from scratch (`Ctn Config ...`, `Ctn Clear Retention`); a case never depends on the previous one.
- Wait on a condition with a timeout: `Ctn Find In Log With Timeout`, `Ctn Check ... With Timeout`, `Ctn Wait For ...`. Use `Sleep` only when the product itself defines a delay that must elapse, with a comment saying which.
- Every assertion carries a message that says what was expected (`Should Be True    ${result}    <message>`).
- Do not grep a log line that is not stable on purpose; when a test greps a log message, changing that message changes the test in the same pull request.

## Keywords

- Python keywords live in `tests/resources/<Component>.py` (`Common.py`, `Engine.py`, `Broker.py`, `Agent.py`...). A function `ctn_<name>` is called `Ctn <Name>` from Robot. Every new keyword has the `ctn_` prefix.
- Every function and method of the Python modules of `tests/resources/`, keyword or not (helpers, classes such as `DbConf` in `db_conf.py`), has a docstring: what it does, its arguments, and what it returns when it returns something. A function that is added or changed gets one; the existing ones are completed when they are touched.
- Look for an existing keyword before writing one; extend it with an optional argument rather than duplicating it.
- A keyword that waits takes a `timeout` argument in seconds and returns a boolean; the test asserts on it.
- Robot-level shared keywords and variables go to `tests/resources/*.resource`.
