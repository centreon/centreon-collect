# Engine macros

<!-- TOC -->
* [Engine macros](#engine-macros)
  * [Using macros](#using-macros)
    * [What is a macro?](#what-is-a-macro)
    * [Kinds of macros](#kinds-of-macros)
    * [Where are macros replaced?](#where-are-macros-replaced)
    * [Targeting another object or a group](#targeting-another-object-or-a-group)
    * [Macros inside macros](#macros-inside-macros)
    * [Special characters](#special-characters)
    * [Encrypted values](#encrypted-values)
    * [Macros in the environment of the command](#macros-in-the-environment-of-the-command)
    * [Event and problem identifiers](#event-and-problem-identifiers)
  * [Macro catalogue](#macro-catalogue)
    * [Host](#host)
    * [Host group](#host-group)
    * [Service](#service)
    * [Service group](#service-group)
    * [Contact](#contact)
    * [Contact group](#contact-group)
    * [Notification](#notification)
    * [Date and time](#date-and-time)
    * [Totals](#totals)
    * [Poller values](#poller-values)
  * [Internals](#internals)
  * [1. The `macro_context` context](#1-the-macro_context-context)
  * [2. Context setup by the caller](#2-context-setup-by-the-caller)
  * [3. Evaluating a macro](#3-evaluating-a-macro)
    * [Syntax, case by case](#syntax-case-by-case)
  * [4. Values, caches and recomputations](#4-values-caches-and-recomputations)
    * [The scope of a contact for the `$TOTAL*$` macros](#the-scope-of-a-contact-for-the-total-macros)
    * ["Unhandled" problems](#unhandled-problems)
  * [5. Code layout](#5-code-layout)
  * [6. Tests](#6-tests)
  * [7. Measures](#7-measures)
    * [7.1 Standard macros, by family](#71-standard-macros-by-family)
    * [7.2 Other forms, costly macros and full paths](#72-other-forms-costly-macros-and-full-paths)
    * [7.3 Reading](#73-reading)
  * [8. Possible evolution: constraining macro names](#8-possible-evolution-constraining-macro-names)
    * [Current situation](#current-situation)
    * [The proposal](#the-proposal)
    * [What it would bring](#what-it-would-bring)
    * [What it would not bring](#what-it-would-not-bring)
    * [Before deciding](#before-deciding)
<!-- TOC -->

This document describes how `Engine` replaces macros (`$HOSTNAME$`, `$SERVICESTATE$`, `$CONTACTEMAIL$`, `$ARG1$`, `$_HOSTFOO$`…) in the command lines of checks, notifications and event handlers. The first two parts are for users: what can be written, and the list of macros. The third one describes the implementation, in `engine/macros/`.

## Using macros

### What is a macro?

A macro is a name between two `$`, such as `$HOSTADDRESS$`, written in a command. Just before running the command, `Engine` replaces each macro with its value. With the `check_ping` command defined by:

```
command_line  $USER1$/check_icmp -H $HOSTADDRESS$ -w $ARG1$ -c $ARG2$
```

and a host with address `10.0.0.1` calling it as `check_ping!200,20%!500,60%`, `Engine` runs:

```
/usr/lib64/nagios/plugins/check_icmp -H 10.0.0.1 -w 200,20% -c 500,60%
```

Macro names are case sensitive: `$hostaddress$` is not `$HOSTADDRESS$`.

### Kinds of macros

| Kind | Examples | Where the value comes from |
|---|---|---|
| standard macros | `$HOSTADDRESS$`, `$SERVICESTATE$`, `$CONTACTEMAIL$`, `$DATE$` | computed by `Engine` from the configuration and the current state of the objects (see the [catalogue](#macro-catalogue)) |
| resource macros | `$USER1$`, `$CENTREONPLUGINS$` | the resource file (`resource_file`), one `$NAME$=value` line per macro |
| custom macros | `$_HOSTSNMPCOMMUNITY$`, `$_SERVICECRITICAL$`, `$_CONTACTPHONE$` | a `_NAME` variable declared on the host, the service or the contact |
| arguments | `$ARG1$` … `$ARG32$` | the arguments of the command, after the `!` |

**Resource macros.** They are used for paths (`$USER1$=/usr/lib64/nagios/plugins`) and for secrets (passwords, SNMP communities) that should not appear in the configuration of the objects. Their name is free: `$USER1$` as well as `$CENTREONPLUGINS$`. An undefined `$USERn$` macro is an empty string; any other undefined macro is an unknown macro (see [Special characters](#special-characters)). The file is read again at each reload of `Engine`.

**Custom macros.** A `_SNMPCOMMUNITY` variable declared on a host gives the `$_HOSTSNMPCOMMUNITY$` macro: the `_HOST`, `_SERVICE` or `_CONTACT` prefix says which object to look at, and the rest is the name of the variable, without its `_`. They are inherited from templates like the other attributes. The variable name is case sensitive. If the object does not have the variable, the macro is unknown.

**Arguments.** The command of a host or a service is written `name!arg1!arg2…`: `$ARG1$` is `arg1`, `$ARG2$` is `arg2`, and so on, 32 arguments at most. A `\` before a `!` keeps it inside the argument. A missing argument is an empty string. The notification commands of a contact have no arguments: their `$ARGn$` macros are empty.

### Where are macros replaced?

Macros are replaced in the command lines of host and service checks, notifications, event handlers and OCSP/OCHP commands. Each command has its **context**: the objects the macros without argument are about.

| Command | Context objects |
|---|---|
| host check | the host |
| service check | the service and its host |
| event handler, OCSP, OCHP | the host, and the service for a service |
| notification | the host, the service for a service, and the notified contact; the command is run once per contact |

The context also holds a default group and contact: `$HOSTGROUPALIAS$` is about the first group of the host, `$CONTACTEMAIL$` in a check about the first contact of the object. "First" here means "any of them": these macros are only reliable if the object has a single group or a single contact.

A macro that makes no sense in the context is an empty string: `$SERVICESTATE$` in a host check, `$NOTIFICATIONTYPE$` outside a notification.

The event handlers of a host or service monitored by the CMA agent are run by the agent, not by `Engine`. `Engine` replaces their macros when it sends the configuration to the agent, except `$HOSTSTATE$`, `$HOSTSTATETYPE$` and `$HOSTATTEMPT$` (host), `$SERVICESTATE$`, `$SERVICESTATETYPE$` and `$SERVICEATTEMPT$` (service): their value is only known when the event handler fires, so the agent replaces them.

Two limits: only the state macros of the object are left to the agent, so `$HOSTSTATE$` in the event handler of a service keeps the value it had when the configuration was sent; and these macros must be written in the command line itself. Passed as an argument (`ehsvc!$SERVICESTATE$` with a command `script $ARG1$`), they lose their `$` when `$ARG1$` is cleaned, and the agent receives `script SERVICESTATE`.

The notes and URLs (`notes`, `notes_url`, `action_url`) of hosts, services and their groups are not commands: their macros are replaced when they are read through `$HOSTNOTES$`, `$SERVICENOTESURL$`, etc.

### Targeting another object or a group

A standard or custom macro may take one or two arguments, separated by `:`, to be about another object than the one of the context:

| Form | Value | Example |
|---|---|---|
| `$X$` | the context object | `$HOSTSTATE$` |
| `$X:host$` | the named host (host macros) | `$HOSTSTATE:srv-db$` |
| `$X:host:service$` | the named service (service macros) | `$SERVICESTATE:srv-db:mysql$` |
| `$X::service$` | the named service of the context host | `$SERVICESTATE::mysql$` |
| `$X:contact$` | the named contact (contact macros) | `$CONTACTEMAIL:jdoe$` |
| `$X:group:separator$` | the value of each member of the group, separated by `separator` | `$HOSTADDRESS:hg-web:,$` |
| `$X:group$` | the named group (group macros) | `$HOSTGROUPALIAS:hg-web$` |

The group form works with host groups for host macros, service groups for service macros, and contact groups for contact macros. Members come in no particular order, and empty values are skipped. For a service macro, `$X:a:b$` first designates the service `b` of the host `a`; if it does not exist, the service group `a` with the separator `b`.

Macros without object (date and time, totals, notification, poller values) ignore their arguments, except `$ISVALIDTIME$` and `$NEXTVALIDTIME$`, which take a timeperiod. Resource macros and `$ARGn$` accept no argument: with an argument, they are an empty string.

An object that does not exist, or a wrong form, gives an empty string. The reason is written at `debug` level in the `macros` log of `Engine`.

### Macros inside macros

A value may itself contain macros. Depending on where it is, these macros are replaced or copied as is:

| The value of… | Its macros are… |
|---|---|
| an argument (`check_foo!$_HOSTPORT$`) | replaced, once, before the command line |
| a custom macro (`$_HOSTURL$`) | replaced, on two levels at most |
| notes and URLs (`$HOSTNOTES$`, `$SERVICEACTIONURL$`…) | replaced, on two levels at most |
| a resource macro (`$USER1$`) | copied as is |
| `$ARGn$` in the command line | already replaced when the argument was read; the result is not read again |
| any other macro (check output, alias, address…) | copied as is |

**Arguments.** Each argument is read before the command line, and its macros are replaced there: `check_http!$_HOSTPORT$` gives `$ARG1$` = `8080`. In the command line, `$ARG1$` inserts this result without reading it again.

**Custom macros.** The value of a custom macro is read again, with the same context: with `_URL` = `http://$HOSTADDRESS$:$_HOSTPORT$/` on the host, `$_HOSTURL$` gives `http://10.0.0.1:8080/`. It may contain standard macros, other custom macros (of the host, the service or the contact of the context), resource macros and `$ARGn$`.

This reading stops at the **second level** of nested custom macros. With, on a host:

| Variable | Value |
|---|---|
| `_TOP` | `$_HOSTMID$` |
| `_MID` | `$_HOSTDEEP$` |
| `_DEEP` | `$HOSTNAME$` |

`$_HOSTTOP$` is `$HOSTNAME$`, literally: the value of `_TOP` is read again (level 1), the one of `_MID` too (level 2), but the one of `_DEEP` is copied without being read. With only `_MID` and `_DEEP`, `$_HOSTMID$` does give the host name. This limit also prevents a variable that quotes itself from looping forever.

In the value of a custom macro, a `$…$` that is not a known macro is **kept as is**, whereas it disappears from a command line. A filter such as `name in ('MSSQL$SIG','MSSQL$RH')` thus goes through untouched. To make an unknown macro disappear anyway, write it `{{$X$}}` (see [Special characters](#special-characters)).

**Notes and URLs.** They are read again the same way, on two levels: `notes_url` = `http://wiki/$HOSTNAME$` gives the URL of the host, and notes that quote one another stop at the second level.

**Resource macros and other values.** Their value is never read again. If `$USER9$=$HOSTADDRESS$`, `$USER9$` gives the text `$HOSTADDRESS$`, not the address, also when `$USER9$` is quoted in a custom macro. Likewise, a `$` in the output of a check triggers nothing.

### Special characters

| Written | Result |
|---|---|
| `$$` | a literal `$` |
| `$X$` with `X` unknown | nothing in a command line; `$X$` kept as is in the value of a custom macro |
| `{{$X$}}` | the value of `X`, or nothing if `X` is unknown, wherever it is |
| a `$` without a closing `$` | kept as is, with the end of the line |

Before being inserted, some values are **cleaned**: the control characters and those of `illegal_macro_output_chars` (by default `` `~$&|'"<> ``) are removed. This is always the case for check outputs and perfdata (`$HOSTOUTPUT$`, `$LONGSERVICEOUTPUT$`…) and for the author and comment of notifications. In notifications, event handlers and OCSP/OCHP commands, all values are cleaned. In a check, only outputs and perfdata are.

### Encrypted values

If `Engine` has a decryption key (file `/etc/centreon-engine/engine-context.json`), a macro value starting with `encrypt::` is decrypted before being inserted, and the `raw::` prefix is removed. This applies to all macros, in practice to resource macros and custom macros holding passwords. Without a key, these values are inserted as is.

### Macros in the environment of the command

With `enable_environment_macros=1`, `Engine` also passes the macros to the command it runs, as environment variables prefixed with `NAGIOS_`: `NAGIOS_HOSTNAME`, `NAGIOS_ARG1`, `NAGIOS__HOSTSNMPCOMMUNITY`… These values are not read again: a custom macro keeps its `$…$` there. With `use_large_installation_tweaks`, the `$TOTAL*$` totals are only there if they were already computed for the command.

### Event and problem identifiers

`$HOSTEVENTID$`, `$LASTHOSTEVENTID$`, `$SERVICEEVENTID$`, `$LASTSERVICEEVENTID$`, `$HOSTPROBLEMID$`, `$LASTHOSTPROBLEMID$`, `$SERVICEPROBLEMID$` and `$LASTSERVICEPROBLEMID$` read four identifiers carried by each host and each service. These macros are their only use: no logic of `Engine`, nothing in `Broker` or in the database depends on them (the `Engine` RPC and `status.dat` only expose them).

- An **event** is a state change, soft or hard. At each one, `last_event_id` takes the former `current_event_id` and `current_event_id` takes `next_event_id++`.
- A **problem** goes from leaving OK/UP to coming back to OK/UP, whatever the changes in between (WARNING ↔ CRITICAL). When leaving OK/UP, `current_problem_id` takes `next_problem_id++`; on recovery, `last_problem_id` takes `current_problem_id` and `current_problem_id` goes back to 0. A notification script uses `$SERVICEPROBLEMID$` to tell a new problem from an ongoing one, and `$LASTSERVICEPROBLEMID$` on recovery to know which problem is closed.

All start at 0. A first result equal to the initial state (OK by default) is not a state change and leaves them at 0. Example on a single service, with no other resource changing state meanwhile:

| Result | `current_event_id` | `last_event_id` | `current_problem_id` | `last_problem_id` |
|---|---|---|---|---|
| start | 0 | 0 | 0 | 0 |
| OK | 0 | 0 | 0 | 0 |
| CRITICAL | **1** | 0 | **1** | 0 |
| WARNING | **2** | 1 | 1 | 0 |
| OK | **3** | 2 | **0** | **1** |
| CRITICAL | **4** | 3 | **2** | 1 |

`next_event_id` and `next_problem_id` are **poller-wide** counters, shared by all its hosts and services, starting at 1: the identifiers of a resource increase, with gaps. They are unique per poller, not across the platform.

`retention.dat` saves both counters (`program` section) and the four identifiers of each resource, and reads them back at startup. The notification identifier (`$HOSTNOTIFICATIONID$`, `$SERVICENOTIFICATIONID$`) follows the same path: its counter is saved as `next_notification_id`.

## Macro catalogue

The `LAST*` and `*STARTTIME` dates are Unix timestamps (seconds since 1970). Execution times and latencies are in seconds, with three decimals. Macros marked "cleaned" always are (see [Special characters](#special-characters)).

### Host

Forms: `$X$`, `$X:host$`, `$X:host group:separator$`.

| Macro | Value |
|---|---|
| `$HOSTNAME$` | host name |
| `$HOSTDISPLAYNAME$` | display name |
| `$HOSTALIAS$` | alias |
| `$HOSTADDRESS$` | address |
| `$HOSTID$` | numeric identifier |
| `$HOSTTIMEZONE$` | time zone of the host |
| `$HOSTSTATE$`, `$HOSTSTATEID$` | current state: `UP`, `DOWN`, `UNREACHABLE`; `0`, `1`, `2` |
| `$LASTHOSTSTATE$`, `$LASTHOSTSTATEID$` | previous state, same values |
| `$HOSTSTATETYPE$` | `HARD` or `SOFT` |
| `$HOSTATTEMPT$`, `$MAXHOSTATTEMPTS$` | current attempt, maximum number of attempts |
| `$HOSTOUTPUT$` | output of the last check, first line (cleaned) |
| `$LONGHOSTOUTPUT$` | following lines of the output (cleaned) |
| `$HOSTPERFDATA$` | perfdata of the last check (cleaned) |
| `$HOSTCHECKCOMMAND$` | configured check command, with its arguments (`name!arg1!…`) |
| `$HOSTCHECKTYPE$` | `ACTIVE` or `PASSIVE` |
| `$HOSTEXECUTIONTIME$`, `$HOSTLATENCY$` | execution time and latency of the last check |
| `$HOSTDURATION$`, `$HOSTDURATIONSEC$` | time spent in the current state: `1d 2h 3m 4s`; in seconds |
| `$HOSTDOWNTIME$` | number of ongoing downtimes (0 outside a downtime) |
| `$HOSTPERCENTCHANGE$` | state change percentage (flapping), two decimals |
| `$LASTHOSTCHECK$`, `$LASTHOSTSTATECHANGE$` | date of the last check, of the last state change |
| `$LASTHOSTUP$`, `$LASTHOSTDOWN$`, `$LASTHOSTUNREACHABLE$` | last date the host was in this state |
| `$HOSTGROUPNAME$` | name of the first group of the host |
| `$HOSTGROUPNAMES$` | names of all its groups, separated by commas |
| `$HOSTPARENTS$`, `$HOSTCHILDREN$` | names of the parents, of the children, separated by commas |
| `$HOSTNOTES$`, `$HOSTNOTESURL$`, `$HOSTACTIONURL$` | notes and URLs, with their macros replaced |
| `$HOSTNOTIFICATIONNUMBER$` | number of the current notification of the problem |
| `$HOSTNOTIFICATIONID$` | identifier of the last notification |
| `$HOSTEVENTID$`, `$LASTHOSTEVENTID$`, `$HOSTPROBLEMID$`, `$LASTHOSTPROBLEMID$` | see [Event and problem identifiers](#event-and-problem-identifiers) |
| `$TOTALHOSTSERVICES$` | number of services of the host |
| `$TOTALHOSTSERVICESOK$`, `…WARNING$`, `…UNKNOWN$`, `…CRITICAL$` | number of services of the host in this state |
| `$_HOSTname$` | custom variable `_name` of the host |

`$HOSTGROUPNAME$` and `$HOSTGROUPNAMES$` are host macros: `$HOSTGROUPNAME:srv-db$` gives the first group of the host `srv-db`, not the group `srv-db`.

### Host group

Forms: `$X$` (first group of the context host), `$X:group$`.

| Macro | Value |
|---|---|
| `$HOSTGROUPALIAS$` | alias of the group |
| `$HOSTGROUPMEMBERS$` | names of the member hosts, separated by commas |
| `$HOSTGROUPNOTES$`, `$HOSTGROUPNOTESURL$`, `$HOSTGROUPACTIONURL$` | notes and URLs of the group, with their macros replaced |

### Service

Forms: `$X$`, `$X::service$`, `$X:host:service$`, `$X:service group:separator$`.

| Macro | Value |
|---|---|
| `$SERVICEDESC$` | description (name) of the service |
| `$SERVICEDISPLAYNAME$` | display name |
| `$SERVICEID$` | numeric identifier |
| `$SERVICETIMEZONE$` | time zone of the service |
| `$SERVICESTATE$`, `$SERVICESTATEID$` | current state: `OK`, `WARNING`, `CRITICAL`, `UNKNOWN`; `0`, `1`, `2`, `3` |
| `$LASTSERVICESTATE$`, `$LASTSERVICESTATEID$` | previous state, same values |
| `$SERVICESTATETYPE$` | `HARD` or `SOFT` |
| `$SERVICEATTEMPT$`, `$MAXSERVICEATTEMPTS$` | current attempt, maximum number of attempts |
| `$SERVICEISVOLATILE$` | `1` if the service is volatile, `0` otherwise |
| `$SERVICEOUTPUT$` | output of the last check, first line (cleaned) |
| `$LONGSERVICEOUTPUT$` | following lines of the output (cleaned) |
| `$SERVICEPERFDATA$` | perfdata of the last check (cleaned) |
| `$SERVICECHECKCOMMAND$` | configured check command, with its arguments |
| `$SERVICECHECKTYPE$` | `ACTIVE` or `PASSIVE` |
| `$SERVICEEXECUTIONTIME$`, `$SERVICELATENCY$` | execution time and latency of the last check |
| `$SERVICEDURATION$`, `$SERVICEDURATIONSEC$` | time spent in the current state: `1d 2h 3m 4s`; in seconds |
| `$SERVICEDOWNTIME$` | number of ongoing downtimes |
| `$SERVICEPERCENTCHANGE$` | state change percentage (flapping), two decimals |
| `$LASTSERVICECHECK$`, `$LASTSERVICESTATECHANGE$` | date of the last check, of the last state change |
| `$LASTSERVICEOK$`, `$LASTSERVICEWARNING$`, `$LASTSERVICEUNKNOWN$`, `$LASTSERVICECRITICAL$` | last date the service was in this state |
| `$SERVICEGROUPNAME$` | name of the first group of the service |
| `$SERVICEGROUPNAMES$` | names of all its groups, separated by commas |
| `$SERVICENOTES$`, `$SERVICENOTESURL$`, `$SERVICEACTIONURL$` | notes and URLs, with their macros replaced |
| `$SERVICENOTIFICATIONNUMBER$` | number of the current notification of the problem |
| `$SERVICENOTIFICATIONID$` | identifier of the last notification |
| `$SERVICEEVENTID$`, `$LASTSERVICEEVENTID$`, `$SERVICEPROBLEMID$`, `$LASTSERVICEPROBLEMID$` | see [Event and problem identifiers](#event-and-problem-identifiers) |
| `$_SERVICEname$` | custom variable `_name` of the service |

### Service group

Forms: `$X$` (first group of the context service), `$X:group$`.

| Macro | Value |
|---|---|
| `$SERVICEGROUPALIAS$` | alias of the group |
| `$SERVICEGROUPMEMBERS$` | members, as `host1,service1,host2,service2…` |
| `$SERVICEGROUPNOTES$`, `$SERVICEGROUPNOTESURL$`, `$SERVICEGROUPACTIONURL$` | notes and URLs of the group, with their macros replaced |

### Contact

Forms: `$X$`, `$X:contact$`, `$X:contact group:separator$`.

| Macro | Value |
|---|---|
| `$CONTACTNAME$` | contact name |
| `$CONTACTALIAS$` | alias |
| `$CONTACTEMAIL$` | email address |
| `$CONTACTPAGER$` | pager (phone) |
| `$CONTACTADDRESS1$` … `$CONTACTADDRESS6$` | additional addresses `address1` … `address6` |
| `$CONTACTTIMEZONE$` | time zone of the contact |
| `$CONTACTGROUPNAME$` | name of the first group of the contact |
| `$CONTACTGROUPNAMES$` | names of all its groups, separated by commas |
| `$_CONTACTname$` | custom variable `_name` of the contact |

### Contact group

Forms: `$X$` (first group of the context contact), `$X:group$`.

| Macro | Value |
|---|---|
| `$CONTACTGROUPALIAS$` | alias of the group |
| `$CONTACTGROUPMEMBERS$` | names of the member contacts, separated by commas |

### Notification

Empty outside a notification. No argument.

| Macro | Value |
|---|---|
| `$NOTIFICATIONTYPE$` | `PROBLEM`, `RECOVERY`, `ACKNOWLEDGEMENT`, `FLAPPINGSTART`, `FLAPPINGSTOP`, `FLAPPINGDISABLED`, `DOWNTIMESTART`, `DOWNTIMEEND`, `DOWNTIMECANCELLED` or `CUSTOM` |
| `$NOTIFICATIONNUMBER$` | number of the notification for this problem |
| `$NOTIFICATIONISESCALATED$` | `1` if the notification is escalated, `0` otherwise |
| `$NOTIFICATIONRECIPIENTS$` | names of all the notified contacts, separated by commas |
| `$NOTIFICATIONAUTHOR$` | author of the acknowledgement, the downtime or the custom notification (cleaned) |
| `$NOTIFICATIONAUTHORNAME$`, `$NOTIFICATIONAUTHORALIAS$` | name and alias of the contact whose name or alias is the author, empty otherwise (cleaned) |
| `$NOTIFICATIONCOMMENT$` | comment of the acknowledgement, the downtime or the custom notification (cleaned) |

### Date and time

Computed when the macro is replaced. `$SHORTDATETIME$` and `$DATE$` follow `date_format` of the configuration (`us`, `euro`, `iso8601`, `strict-iso8601`).

| Macro | Value |
|---|---|
| `$LONGDATETIME$` | date and time, long format (`Fri Oct 13 00:30:28 CDT 2026`) |
| `$SHORTDATETIME$` | date and time, short format |
| `$DATE$`, `$TIME$` | date only; time only (`HH:MM:SS`) |
| `$TIMET$` | Unix timestamp |
| `$ISVALIDTIME:period[:t]$` | `1` if the instant `t` (timestamp, now by default) is in the timeperiod `period`, `0` otherwise |
| `$NEXTVALIDTIME:period[:t]$` | next valid instant of the timeperiod from `t`, formatted as `$TIME$`; the instant 0 if the period has none |

### Totals

Counted over the hosts and services of the **context contact** (those it is a contact for, directly or through a group), or of the whole poller if there is no contact. No argument. An UP host or an OK service is only counted if it has already been checked. A problem is **unhandled** (`UNHANDLED`) unless the resource is in downtime, acknowledged, or its active checks are disabled; the problem of a service whose host is DOWN or UNREACHABLE is considered handled.

| Macro | Value |
|---|---|
| `$TOTALHOSTSUP$`, `$TOTALHOSTSDOWN$`, `$TOTALHOSTSUNREACHABLE$` | number of hosts in this state |
| `$TOTALHOSTSDOWNUNHANDLED$`, `$TOTALHOSTSUNREACHABLEUNHANDLED$` | among them, the unhandled problems |
| `$TOTALHOSTPROBLEMS$`, `$TOTALHOSTPROBLEMSUNHANDLED$` | DOWN or UNREACHABLE hosts; among them, unhandled |
| `$TOTALSERVICESOK$`, `$TOTALSERVICESWARNING$`, `$TOTALSERVICESCRITICAL$`, `$TOTALSERVICESUNKNOWN$` | number of services in this state |
| `$TOTALSERVICESWARNINGUNHANDLED$`, `$TOTALSERVICESCRITICALUNHANDLED$`, `$TOTALSERVICESUNKNOWNUNHANDLED$` | among them, the unhandled problems |
| `$TOTALSERVICEPROBLEMS$`, `$TOTALSERVICEPROBLEMSUNHANDLED$` | WARNING, CRITICAL or UNKNOWN services; among them, unhandled |

### Poller values

The same for every command. No argument.

| Macro | Value |
|---|---|
| `$POLLERNAME$`, `$POLLERID$` | name and identifier of the poller |
| `$ADMINEMAIL$`, `$ADMINPAGER$` | `admin_email` and `admin_pager` of the configuration |
| `$MAINCONFIGFILE$` | path of `centengine.cfg` |
| `$RESOURCEFILE$` | path of the first resource file |
| `$COMMANDFILE$` | path of the external command file |
| `$LOGFILE$`, `$STATUSDATAFILE$`, `$RETENTIONDATAFILE$` | paths of the log, of `status.dat`, of `retention.dat` |
| `$TEMPFILE$`, `$TEMPPATH$` | `/tmp/centengine.tmp`, `/tmp` |
| `$HOSTPERFDATAFILE$`, `$SERVICEPERFDATAFILE$` | always empty: `Engine` writes no perfdata files |
| `$PROCESSSTARTTIME$` | date `Engine` started |
| `$EVENTSTARTTIME$` | date `Engine` started processing events |

## Internals

The numbered sections below describe the implementation, for developers.

## 1. The `macro_context` context

An evaluation always happens in a **context**, `macro_context`
(`macros/macro_context.hh`). Each caller declares its own, as a local
variable: there is no global context, and nothing carries over from one
evaluation to the next. The context holds:

- `argv`: the values of `$ARG1$`…`$ARG32$` of the current command;
- the **context objects** `host_ptr`, `service_ptr`, `contact_ptr`,
  `hostgroup_ptr`, `servicegroup_ptr`, `contactgroup_ptr`: the objects the
  macros without argument are about;
- `notification`: the values of the current notification
  (`notification_values`), only set while a notification is sent:
  - `type`, `number`, `is_escalated`;
  - `recipients`, `author`, `author_name`, `author_alias`, `comment`;
- two **caches**: `summary` for the 16 `$TOTAL*$` macros, and
  `host_services` for the 5 `$TOTALHOSTSERVICES*$` macros of the context
  host.

The `set_host()`, `set_service()` and `set_contact()` methods set an object
and what follows from it:

| Method | Effect |
|---|---|
| `set_host(hst)` | `host_ptr` = the host; `hostgroup_ptr` = its first host group; `contact_ptr` and `contactgroup_ptr` = its first contact and its first contact group, if it has some; clears the `host_services` cache |
| `set_service(svc)` | `service_ptr` = the service; `servicegroup_ptr` = its first service group; `contact_ptr` and `contactgroup_ptr` = its first contact and its first contact group, if it has some |
| `set_contact(cntct)` | `contact_ptr` = the contact; `contactgroup_ptr` = its first group; clears the `summary` cache, since the `$TOTAL*$` macros depend on the contact |

The "first" group or contact is read from a hash table: it is any of them.

## 2. Context setup by the caller

| Caller | Context set |
|---|---|
| host check (`checker.cc`, `host::get_check_command_line()`) | `set_host` |
| service check (`service::get_check_command_line()`) | `set_host` + `set_service` |
| event handlers, OCSP and OCHP (`sehandlers.cc`, `service.cc`) | `set_host`, plus `set_service` for a service |
| notification (`notification::execute()`, `notification.cc`) | `set_host` of the resource, plus `set_service` for a service, then `notification`, then `set_contact` for **each** contact |
| connector (`applier/connector.cc`) | nothing: only the macros without object are useful |
| commands sent to the CMA agent (`modules/opentelemetry/src/conf_helper.cc`) | one context per object: `set_host`, plus `set_service` for a service; for the event handlers, the state macros are added to `kept_macros` |

Then `set_arguments()` splits the configured command, `check_foo!arg1!arg2`,
on `!` (`macros::split_arguments()`: the name is skipped, `\` escapes the
next character, at most 32 arguments), **evaluates the macros of each
argument** and stores the result in `argv`. The command line itself is
evaluated afterwards, by `macros::process_macros()` (directly, or through
`command::process_cmd()`), and that is where `$ARGn$` is replaced.

The notification commands of a contact have no arguments: they are
configured by their name only. Their `$ARGn$` macros are thus empty.

With `enable_environment_macros`, the `raw` and `raw_v2` connectors also export all the macros of the table to
the environment of the command (`NAGIOS_HOSTNAME`…), with the custom
variables of the host, the service and the contact. With
`use_large_installation_tweaks`, the `$TOTAL*$` macros are only exported when
they are already cached.

## 3. Evaluating a macro

`macros::process_macros()` (`macros/process.cc`) walks the line: `$$` gives a
`$`, a `$` without its closing `$` is kept with the end of the line, and each `$…$` or `{{$…$}}` is
given to `macros::value()` (`macros/resolve.cc`). The name is split
on `:` into at most three parts, `NAME:arg1:arg2`:

- without argument, the macro is about the **context** object;
- with `arg1` only, it is an **on-demand** macro on the named object
  (`$HOSTSTATE:srv1$`, `$SERVICESTATE:srv1:ping$`);
- with `arg1` and `arg2`, it is a **concatenation over a group**, `arg2`
  being the separator (`$HOSTSTATE:hg_web:,$`). For services, `arg1:arg2` is
  first looked up as a host/service pair, then as a service group and a
  separator.

The macros with an id (`MACRO_HOSTNAME`…) are described by a **descriptors
table** (`macros/descriptors.cc`). `find_descriptor()` looks the macro name
up in it: if it is there, `table_value()` computes the value from the
descriptor; otherwise, `variable_name_value()` handles the macros whose
name is not fixed, so that they cannot be in the table (`$ARGn$`,
`$CONTACTADDRESSn$`, custom variables, user macros such as `$USERn$`). A descriptor gives the name of the macro,
its **family**, whether its value must be cleaned, and the function computing
this value on an object (the *getter*). The family tells what the macro is
about, hence how to find the object.

```mermaid
flowchart TD
    A["process_macros(line)"] --> B{"token $…$"}
    B -->|"$$"| B1["literal « $ »"]
    B -->|"$NAME:arg1:arg2$"| C["value()<br/>split on « : »"]

    C --> D{"find_descriptor(NAME)<br/>is NAME in the<br/>descriptors table?"}
    D -->|"yes: macro of the table"| E["table_value()<br/>by the family of the descriptor"]
    D -->|"no: variable name"| F{"variable_name_value()<br/>prefix"}

    F -->|"ARGn"| F1["argv[n-1]<br/>(already evaluated by set_arguments)"]
    F -->|"CONTACTADDRESSn"| R1
    F -->|"_HOST… _SERVICE… _CONTACT…"| R1
    F -->|"user macro<br/>($USERn$, $NAME$…)"| F5["users() of the configuration<br/>(resource file)"]
    F -->|otherwise| F6["unknown macro: empty value"]

    E -->|"host, service, contact,<br/>groups"| R1{"resolve()<br/>arguments"}
    E -->|"date/time"| P3["current time, or<br/>$ISVALIDTIME:tp:t$ / $NEXTVALIDTIME:tp:t$"]
    E -->|"notification"| P1["mac.notification"]
    E -->|"static"| P2["read from the configuration<br/>or the state of Engine"]
    E -->|"summary $TOTAL*$"| P4["summary cache empty?<br/>→ counting, filtered by contact_ptr,<br/>the 16 counters are cached"]

    R1 -->|none| R2["context object"]
    R1 -->|arg1| R3["object looked up by name"]
    R1 -->|"arg1 + separator"| R4["each member of the group,<br/>non empty values joined<br/>by the separator"]
    R2 --> S["getter on the object<br/>(custom variable, address n…)"]
    R3 --> S
    R4 --> S

    S --> Z["decryption: « encrypt::… » decrypted,<br/>« raw::… » without its prefix"]
    P1 --> Z
    P2 --> Z
    P3 --> Z
    P4 --> Z
    F1 --> Z
    F5 --> Z
    Z --> Z2["illegal characters removed<br/>if the caller asks for it<br/>or if the descriptor requires it"]
    Z2 --> A
```

**Cleaning** removes the ASCII control characters and the
`illegal_output_chars` of the configuration. The caller asks for it with
`STRIP_ILLEGAL_MACRO_CHARS` (notifications, event handlers, OCSP/OCHP), and
some macros always require it: the outputs and perfdata of the checks, the
author and the comment of the notifications.

A macro that cannot be resolved (`value()` returns `std::nullopt`) disappears from the line, unless `macro_context::custom_macro_depth` is positive, that is in the value of a custom macro being expanded: it is copied there as is. The `{{$X$}}` form always disappears.

A macro whose name is in `macro_context::kept_macros` is not resolved: its tag, `$X$` or `{{$X$}}`, is copied as is, without cleaning. In an argument, the tag is kept by `set_arguments()`, but the value of `$ARGn$` is then cleaned like the others and loses its `$`. Only `conf_helper.cc` fills this set, for the state macros the CMA agent resolves itself.

Two families read their value again with `process_macros()`, in the same context: the custom variables (`custom_variable_value()`, counter `custom_macro_depth`, limit `MAX_CUSTOM_MACRO_RECURSION_DEPTH` = 2) and the notes and URLs (`recursive_string()`, counter `notes_macro_depth`, limit `MAX_NOTES_MACRO_RECURSION_DEPTH` = 2). Each level is counted by a `depth_guard`, which decrements even if an exception is thrown. Beyond the limit, the value is returned without being read again. No other value is read again: neither the value of a user macro, nor the one of `$ARGn$` (already evaluated by `set_arguments()`).

### Syntax, case by case

The configuration forbids empty names, so an empty argument never designates
a named object: it means "the context object", or it is an error. An error
gives an empty value, and its cause is logged at `debug` level on the
`macros` logger.

In the tables, `X` stands for the name of the macro (`HOSTNAME`,
`CONTACTEMAIL`…). For example, `$HOSTNAME:hg_web:,$` gives the name of each
host of the `hg_web` group, separated by commas.

**Host and contact macros** (`$HOSTNAME$`, `$CONTACTEMAIL$`, `$_HOSTFOO$`,
`$_CONTACTFOO$`, `$CONTACTADDRESSn$`…)

| Form | Meaning |
|---|---|
| `$X$`, `$X::$` | the context object |
| `$X:name$` | the object `name` |
| `$X:group:sep$` | the members of the host or contact group `group`, values separated by `sep` |
| `$X::sep$` | error: the group name is missing |

**Service macros** (`$SERVICESTATE$`, `$_SERVICEFOO$`…)

| Form | Meaning |
|---|---|
| `$X$`, `$X::$` | the context service |
| `$X::desc$` | the service `desc` of the context host |
| `$X:host:desc$` | the service `desc` of the host `host` |
| `$X:group:sep$` | if no service `(group, sep)` exists: the members of the service group `group`, values separated by `sep` |
| `$X:host$` | error: a service description or a separator is expected |

**Group macros** (`$HOSTGROUPALIAS$`, `$SERVICEGROUPMEMBERS$`,
`$CONTACTGROUPALIAS$`…)

| Form | Meaning |
|---|---|
| `$X$` | the context group: the first group of the host, service or contact |
| `$X:group$` | the group `group`; `arg2` is ignored |

**Macros without object** (date and time, static, `$TOTAL*$`,
notification): the arguments are ignored, except for
`$ISVALIDTIME:period[:t]$` and `$NEXTVALIDTIME:period[:t]$`, where `t` is a
timestamp (the current time by default).

**`$ARGn$` and user macros** (`$USERn$`, `$CENTREONPLUGINS$`…): they take
no argument; with arguments, their value is empty.

In a group form, the members come in no particular order, and the empty
values are skipped.

## 4. Values, caches and recomputations

| Family | Where the value comes from | Lifetime |
|---|---|---|
| static (`$ADMINEMAIL$`, `$POLLERNAME$`…) | read from the configuration or the state of Engine, at each call | no caching |
| user macros (`$USERn$`, `$CENTREONPLUGINS$`…) | `users()` of the configuration (resource file), read at each call | no caching: a reload is taken into account at once |
| `$ARGn$` | `argv`, evaluated by `set_arguments()` | one command |
| notification (`$NOTIFICATIONTYPE$`…) | `notification`, filled by `notification::execute()` | one notification |
| host, service, contact, groups | getter on the object, **at each call** | no caching |
| `$TOTALHOSTSERVICES*$` | the services of the host; cached in `host_services` for the context host | until the next `set_host`; on another host (`$TOTALHOSTSERVICES:h2$`), computed at each call |
| summary `$TOTAL*$` (16 macros) | the hosts and services of the context contact, or of the whole poller without contact; cached in `summary` | until the next `set_contact`, so computed again for each contact of a notification |
| date/time | computed at each call | none |
| `$_HOST…$`, `$_SERVICE…$`, `$_CONTACT…$` | custom variables of the object, at each call | none |

### The scope of a contact for the `$TOTAL*$` macros

With a contact in the context, the `$TOTAL*$` macros only count the hosts
and services it is a contact for, directly or through a contact group. Each
contact keeps the list of these objects (`contact::get_notified_objects()`)
and computes it again only when `notifier::contacts_version` has changed.
This version is incremented each time the contacts of the resources may
change:

- a resource is wired (`notifier::resolve_pointers()`);
- a resource leaves `host::hosts` or `service::services`, or is destroyed;
- the members of a contact group change, or a contact is removed;
- the configuration state is cleared.

The contact thus never reads a stale pointer. With 220,000 objects, the
`$TOTAL*$` macros of a contact go from about 9 ms to 15 µs.

### "Unhandled" problems

The `$TOTAL*UNHANDLED$` macros count a problem as unhandled unless the
resource is in downtime (`scheduled_downtime_depth > 0`), acknowledged, or
its active checks are disabled. The problem of a service whose host is DOWN
or UNREACHABLE is considered handled.

## 5. Code layout

The `engine/macros/` module has its own `CMakeLists.txt`.

| File | Content |
|---|---|
| `macro_context.{hh,cc}` | `macro_context`, `notification_values`, `set_host()`, `set_service()`, `set_contact()` |
| `defines.hh` | the `MACRO_*` ids, `MAX_COMMAND_ARGUMENTS`, `MAX_CUSTOM_MACRO_RECURSION_DEPTH`, `MAX_NOTES_MACRO_RECURSION_DEPTH`, `MACRO_ENV_VAR_PREFIX`, `STRIP_ILLEGAL_MACRO_CHARS`, the size of the caches |
| `descriptors.{hh,cc}` | the table of the macros with an id: `descriptor`, `find_descriptor()`, `all_descriptors()`, the getters and the formatting of the values |
| `resolve.{hh,cc}` | `value()`, `table_value()`: arguments, context, named or group object, other macros, decryption, cleaning |
| `summary.{hh,cc}` | `generate_summary_macros()`: the counting of the `$TOTAL*$` macros |
| `process.{hh,cc}` | `process_macros()`, `strip_illegal_macro_chars()` |

The module is an `OBJECT` library, `engine_macros`, whose objects go into
`cce_core`. The macros read the objects of the core (hosts, services,
contacts, configuration), and the core calls the macros: a static library
would need a link cycle, which CMake refuses when `cce_core` is shared.

`macro_context` and `notification_values` are in `com::centreon::engine`,
the functions of the module in `com::centreon::engine::macros`. The
constants of `defines.hh` are preprocessor macros.

To **add a macro with an id**: give it an id in `defines.hh` (and increase
`MACRO_X_COUNT`), then add its descriptor to the table, sorted by id (a
`static_assert` checks it). The golden file must then be regenerated (see
the next section).

## 6. Tests

The `MacroGolden.AllMacros` test (`engine/tests/macros/golden.cc`) compares
the evaluation of all the macros to a reference file,
`engine/tests/macros/golden.txt` (about 7,000 lines):

- each macro of the table, and the families outside the table, in 13 forms
  (`$X$`, `$X:h2$`, `$X:h2:s$`, `$X::s$`, `$X:hg:#$`…), in 3 contexts: no
  object, the notification of a host to a contact, the notification of a
  service to a contact;
- the cleaning of the characters, the timeperiods, and full check command
  lines.

The members of a group come in no particular order: the outputs of the group
forms and of the `*MEMBERS` macros are sorted before comparison.

To regenerate the reference, from `build/`:

```bash
MACROS_GOLDEN_UPDATE=1 tests/ut_engine --gtest_filter='MacroGolden.*'
```

A change of `golden.txt` must always be justified in the commit message: it
is a behavior change users can see.

The other macros tests are in `engine/tests/macros/pbmacro*.cc` (`Macro.*`).

## 7. Measures

The figures come from `macros_bench` (`engine/benchmark/macros.cc`):

- `RelWithDebInfo` build (`-O2`), development machine (22 cores, 4.5 GHz),
  process pinned to one core;
- poller with 1,000 hosts, 10,000 services and 100 contacts;
- value kept: median CPU time over 3 repetitions.

```bash
taskset -c 2 build/engine/benchmark/macros_bench --benchmark_repetitions=3 \
    --benchmark_report_aggregates_only=true
```

Two series are given:

- **before**: the code before the rework (commit `6fb3d8b20a`);
- **after**: the reworked code (commit `bc95675116`).

This is not an ABBA comparison, since the binary of before no longer exists:
a 5 to 6 % gap is not significant. To compare a new implementation, run the
same command on the same machine, alternating the two binaries.

### 7.1 Standard macros, by family

Each macro is evaluated alone (`$NAME$`), with a full context (host,
service, contact and notification set).

Before (the families were then those of the old handlers):

| Family | Macros | Min | Median | Max |
|---|---:|---:|---:|---:|
| host | 41 | 76 ns | 158 ns | 271 ns |
| service | 44 | 60 ns | 174 ns | 403 ns |
| contact | 5 | 68 ns | 76 ns | 150 ns |
| groups (hosts, services, contacts) | 18 | 71 ns | 128 ns | 271 ns |
| notification | 8 | 68 ns | 120 ns | 146 ns |
| static | 14 | 51 ns | 102 ns | 191 ns |
| date/time | 7 | 62 ns | 175 ns | 265 ns |
| summary `$TOTAL*$` (cached) | 16 | 93 ns | 104 ns | 190 ns |

After (families of the descriptors table):

| Family | Macros | Min | Median | Max |
|---|---:|---:|---:|---:|
| host | 47 | 38 ns | 47 ns | 122 ns |
| service | 40 | 38 ns | 48 ns | 215 ns |
| contact | 7 | 45 ns | 46 ns | 58 ns |
| groups (hosts, services, contacts) | 12 | 42 ns | 44 ns | 226 ns |
| notification | 8 | 38 ns | 47 ns | 102 ns |
| static | 16 | 36 ns | 47 ns | 77 ns |
| date/time | 7 | 48 ns | 164 ns | 274 ns |
| summary `$TOTAL*$` (cached) | 16 | 40 ns | 45 ns | 48 ns |

### 7.2 Other forms, costly macros and full paths

- `BM_Group/<macro>/<N>`: concatenation over a group of N members.
- `BM_SummaryComputed/0|1`: the 16 `$TOTAL*$` macros computed again (cache
  cleared), without then with contact filtering.
- `BM_Cleaning/0|1`: `$SERVICEOUTPUT$ $SERVICEPERFDATA$` without then with
  the cleaning of the characters.
- `BM_ServiceCheckCommand`, `BM_HostCheckCommand`: context, arguments and
  command line, as for a check.
- `BM_NotificationLine`: the default Centreon mail line, evaluated for one
  contact.

| Bench | Before | After |
|---|---:|---:|
| `BM_Other/ARG1` | 203 ns | 48 ns |
| `BM_Other/USER1` | 156 ns | 64 ns |
| `BM_Other/user_macro` | 175 ns | 68 ns |
| `BM_Other/custom_host` | 148 ns | 51 ns |
| `BM_Other/custom_service` | 161 ns | 51 ns |
| `BM_Other/custom_contact` | 162 ns | 54 ns |
| `BM_Other/CONTACTADDRESS1` | 159 ns | 53 ns |
| `BM_Other/unknown` | 149 ns | 50 ns |
| `BM_Other/dollar_escape` | 13 ns | 12 ns |
| `BM_Other/no_macro` | 31 ns | 53 ns |
| `BM_OnDemand/HOSTSTATE` | 85 ns | 63 ns |
| `BM_OnDemand/SERVICESTATE` | 85 ns | 80 ns |
| `BM_OnDemand/SERVICESTATE_current_host` | 84 ns | 71 ns |
| `BM_OnDemand/CONTACTEMAIL` | 85 ns | 64 ns |
| `BM_OnDemand/custom_host` | 140 ns | 65 ns |
| `BM_Group/HOSTNAME/10` | 1.05 µs | 230 ns |
| `BM_Group/HOSTNAME/100` | 9.31 µs | 1.58 µs |
| `BM_Group/HOSTNAME/1000` | 100 µs | 17.5 µs |
| `BM_Group/custom_host/10` | 271 ns | 288 ns |
| `BM_Group/custom_host/100` | 1.41 µs | 1.98 µs |
| `BM_Group/custom_host/1000` | 13 µs | 20.3 µs |
| `BM_Group/SERVICESTATE/10` | 312 ns | 245 ns |
| `BM_Group/SERVICESTATE/100` | 2.14 µs | 1.44 µs |
| `BM_Group/SERVICESTATE/1000` | 25 µs | 14.6 µs |
| `BM_Group/CONTACTEMAIL/10` | 303 ns | 295 ns |
| `BM_Group/CONTACTEMAIL/100` | 1.78 µs | 1.64 µs |
| `BM_SummaryComputed/0` | 292 µs | 179 µs |
| `BM_SummaryComputed/1` | 145 µs | 865 ns |
| `BM_HostTotalsComputed` | 317 ns | 76 ns |
| `BM_Cleaning/0` | 657 ns | 546 ns |
| `BM_Cleaning/1` | 660 ns | 529 ns |
| `BM_ServiceCheckCommand` | 1.71 µs | 442 ns |
| `BM_HostCheckCommand` | 1.56 µs | 450 ns |
| `BM_NotificationLine` | 2.98 µs | 1.82 µs |

Notes:

- before the rework, `BM_OnDemand/custom_host` and `BM_Group/custom_host/*`
  measured an error path: these macros returned an empty string (bug fixed
  since). The two series cannot be compared;
- `BM_Other/no_macro` is slower: `process_macros()` now returns a new string,
  whereas the bench reused its buffer. The real callers already started from
  a new string;
- `BM_SummaryComputed/1` only walks the objects of the contact, whose list is
  cached.

<details>
<summary>Detail of the 153 standard macros (<code>BM_MacroX/&lt;id&gt;/&lt;NAME&gt;</code>)</summary>

| Bench | Before | After |
|---|---:|---:|
| `0/HOSTNAME` | 131 ns | 40 ns |
| `1/HOSTALIAS` | 132 ns | 40 ns |
| `2/HOSTADDRESS` | 135 ns | 41 ns |
| `3/SERVICEDESC` | 134 ns | 41 ns |
| `4/SERVICESTATE` | 60 ns | 40 ns |
| `5/SERVICESTATEID` | 137 ns | 38 ns |
| `6/SERVICEATTEMPT` | 139 ns | 38 ns |
| `7/LONGDATETIME` | 265 ns | 274 ns |
| `8/SHORTDATETIME` | 243 ns | 251 ns |
| `9/DATE` | 179 ns | 164 ns |
| `10/TIME` | 175 ns | 170 ns |
| `11/TIMET` | 62 ns | 48 ns |
| `12/LASTHOSTCHECK` | 142 ns | 42 ns |
| `13/LASTSERVICECHECK` | 139 ns | 52 ns |
| `14/LASTHOSTSTATECHANGE` | 142 ns | 41 ns |
| `15/LASTSERVICESTATECHANGE` | 141 ns | 41 ns |
| `16/HOSTOUTPUT` | 154 ns | 38 ns |
| `17/SERVICEOUTPUT` | 403 ns | 207 ns |
| `18/HOSTPERFDATA` | 127 ns | 39 ns |
| `19/SERVICEPERFDATA` | 311 ns | 215 ns |
| `20/CONTACTNAME` | 68 ns | 45 ns |
| `21/CONTACTALIAS` | 71 ns | 46 ns |
| `22/CONTACTEMAIL` | 76 ns | 45 ns |
| `23/CONTACTPAGER` | 77 ns | 53 ns |
| `24/ADMINEMAIL` | 71 ns | 77 ns |
| `25/ADMINPAGER` | 51 ns | 39 ns |
| `26/HOSTSTATE` | 76 ns | 57 ns |
| `27/HOSTSTATEID` | 156 ns | 54 ns |
| `28/HOSTATTEMPT` | 158 ns | 51 ns |
| `29/NOTIFICATIONTYPE` | 69 ns | 53 ns |
| `30/NOTIFICATIONNUMBER` | 68 ns | 48 ns |
| `31/HOSTEXECUTIONTIME` | 229 ns | 118 ns |
| `32/SERVICEEXECUTIONTIME` | 227 ns | 113 ns |
| `33/HOSTLATENCY` | 235 ns | 111 ns |
| `34/SERVICELATENCY` | 232 ns | 108 ns |
| `35/HOSTDURATION` | 271 ns | 104 ns |
| `36/SERVICEDURATION` | 256 ns | 113 ns |
| `37/HOSTDURATIONSEC` | 83 ns | 57 ns |
| `38/SERVICEDURATIONSEC` | 87 ns | 65 ns |
| `39/HOSTDOWNTIME` | 172 ns | 59 ns |
| `40/SERVICEDOWNTIME` | 162 ns | 53 ns |
| `41/HOSTSTATETYPE` | 80 ns | 49 ns |
| `42/SERVICESTATETYPE` | 79 ns | 48 ns |
| `43/HOSTPERCENTCHANGE` | 234 ns | 122 ns |
| `44/SERVICEPERCENTCHANGE` | 233 ns | 122 ns |
| `45/HOSTGROUPNAME` | 89 ns | 58 ns |
| `46/HOSTGROUPALIAS` | 91 ns | 51 ns |
| `47/SERVICEGROUPNAME` | 87 ns | 57 ns |
| `48/SERVICEGROUPALIAS` | 71 ns | 61 ns |
| `53/LASTSERVICEOK` | 173 ns | 52 ns |
| `54/LASTSERVICEWARNING` | 172 ns | 51 ns |
| `55/LASTSERVICEUNKNOWN` | 174 ns | 50 ns |
| `56/LASTSERVICECRITICAL` | 170 ns | 48 ns |
| `57/LASTHOSTUP` | 178 ns | 47 ns |
| `58/LASTHOSTDOWN` | 181 ns | 48 ns |
| `59/LASTHOSTUNREACHABLE` | 172 ns | 48 ns |
| `60/SERVICECHECKCOMMAND` | 209 ns | 75 ns |
| `61/HOSTCHECKCOMMAND` | 214 ns | 76 ns |
| `62/MAINCONFIGFILE` | 80 ns | 45 ns |
| `63/STATUSDATAFILE` | 107 ns | 66 ns |
| `64/HOSTDISPLAYNAME` | 175 ns | 53 ns |
| `65/SERVICEDISPLAYNAME` | 179 ns | 55 ns |
| `66/RETENTIONDATAFILE` | 101 ns | 68 ns |
| `68/TEMPFILE` | 96 ns | 70 ns |
| `69/LOGFILE` | 72 ns | 48 ns |
| `70/RESOURCEFILE` | 91 ns | 46 ns |
| `71/COMMANDFILE` | 104 ns | 67 ns |
| `72/HOSTPERFDATAFILE` | 81 ns | 43 ns |
| `73/SERVICEPERFDATAFILE` | 82 ns | 42 ns |
| `74/HOSTACTIONURL` | 94 ns | 48 ns |
| `75/HOSTNOTESURL` | 103 ns | 50 ns |
| `76/HOSTNOTES` | 93 ns | 43 ns |
| `77/SERVICEACTIONURL` | 175 ns | 43 ns |
| `78/SERVICENOTESURL` | 203 ns | 44 ns |
| `79/SERVICENOTES` | 243 ns | 43 ns |
| `80/TOTALHOSTSUP` | 190 ns | 45 ns |
| `81/TOTALHOSTSDOWN` | 112 ns | 40 ns |
| `82/TOTALHOSTSUNREACHABLE` | 93 ns | 42 ns |
| `83/TOTALHOSTSDOWNUNHANDLED` | 93 ns | 42 ns |
| `84/TOTALHOSTSUNREACHABLEUNHANDLED` | 94 ns | 41 ns |
| `85/TOTALHOSTPROBLEMS` | 105 ns | 45 ns |
| `86/TOTALHOSTPROBLEMSUNHANDLED` | 95 ns | 44 ns |
| `87/TOTALSERVICESOK` | 107 ns | 48 ns |
| `88/TOTALSERVICESWARNING` | 105 ns | 46 ns |
| `89/TOTALSERVICESCRITICAL` | 102 ns | 46 ns |
| `90/TOTALSERVICESUNKNOWN` | 108 ns | 48 ns |
| `91/TOTALSERVICESWARNINGUNHANDLED` | 101 ns | 46 ns |
| `92/TOTALSERVICESCRITICALUNHANDLED` | 104 ns | 46 ns |
| `93/TOTALSERVICESUNKNOWNUNHANDLED` | 104 ns | 44 ns |
| `94/TOTALSERVICEPROBLEMS` | 112 ns | 46 ns |
| `95/TOTALSERVICEPROBLEMSUNHANDLED` | 112 ns | 46 ns |
| `96/PROCESSSTARTTIME` | 104 ns | 36 ns |
| `97/HOSTCHECKTYPE` | 123 ns | 44 ns |
| `98/SERVICECHECKTYPE` | 124 ns | 44 ns |
| `99/LONGHOSTOUTPUT` | 181 ns | 39 ns |
| `100/LONGSERVICEOUTPUT` | 335 ns | 139 ns |
| `101/TEMPPATH` | 111 ns | 40 ns |
| `102/HOSTNOTIFICATIONNUMBER` | 204 ns | 44 ns |
| `103/SERVICENOTIFICATIONNUMBER` | 194 ns | 45 ns |
| `104/HOSTNOTIFICATIONID` | 207 ns | 43 ns |
| `105/SERVICENOTIFICATIONID` | 205 ns | 43 ns |
| `106/HOSTEVENTID` | 204 ns | 41 ns |
| `107/LASTHOSTEVENTID` | 204 ns | 41 ns |
| `108/SERVICEEVENTID` | 208 ns | 41 ns |
| `109/LASTSERVICEEVENTID` | 207 ns | 41 ns |
| `110/HOSTGROUPNAMES` | 162 ns | 85 ns |
| `111/SERVICEGROUPNAMES` | 155 ns | 89 ns |
| `116/MAXHOSTATTEMPTS` | 208 ns | 42 ns |
| `117/MAXSERVICEATTEMPTS` | 218 ns | 43 ns |
| `118/SERVICEISVOLATILE` | 213 ns | 38 ns |
| `119/TOTALHOSTSERVICES` | 140 ns | 45 ns |
| `120/TOTALHOSTSERVICESOK` | 126 ns | 41 ns |
| `121/TOTALHOSTSERVICESWARNING` | 117 ns | 41 ns |
| `122/TOTALHOSTSERVICESUNKNOWN` | 119 ns | 41 ns |
| `123/TOTALHOSTSERVICESCRITICAL` | 120 ns | 41 ns |
| `124/HOSTGROUPNOTES` | 130 ns | 42 ns |
| `125/HOSTGROUPNOTESURL` | 130 ns | 43 ns |
| `126/HOSTGROUPACTIONURL` | 132 ns | 43 ns |
| `127/SERVICEGROUPNOTES` | 127 ns | 42 ns |
| `128/SERVICEGROUPNOTESURL` | 115 ns | 42 ns |
| `129/SERVICEGROUPACTIONURL` | 110 ns | 42 ns |
| `130/HOSTGROUPMEMBERS` | 271 ns | 145 ns |
| `131/SERVICEGROUPMEMBERS` | 120 ns | 226 ns |
| `132/CONTACTGROUPNAME` | 142 ns | 46 ns |
| `133/CONTACTGROUPALIAS` | 130 ns | 45 ns |
| `134/CONTACTGROUPMEMBERS` | 124 ns | 151 ns |
| `135/CONTACTGROUPNAMES` | 162 ns | 58 ns |
| `136/NOTIFICATIONRECIPIENTS` | 130 ns | 47 ns |
| `137/NOTIFICATIONISESCALATED` | 125 ns | 38 ns |
| `138/NOTIFICATIONAUTHOR` | 146 ns | 64 ns |
| `139/NOTIFICATIONAUTHORNAME` | 116 ns | 39 ns |
| `140/NOTIFICATIONAUTHORALIAS` | 114 ns | 42 ns |
| `141/NOTIFICATIONCOMMENT` | 142 ns | 102 ns |
| `142/EVENTSTARTTIME` | 128 ns | 43 ns |
| `143/HOSTPROBLEMID` | 233 ns | 47 ns |
| `144/LASTHOSTPROBLEMID` | 236 ns | 54 ns |
| `145/SERVICEPROBLEMID` | 230 ns | 52 ns |
| `146/LASTSERVICEPROBLEMID` | 219 ns | 48 ns |
| `147/ISVALIDTIME` | 136 ns | 50 ns |
| `148/NEXTVALIDTIME` | 142 ns | 49 ns |
| `149/LASTHOSTSTATE` | 160 ns | 56 ns |
| `150/LASTHOSTSTATEID` | 232 ns | 48 ns |
| `151/LASTSERVICESTATE` | 157 ns | 50 ns |
| `152/LASTSERVICESTATEID` | 237 ns | 48 ns |
| `153/HOSTPARENTS` | 139 ns | 49 ns |
| `154/HOSTCHILDREN` | 146 ns | 44 ns |
| `155/HOSTID` | 136 ns | 47 ns |
| `156/SERVICEID` | 147 ns | 46 ns |
| `157/HOSTTIMEZONE` | 154 ns | 45 ns |
| `158/SERVICETIMEZONE` | 155 ns | 44 ns |
| `159/CONTACTTIMEZONE` | 150 ns | 51 ns |
| `160/POLLERNAME` | 191 ns | 55 ns |
| `161/POLLERID` | 183 ns | 50 ns |

</details>

### 7.3 Reading

- **A full check costs about 0.45 µs, against 1.7 µs before.** It is anyway
  negligible compared to launching the command (fork/exec): the rework aimed
  at readability, performance is a side effect.
- **A macro costs 40 to 50 ns**; the dates (160 to 270 ns) mostly cost their
  formatting.
- **The `$TOTAL*$` macros filtered by contact cost almost nothing**: only the
  objects of the contact are counted, and their list is cached. Without
  contact, they still walk the whole poller (about 180 µs with 11,000
  objects).
- **The group forms are about 6 times faster**: the value of each member is
  no longer formatted through a `std::stringstream`.

## 8. Possible evolution: constraining macro names

### Current situation

`Engine` puts almost no constraint on the names of resource macros and custom macros:

- in the resource file, `_parse_resource_file()` (`common/engine_conf/parser.cc`) only checks that the name starts and ends with `$`; a line that does not is a configuration error (`Invalid user key`). `$MY-VAR$`, `$MY.VAR$` or `$A$B$` are accepted, the last one being stored under the name `A$B`;
- a custom variable takes the key as is, without its `_`, as its name (`insert_customvariable()` of the helpers);
- `process_macros()` takes as a macro whatever lies between a `$` and the next one.

This has several consequences:

- a macro whose name contains a `$` cannot be reached: `$A$B$` is read as the macro `A`, then the text `B`, then a `$` without its closing `$`. Only the `{{$A$B$}}` form, which stops at `$}}`, reads it, as a side effect;
- a `:` in the name works for a resource macro, because `variable_name_value()` looks up the whole text, arguments included, in `users()`; it does not work for a custom variable, whose name is cut at the `:`;
- since it is not known whether a `$` opens a macro, two mechanisms were added: an unknown macro is kept as is in the value of a custom macro (a rule that depends on `custom_macro_depth`), whereas it disappears elsewhere, and the `{{$X$}}` form forces its removal.

### The proposal

Require the name of a resource macro or a custom macro to match `[_a-zA-Z][_a-zA-Z0-9-]*`. The `-`, already in use, stays allowed.

### What it would bring

1. **Unambiguous reading.** A `$` would only open a macro if it is followed by a valid name, then by `:` or the closing `$`; otherwise it would be a literal `$`. The case that motivated the rule on unknown macros would solve itself: in `name in ('MSSQL$SIG','MSSQL$RH')`, `$SIG` is followed by `'`, so this `$` is literal, and likewise for `$RH`.
2. **A single rule for unknown macros.** A well-formed but unknown macro would be handled the same way everywhere. `custom_macro_depth` would only be used to bound the recursion.
3. **Simple splitting.** A `:` could no longer be part of a name: `users()` would be looked up by the name alone, and the oddity of resource macros with a `:` would disappear.
4. **Errors at load time.** The resource file parser and the `insert_customvariable()` functions would reject an invalid name, instead of storing a macro that can never be used.

### What it would not bring

- **Arguments stay free text.** After the `:`, the first argument is an object name (host, contact, group, timeperiod), the second a service description, a separator or a timestamp. The `$` is only forbidden in object names if `illegal_object_name_chars` contains it, and this directive is empty by default (`state_helper.cc`). The separator can still contain a `$`. A text such as `a$B:c d$` would still be read as a macro.
- **The `:` in an object name.** A service description containing a `:` works as the second argument, which keeps the rest of the macro. But a host or a group whose name contains a `:` cannot be designated as the first argument.
- **The ambiguity of `$X:a:b$`** for service macros (service `b` of host `a`, or group `a` with separator `b`) remains.
- **The recursion limit** is still needed against cycles between custom macros or between notes.
- **`$$` and `{{$X$}}`** stay, for compatibility.
- **No performance gain**: reading is already linear.
- **Environment variables with a `-`** (`NAGIOS__HOSTMY-VAR`) still cannot be read as `$NAGIOS__HOSTMY-VAR` in a shell script; they can be read with `printenv` or from Perl or Python. This is a limit of the export, not a reason to forbid the `-`.

### Before deciding

- **Check what Centreon Web lets users enter** as names of custom macros and resource macros. If existing configurations have names outside the regex, start with a warning at load time, and only make it an error in a later version.
- **Accept a behaviour change**: a well-formed `$UNKNOWN$` in the value of a custom macro would become empty, whereas it is kept today. The `MacroCustomRecursive.UnknownTokensBetweenDollarsArePreserved` test and `golden.txt` would change.
- **Get the agreement of the `Engine` owners**: the change touches the `.cfg` syntax and `common/engine_conf/` (`docs/architecture/engine.md`, "Changes that need the owner's agreement first"). It would get its own pull request.
