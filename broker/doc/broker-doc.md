# Broker documentation {#mainpage}

## Table of content

- [Broker documentation {#mainpage}](#broker-documentation-mainpage)
  - [Table of content](#table-of-content)
  - [BBDO events](#BbdoEvents)
  - [BBDO stream and applier state](#bbdo-stream-and-applier-state)
    - [Applier state](#applier-state)
    - [BBDO stream](#bbdo-stream)
    - [Who creates what](#who-creates-what)
    - [Exchange of the Engine configuration version](#exchange-of-the-engine-configuration-version)
  - [Multiplexing](#Multiplexing)
    - [Muxer](#Muxer)
    - [Engine](#Engine)
  - [Processing](#processing)
    - [Feeder](#feeder)
      - [Initialization](#initialization)
      - [Reading the muxer](#reading-the-muxer)
      - [Reading the stream](#reading-the-stream)
      - [Concurrency](#concurrency)
  - [BAM](#bam)
    - [Events in BAM](#events-in-bam)
    - [Impact BA](#impact-ba)
    - [Best BA](#best-ba)
    - [Worst BA](#worst-ba)
    - [Ratio number BA](#ratio-number-ba)
    - [Ratio percent BA](#ratio-percent-ba)
    - [BAM cache](#bam-cache)
  - [Global cache](#global-cache)
    - [Dual-cache design](#dual-cache-design)
    - [Crash recovery](#crash-recovery)
    - [Wrapper classes for mapped memory — create\_class\_from\_proto.py](#wrapper-classes-for-mapped-memory--create_class_from_protopy)
      - [What the script does](#what-the-script-does)
      - [Update macros](#update-macros)
      - [Adding a new proto class to the cache](#adding-a-new-proto-class-to-the-cache)
    - [Locking](#locking)
    - [File growth](#file-growth)
    - [Broker module](#broker-module)
  - [Modules](#modules)
    - [grpc module](#grpc-module)
      - [caution](#caution)
      - [Main classes](#main-classes)
      - [generate\_proto.py](#generate_protopy)

## BBDO events
Broker is a software that gets events on some inputs and sends them on some outputs. We
can apply filters on all these inputs/outputs.

Events are divided by categories, they are:
  * *neb:* For Nagios Event broker. They are the main events received from Engine.
  * *bbdo:* They are the cops of the BBDO events. Essentially created by Broker to
    control others events.
  * *storage:* This category represents all the events created by the sql streams
    after transformation of some neb events.
  * *dumper:* not used.
  * *bam:* the bam events.
  * *extcmd:* If you use the Broker API, then the sent commands will generate
    such category events.
  * *generator:* not used.
  * *local:* That is an internal category. **Events here can not pass through
    network**. They stay inside the generator software.
  * *internal:* Others cops events. They are very few.

## BBDO stream and applier state

The core is compiled once and linked into two programs: `cbd`, and `cbmod` which runs inside `centengine`. Two of its classes behave differently in each program: `config::applier::state`, which applies the configuration, and `bbdo::stream`, which talks with the peer. Each one is a base class with what the two programs share, and one derived class per program.

### Applier state

`state` holds what describes the running instance (poller ID and name, broker name, BBDO version, cache directory), the loaded modules and the list of the connected peers.

```mermaid
classDiagram
    class state {
        <<abstract>>
        -PeerType _peer_type
        -uint64_t _poller_id
        -string _poller_name
        -string _broker_name
        -bbdo_version _bbdo_version
        #flat_hash_map _connected_peers
        +apply(config::state s, bool run_mux)
        +add_peer(...)
        +remove_peer(...)
        +new_bbdo_stream(...)* unique_ptr~stream~
        #_apply_config_dirs(...)*
    }
    class broker_state {
        -path _config_cache_dir
        -path _pollers_config_dir
        -flat_hash_map _engine_configuration
        +engine_configuration(uint64_t poller_id) string
    }
    class cbmod_state {
        -path _engine_config_dir
        +broker_needs_update() bool
        +set_peers_ready()
    }
    state <|-- broker_state
    state <|-- cbmod_state
```

* `broker_state` knows where the configurations of the pollers are: the directory written by PHP (`cache_config_directory`), the one maintained by Broker (`pollers_config_directory`), and the configuration version of each poller.
* `cbmod_state` knows where the Engine configuration is, and which Brokers need it.

### BBDO stream

A BBDO stream has three uses: `cbd` talks with a peer, `cbmod` talks with a Broker, and the retention files store events without any peer.

```mermaid
classDiagram
    class basic_stream {
        +read(...)
        +write(...)
        #_handle_bbdo_event(...)
    }
    class stream {
        <<abstract>>
        -list _extensions
        #uint64_t _poller_id
        #string _poller_name
        #string _broker_name
        #PeerType _peer_type
        #bool _extended_negotiation
        +negotiate(negotiation_type neg)
        #_supports_extended_negotiation()* bool
    }
    class broker_stream {
        -broker_state& _broker_state
        +check_poller_configuration(...) bool
        #_handle_bbdo_event(...)
    }
    class cbmod_stream {
        -cbmod_state& _cbmod_state
        +write(...)
        -_negotiate_engine_conf()
    }
    basic_stream <|-- stream
    stream <|-- broker_stream
    stream <|-- cbmod_stream
```

* `basic_stream` serializes the events, reads and writes the packets and handles the acknowledgements. `persistent_file` and `persistent_cache` use it directly.
* `stream` adds the negotiation. Its `_poller_id`, `_poller_name`, `_broker_name` and `_peer_type` describe the **peer**, whereas the members of `state` with the same names describe **our** instance.
* `broker_stream` and `cbmod_stream` add the exchange of the Engine configuration version, each on its side.

### Who creates what

The program chooses its state once, at startup, with `config::applier::init<State>()`. The common code then gets the right stream from the state, without knowing which program it runs in.

```mermaid
flowchart LR
    subgraph cbd
        M["main.cc"] -- "init&lt;broker_state&gt;()" --> BS["broker_state"]
        BS -- "new_bbdo_stream()" --> BST["broker_stream"]
    end
    subgraph centengine
        C["cbmod.cc"] -- "init&lt;cbmod_state&gt;()" --> CS["cbmod_state"]
        CS -- "new_bbdo_stream()" --> CST["cbmod_stream"]
    end
    A["bbdo::acceptor<br/>bbdo::connector<br/>(common code)"] -. "state::instance()" .-> BS
    A -. "state::instance()" .-> CS
```

`broker_state.cc` and `broker_stream.cc` are compiled in `roker`, linked into `cbd`; `cbmod_state.cc` and `cbmod_stream.cc` are compiled in `cbmod`. The common code must therefore only use `state` and `bbdo::stream`. When it needs a different behaviour in each program, add a virtual method to one of these two classes. A module loaded only by `cbd` can use `broker_state::instance()`.

### Exchange of the Engine configuration version

With a BBDO version higher than 3.0.0, the peers introduce themselves with a `pb_welcome` message, which carries among others `poller_id`, `poller_name`, `broker_name`, `peer_type` and `extended_negotiation`. This last field is true when the program knows its configuration directory: `cache_config_directory` for `cbd`, the Engine configuration directory for `cbmod`. The receiver does not read it yet: it considers that a peer giving its `peer_type` supports the extended negotiation.

Then, just before `cbmod` sends its instance event:

```mermaid
sequenceDiagram
    participant E as cbmod_stream
    participant B as broker_stream

    E->>B: pb_welcome
    B->>E: pb_welcome
    note over E: write(pb_instance)
    alt Engine configuration directory known,<br/>extended negotiation supported by the peer
        E->>B: pb_engine_configuration (hash of the directory)
        note over B: check_poller_configuration():<br/>compares it with the hash of the directory<br/>of this poller in pollers_config_directory
        B->>E: pb_engine_configuration (need_update)
        note over E: set_broker_needs_update()
    else otherwise
        note over E: set_peers_ready()
    end
    E->>B: pb_instance
```

Here `cbmod` opens the connection; when `cbd` opens it, only the order of the two `pb_welcome` changes. `cbmod` waits at most 5 seconds for the answer, then goes on without it.

**This exchange is not active yet**: nothing gives its configuration directory to `cbmod`, so the second branch is always taken. Only the unit tests (`broker/core/test/bbdo/negotiation.cc`) run the first one.

## Multiplexing
### Muxer
A muxer can be plugged to an input or an output stream.
Muxers exchange data through the Engine object. Each muxer holds a shared pointer to the Engine. So the Engine is destroyed when all the muxers are removed from Broker.

We can send a data `d` to the muxer by using the `write(d)` method. With that method, the Muxer publishes to the Engine the data `d`. And then the Engine stacks on its queue the event. In case, the Engine is running, the task finishes by calling an internal function `_send_to_subscribers()` that empties the queue and sends all the data to each muxer on its own queue.

So, when a data is written to a muxer, it is stacked on all the muxers using the Engine, even the muxer at the origin of the data.

The `_send_to_subscribers()` internal function is a complex function. It can take a callback as argument. Let's take a look at it.

Firstly, it checks if `_sending_to_subscribers` is `true`, that means the action of sending data to subscribers is already running and the function returns.

If `_sending_to_subscribers` is `false`, it is changed to `true` and a copy of the Engine queue is made as a shared pointer to give it to each muxer. To send that queue, the thread pool is used and its task is just to call the `publish()` method of the muxers to push the events on their stack.
In case of a callback is given as argument, it will be called once all the tasks are finished.

This callback is rarely used. It is essentially used when we want to be sure that no more data are sent to the subscribers. In this context, the callback is just a promise to wait until all the tasks are finished. We can see this in:
* the `stop()` method of Engine: If we want to stop it, we must be sure that no events have to be written somewhere.
* the `unsubscribe_muxer()` method of Engine: This method removes the muxer from the Engine list of subscribers. So if we remove one muxer from it but there are still events to write into it, we have the risk of an access to a removed muxer.

#### Muxer filter

To limit data in muxers, they work with filters. Each muxer is created with two filters:

* mandatory filter: it contains data types mandatory for the good work of the muxer. Each stream defines its mandatory filter, and when the muxer is created, this filter is transferred to the muxer.
* forbidden filter: This filter declares what event type we don't want to see in the muxer

From these two filters, and with the configuration given by the user, a map of filters is defined in the muxer and each time an event arrives, we check that the event is authorized to go through the muxer.

If the user allows events that make part of the forbidden filter, an error message is raised in the logs but the events are forbidden to be coherent with the forbidden filter. If the user doesn't declare events that are mandatory, broker will add them into the filter to allow them.

### Engine

The Broker engine is hold by its subscriber muxers. Each one has a shared pointer
to it. So the engine can be removed only when there are no more muxers.

The engine has an array of weak pointers to these muxers. So when it is time
to stop it, we wait for each muxer to be removed from the array. This is produced
when the muxers themselves are stopped. If there are still data in the engine, they
are saved to an *unprocessed* file that will be loaded on next Broker start.

The engine class is the root of events dispatching. Events arrive from a stream,
are transfered to a muxer and then to engine (at the root of the tree).
This one then sends events to all its children. Each muxer receives these events
and sends them to its stream.
 
## Processing

There are two main classes in the Broker processing:

* **failover**: This is mainly used to get events from broker and send them to a
  stream.
* **feeder**: This is mainly the reverse of a failover. Data are read from a stream
  and published into broker. This class provides a mechanism of retention to
  keep events until they are handled correctly.

### Feeder

A feeder has two roles:

1. The feeder can read events from its muxer. This is the case with a reverse connections, the feeder gets its events from the Broker engine through the muxer and writes them to the stream client.

2. The feeder can also read events from its stream client. This is more usual.


#### Initialization

A feeder is created with a static function `feeder::create()`. This function:

* calls the constructor.
* starts the statistics timer
* starts its main loop.

The main loop runs with a thread pool managed by ASIO so don't expect to see an std::thread somewhere.

A feeder is initialized with:

* `name`: name of the feeder.
* `client`: the stream to exchange events with.
* `read_filters`: read filters, that is to say events allowed to be read by the
  feeder. Events that don't obey to these filters are ignored and thrown away
  by the feeder.
* `write_filters`: same as `read_filters`, but concerning writing.

After the construction, the feeder has its statistics started.
Statistics are handled by an ASIO timer, every 5s the handler `feeder::_stat_timer_handler()` is called.

Then, it is time for the feeder to start its main loop.
the `feeder::_read_from_muxer()` method is called and this last one will be called until the end of the feeder.

And there is a last loop to start, the one concerning stream reading. The feeder constructor calls `feeder::_start_read_from_stream_timer()` that starts a timer, each time its duration is reached, the `feeder::_read_from_stream_timer_handler()` method is called.

#### Reading the muxer

Let's describe a little more the `feeder::_read_from_muxer()` method and its mechanisms.

When called, this function:

* The feeder mutex is locked: then if a second call to this function call arrives, it will wait.
* creates a vector and initializes its size with the number of events in the muxer queue.
* if the state of the feeder is not set to running, the function execution is interrupted.
* the main loop of the method is then started here, it will be stopped on timeout, on a the feeder interruption or if there are no more events to read.
* this loop calls a `muxer::read()` asynchronous method. This method tries to fill the vector with as many events as it can store in it. If there is not suffisantly events, it keeps a callback so it will be ready to fill it again when new events will arrive. This method returns **true** if there are still events to send, otherwise it returns **false**.
* if some events have been retrieved, they are written to the feeder stream.
* Some checks on errors are made.
* The loop continues until one of its conditions is true.
* And if we have to continue, the function is post again to the ASIO mechanism.

#### Reading the stream

The method used here is `feeder::_read_from_stream_timer_handler()`.

While events are not null, they are pushed into a list.
Once this is done, this list is published to the muxer (specific muxer method used
for that `muxer::write(std::list<std::shared_ptr<io::data>>&)` and a new call to
`feeder::_start_read_from_stream_timer()` is made. And the loop starts again.

#### Concurrency

Events order is very important. So we can not make two calls to the `_read_from_muxer` method at the same time. It is almost the same when reading from the stream.

The easiest way was then to lock the feeder mutex

## BAM

There are five types of BA.
* impact BA
* best BA
* worst BA
* ratio number BA
* ratio percent BA

Before describing these BA, let's try to explain how they lives and how they are computed.

All the BA classes derived from an abstract `ba` class.
They have to implement the following methods:
* `bool _apply_impact(kpi*, impact_info&)`: knowing that the `kpi*` given in parameter is a child of the BA, this method applies on the BA the impact of the KPI, knowing its change stored in the `impact_info` object. If this changes the BA, the method must return `true` to be sure impacts are propagated to parents, otherwise it returns `false`.
* `void _unapply_impact(kpi*, impact_info&)`: the method is the reverse of `_apply_impact()`.
* `std::string get_output() const`: builds the output string of the Engine virtual service relied to this BA.
* `std::string get_perfdata() const`: builds the performance data for the virtual service relied to this BA.
* `state get_state_hard() const`: returns the current state of the BA (an enum corresponding to service states, one value among `state_ok`, `state_warning`, `state_critical` or `state_unknown`).
* `state get_state_soft() const`: the same as the previous one but for soft states. This method is currently not used.

### Events in BAM

A BA has children which are KPIs. A KPI is a class which is derived in various classes `kpi_ba`, `kpi_service`, `kpi_boolexp`, etc...

A `kpi_ba` is a KPI owning a BA, a `kpi_service` is a KPI owning a service, etc.

To avoid to compute all a BA from the beginning after a change, BAs and some other objects are derived from classes:

* `service_listener`
* `computable`.

Then, for example, when a *service status* is received by the `monitoring_stream`, a call is made to the `service_book::update()` method. And service listeners are notified by the change in the concerned service.

A BA is a tree made of KPIs and *boolean rules*. If one of these objects implements the `service_listener` and is modified by such an event, it notifies its parents by calling `computable::notify_parents_of_change()`.
Modifications are then applied if needed on parents, and then they notify their own parents if they are changed, etc.

When the tree is built, it is important to know that each node knows:
* its parents
* its children.

At any time, kpi has a current event (_event) member. It's loaded at startup. On new event (a service becomes critical hard), the end_time of current event is set to new event start_time, and saved in db. Then the new event is created with a zero end_time and stored in db. Then it goes upper in tree.

### Impact BA

This is the first implemented BA.

A such BA starts with 100 points. Each KPI has an amount of points for a
WARNING or a CRITICAL state. When a KPI is critical state, the BA has its
points reduced of the corresponding amount of points.

The amount of a BA points is forced in the range [0;100].

Technically, an `impact_ba` class is derived from `ba`. The current amount of
points is in the `_level_hard` attribute.

The BA is considered in WARNING if `_level_critical < _level_hard =< _level_warning`.

The BA is considered OK if `_level_warning < _level_hard`.

The BA is considered CRITICAL if `_level_hard <= _level_critical`.

### Best BA

This BA has its state set to the best among all its KPIs.

Technically, its class `ba_best` is derived from `ba`.

### Worst BA

This BA has its state set to the worst among all its KPIs.

Technically, its class `ba_worst` is derived from `ba`.

### Ratio number BA

This BA computes the number of KPIs in state OK. It is possible to configure
a warning level and a critical level.

If the number of KPIs in state CRITICAL is less than the warning level, the BA is OK.
If this number is greater than WARNING but not than CRITICAL, the BA is WARNING.
Otherwise, the BA is CRITICAL.

Technically, a `ba_ratio_number` class is derived from `ba`.

The number of KPIs in state CRITICAL is stored in the `_level_hard` attribute.
Critical and warning levels are stored in `_level_critical` and `_level_warning`
attributes.

### Ratio percent BA

This BA works as the Ratio number BA, except that we count CRITICAL states
in percents relatively to the total of KPIs.

### BAM cache
When BAM is stopped (broker is stopped or reloaded), living data are saved into a cache. There are two kinds of information:
* InheritedDowntime: it is then possible to restore the exact situation of the BA's concerning downtimes when cbd will be restarted.
* ServicesBookState: the goal of this message is to save the BA's states. This message contains only services' states as they are the living parts of BA's. And these services states are minimalistic, we just save data used by BAM.

## Global cache

The `global_cache` singleton maintains an in-memory mirror of configuration
and state objects (hosts, services, groups, tags, instances, BAM dimensions…)
so that broker modules (graphite, http_tsdb, influxdb, lua…) can access them
without querying the database.

### Dual-cache design

Since the MON-195013 refactoring, the cache is split into two separate
memory-mapped files backed by `boost::interprocess`:

| File | Type | Contents |
|------|------|---------|
| `<path>.cnf` | conf cache | Configuration events only (Host, Service, HostGroup, ServiceGroup, Instance, Tag, BAM dimensions…). Never receives status updates. |
| `<path>.rt`  | real-time cache | All events, including status updates (HostStatus, ServiceStatus, AdaptiveHost…). |

Both caches are instances of `global_cache_data`. The RT cache holds a
reference to the conf cache (`_conf_cache`). The `write()` method of the RT
cache automatically dispatches events to both files.

`global_cache::instance_ptr()` always returns the **RT cache**. The conf cache
is an internal implementation detail; external callers never access it directly.

### Crash recovery

Each file contains a persistent boolean `dirty`. It is set to `true` on every
modification and cleared to `false` only on an explicit flush. On startup:

- `dirty == false` → the file was closed cleanly; it is reopened as-is.
- `dirty == true` → the file was not closed gracefully (crash); it is deleted
  and recreated from scratch.

Because the conf cache only receives stable configuration events, it survives
crashes. If the RT cache is lost, configuration data is recovered from the conf
cache on the first call to `get_host()` / `get_service()`.

### Wrapper classes for mapped memory — `create_class_from_proto.py`

Protobuf objects cannot be stored directly in a `boost::interprocess` segment
because they use the global heap allocator. The script
`broker/core/cache/create_class_from_proto.py` generates at build time the C++
files `protobuf.hh` and `protobuf.cc`, which contain mirror classes (`host`,
`service`, `instance`, etc.) that use interprocess-compatible allocators and
can live inside the mapped segment.

#### What the script does

The script is invoked by CMake and takes the following arguments:

```
python3 create_class_from_proto.py <proto_list> <header_path> <cc_path> [class_filter]
```

- `<proto_list>`: comma-separated list of proto file basenames (e.g. `neb,header,bam`).
- `<header_path>` / `<cc_path>`: output files to generate.
- `[class_filter]`: optional comma-separated list of protobuf message names to
  generate (e.g. `Host,Service,Tag`). When omitted, all messages are generated.
  Dependencies are resolved automatically: if `Service` depends on `Tag`, `Tag`
  is included even if not listed explicitly.

It processes the proto files in three steps:

1. **Parse** — comments are stripped, then `message` and `enum` blocks are
   extracted using brace-counting. Enums nested inside a message are prefixed
   with `<MessageName>_` (e.g. `Host_State`).
2. **Map proto types to C++ types** — the following rules apply:

   | Proto label | Proto type | C++ member type |
   |-------------|-----------|-----------------|
   | implicit / required | `int32`, `uint32`, `int64`, `uint64` | `int32_t`, … |
   | implicit / required | `double`, `float`, `bool`, `string` | native / `string` (interprocess) |
   | implicit / required | enum | `int32_t` |
   | `optional` | scalar | `std::optional<T>` |
   | `optional` | `string` | `std::optional<string>` |
   | `repeated` | scalar | `int32_vect`, `uint64_vect`, `double_vect`, … |
   | `repeated` | `string` | `string_vect` |
   | `repeated` | message | `mess_vect` (vector of `offset_ptr<message>`) |
   | any | nested message | `message::pointer` (`offset_ptr<message>`) |

   All string types use the interprocess `basic_string` with a `char_allocator`
   bound to the segment manager. All vectors use `boost::container::vector`
   with the matching `private_node_allocator`.

3. **Generate** — for each selected message, the script emits:
   - A class declaration in the header inheriting from `message`, with private
     data members, `mutable_<field>()` accessors, and `const <field>()` const
     accessors.
   - Constructors taking either a protobuf object or another wrapper instance,
     both requiring an `allocators` struct that bundles all interprocess
     allocators for the segment.
   - A `to_protobuf()` method that reconstructs the original protobuf object.
   - An `update(const PbType&, allocators)` method that updates only the fields
     that changed and returns `true` if at least one field was modified. This
     is used by the cache to avoid unnecessary dirty-flag updates.
   - A base class `message` with an `e_type` enum listing all generated types,
     and a virtual `update(const google::protobuf::Message&, allocators)`
     dispatcher that casts to the right concrete type.

#### Update macros

The generated `.cc` file uses a set of `#define` macros to keep the update
logic concise:

| Macro | Use case |
|-------|---------|
| `UPDATE_FIELD(f)` | Scalar field: compare and assign |
| `UPDATE_STRING_FIELD(f)` | Interprocess string: compare with `c_str()`, resize and assign |
| `UPDATE_OPTIONAL_FIELD(f)` | `std::optional` scalar: handle set/unset transitions |
| `UPDATE_OPTIONAL_STRING_FIELD(f)` | `std::optional<string>`: handle set/unset + content change |
| `UPDATE_OPTIONAL_MESS_FIELD(T, f)` | Optional nested message: construct/destroy in segment |
| `UPDATE_REPEATED_FIELD(f)` | Repeated scalar: element-wise compare, grow or shrink |
| `UPDATE_REPEATED_STRING_FIELD(f)` | Repeated string: element-wise string compare |
| `UPDATE_REPEATED_MESS_FIELD(T, f)` | Repeated message: element-wise `update()`, construct/destroy |
| `REPEATED_MESS_DELETE_ALL(T, f)` | Destructor helper: destroy all nested message pointers |

#### Adding a new proto class to the cache

1. Add the class name to the `create_class_from_proto.py` invocation in
   `broker/core/cache/CMakeLists.txt` (the `[class_filter]` argument).
2. Rebuild — the header and source are regenerated automatically.
3. Add a handler `_process_pb_<name>()` in `global_cache_data` and dispatch it
   from `_write_conf()` and/or `_write_rt()` as appropriate.

### Locking

The `_protect` mutex is a `boost::upgrade_mutex` with three levels:

| Class | Lock type | When to use |
|-------|-----------|-------------|
| `global_cache::lock` | shared lock | All getters except `get_host`, `get_service`, `get_instance` |
| `global_cache::upgrade_lock` | upgrade lock | `get_host`, `get_service`, `get_instance` (may promote to write lock to copy data from the conf cache) |
| `boost::unique_lock` | exclusive lock | All internal write methods |

> **Rule**: never call `write()` while holding a lock. The `_process_*` methods
> acquire their own `unique_lock` internally.

Usage example from a module:

```cpp
{
  global_cache::upgrade_lock l;
  const cache::host* h =
      global_cache::instance_ptr()->get_host(host_id, l);
  if (h) {
    // use h here, while l is still in scope
    do_something(h->name());
  }
}  // lock released — do not use h after this point
```

### File growth

When an allocation inside the segment fails (`interprocess::bad_alloc`), the
file must be grown **outside any lock**. The pattern to follow is:

```cpp
try {
  boost::unique_lock l(_protect);
  _some_map->emplace(...);
} catch (const interprocess::bad_alloc&) {
  allocation_exception_handler();  // grows the file and remaps
  retry_the_operation();           // retry
}
```

`allocation_exception_handler()` grows the file by `_grow_step` (256 MB by
default), remaps the segment, and refreshes all internal pointers.

## Modules

### grpc module

#### caution

grpc threads block at shutdown if grpc object aren't cleanly stopped. For example, we must call ClientBeReactor::Finish before delete. That's why grpc::stream::stop must be called before destruction (shared_ptr< stream >::reset()). So be careful to not forget a case (a catch handler).
Another issue: channel is owned both by connector and client stream context. At shutdown, if the last owner is client stream object, client destructor is called by OnDone method called by a grpc thread. Then channel destructor is called by grpc thread. The issue is that channel destructor tries to join current grpc thread. The solution is to leave stream destruction job to asio threads.

#### Main classes

Module works in streaming mode. So every request, response use asynchronous bireactors.
The two bireactors provided by grpc have the same method StartRead, StartWrite, OnWriteDone, OnReadDone and OnDone. We only can delete reactors object once OnDone has been called. 
As this object inherited by streams are also referenced by failovers and as grpc doesn't rely enough on shared_ptr in my taste, every shared_ptr< bireactor > is stored in a static set to manage object lifetime.

* stream: this templated class inherit either from an ClientBiReactor or ServerBiReactor. It's created by server service exchange method or connector
* acceptor: it contains only a grpc server and a grpc service with exchange method
* connector: it creates a channel that remains alive during connector lifetime even if we face to network issues. This channel will be used by stream clients.

#### generate_proto.py

This module works in two modes
*bbdo mode: in this mode all events are encoded by bbdo layer, and datas are stored in CentreonEvent.buffer (bytes array)
*direct mode: bddo layer is bypassed. So CentreonEvent must have in is one of all bbdo events. This is the purpose of this script, it scans all proto files that we find in bbdo directory. It then generates a proto file with a one of that contains all these events. It also generates grpc_bridge.cc that contains two functions, one that store bbdo event in OneOf of CentreonEvent and another that extract bbdo event from CentreonEvent
A part of generated code: 
```c++
/**
 * @brief this function creates a io::protobuf_object from grpc received message
 *
 * @param stream_content message received
 * @return std::shared_ptr<io::data> shared_ptr<io::protobuf<xxx>>, null if
 * unknown content received
 */
std::shared_ptr<io::data> protobuf_to_event(const event_ptr & stream_content) {
    switch(stream_content->content_case()) {
        case ::stream::CentreonEvent::kServicesBookState:
            return std::make_shared<detail::received_protobuf<
                ServicesBookState, make_type(io::bam, bam::de_pb_services_book_state)>>(
                stream_content, &grpc_event_type::servicesbookstate_,
                &grpc_event_type::mutable_servicesbookstate_);
        case ::stream::CentreonEvent::kWelcome:
            return std::make_shared<detail::received_protobuf<
                Welcome, make_type(io::bbdo, bbdo::de_welcome)>>(
                stream_content, &grpc_event_type::welcome_,
                &grpc_event_type::mutable_welcome_);
                ......
        default:
      SPDLOG_LOGGER_ERROR(log_v2::grpc(), "unknown content type: {} => ignored",
                          static_cast<uint32_t>(stream_content->content_case()));
      return std::shared_ptr<io::data>();
    }
}


/**
 * @brief this function create a event_with_data structure that will be send on grpc.
 * stream_content don't have a copy of event, so event mustn't be
 * deleted before stream_content
 *
 * @param event to send
 * @return object used for send on the wire
 */
std::shared_ptr<event_with_data> create_event_with_data(const std::shared_ptr<io::data> & event) {
    std::shared_ptr<event_with_data> ret;
    switch(event->type()) {
        case make_type(io::bam, bam::de_pb_services_book_state):
            ret = std::make_shared<event_with_data>(
                event, reinterpret_cast<event_with_data::releaser_type>(
                &grpc_event_type::release_servicesbookstate_));
            ret->grpc_event.set_allocated_servicesbookstate_(&std::static_pointer_cast<io::protobuf<ServicesBookState, make_type(io::bam, bam::de_pb_services_book_state)>>(event)->mut_obj());
            break;

        case make_type(io::bbdo, bbdo::de_welcome):
            ret = std::make_shared<event_with_data>(
                event, reinterpret_cast<event_with_data::releaser_type>(
                &grpc_event_type::release_welcome_));
            ret->grpc_event.set_allocated_welcome_(&std::static_pointer_cast<io::protobuf<Welcome, make_type(io::bbdo, bbdo::de_welcome)>>(event)->mut_obj());
            break;

    default:
        SPDLOG_LOGGER_ERROR(log_v2::grpc(), "unknown event type: {}", *event);
    }
    if (ret) {
        ret->grpc_event.set_destination_id(event->destination_id);
        ret->grpc_event.set_source_id(event->source_id);
    }
    return ret;
}

```
