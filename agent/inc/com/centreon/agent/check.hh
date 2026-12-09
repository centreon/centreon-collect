/**
 * Copyright 2024 Centreon
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 */

#ifndef CENTREON_AGENT_CHECK_HH
#define CENTREON_AGENT_CHECK_HH

#include "common/crypto/aes256.hh"

#include "agent.pb.h"
#include "com/centreon/common/perfdata.hh"
#include "com/centreon/common/threshold.hh"

namespace com::centreon::agent {

using engine_to_agent_request_ptr =
    std::shared_ptr<com::centreon::agent::MessageToAgent>;

using time_point = std::chrono::system_clock::time_point;
using duration = std::chrono::system_clock::duration;

duration duration_from_string(const std::string_view& duration_str,
                              char default_unit = 's',
                              bool erase_sign = false);

class checks_statistics {
  struct check_stat {
    std::string cmd_name;
    duration last_check_interval;
    duration last_check_duration;
  };

  using statistic_container = multi_index::multi_index_container<
      check_stat,
      multi_index::indexed_by<
          multi_index::hashed_unique<
              BOOST_MULTI_INDEX_MEMBER(check_stat, std::string, cmd_name)>,
          boost::multi_index::ordered_non_unique<BOOST_MULTI_INDEX_MEMBER(
              check_stat,
              duration,
              last_check_interval)>,
          boost::multi_index::ordered_non_unique<BOOST_MULTI_INDEX_MEMBER(
              check_stat,
              duration,
              last_check_duration)>>>;

  statistic_container _stats;

 public:
  using pointer = std::shared_ptr<checks_statistics>;

  void add_interval_stat(const std::string& cmd_name,
                         const duration& check_interval);

  void add_duration_stat(const std::string& cmd_name,
                         const duration& check_interval);

  const auto& get_ordered_by_interval() const { return _stats.get<1>(); }
  const auto& get_ordered_by_duration() const { return _stats.get<2>(); }

  size_t size() const { return _stats.size(); }
};

/**
 * @brief nagios status values
 *
 */
enum e_status : unsigned { ok = 0, warning = 1, critical = 2, unknown = 3 };

/**
 * @brief in order to have a non derive scheduling, we use this class to iterate
 * time to time in case of we want to schedule an event every 30s for example
 *
 */
class time_step {
  time_point _start_point;
  duration _step;
  uint64_t _step_index = 0;

 public:
  /**
   * @brief Construct a new time step object
   *
   * @param start_point this time_point is the first time_point of the sequence
   * @param step value() will return start_point + step * step_index
   */
  time_step(time_point start_point, duration step)
      : _start_point(start_point), _step(step) {}

  time_step() : _start_point(), _step() {}

  /**
   * @brief increment time of one duration (one step)
   *
   * @return time_step&
   */
  time_step& operator++() {
    ++_step_index;
    return *this;
  }

  /**
   * @brief set _step_index to the first step after or equal to now
   *
   */
  void increment_to_after_now() {
    time_point now = std::chrono::system_clock::now();
    _step_index =
        (now - _start_point + _step - std::chrono::microseconds(1)) / _step;
  }

  /**
   * @brief set _step_index to the first step after or equal to min_tp
   *
   */
  void increment_to_after_min(time_point min_tp) {
    _step_index =
        (min_tp - _start_point + _step - std::chrono::microseconds(1)) / _step;
  }

  time_point value() const { return _start_point + _step_index * _step; }

  uint64_t get_step_index() const { return _step_index; }

  duration get_step() const { return _step; }

  void set_next_exact(time_point tp) {
    _start_point = tp;
    _step_index = 0;  // next call to value will return tp + step
  }
};

/**
 * @brief process-wide holder of the event handler enable state
 *
 * Mirrors what engine knows about event handler activation: the global
 * event_handler_enabled flag of the configuration and the per host/service
 * flags. check::_run_event_handler consults it before running any event
 * handler, so ENABLE_EVENT_HANDLERS / DISABLE_EVENT_HANDLERS external
 * commands (forwarded as EnableEventHandler messages) take effect without
 * rebuilding the checks.
 *
 * The state is process-wide (a singleton) so that the checks, rebuilt on each
 * engine configuration, read it without holding a pointer to the scheduler.
 */
class event_handler_enable {
  static event_handler_enable _instance;

  /**
   * @brief global switch, false when no configuration enabled event handlers
   * (0, 0) in set() updates it
   */
  bool _global_enable = false;

  using host_serv_to_enable = absl::flat_hash_map<
      std::pair<uint64_t /*host_id*/, uint64_t /*serv_id == 0 for host*/>,
      bool>;

  /**
   * @brief per host/service enable state, host is serv_id == 0
   * a host/service absent from this map is considered disabled
   */
  host_serv_to_enable _by_serv;

 public:
  static event_handler_enable& instance() { return _instance; }

  /**
   * @brief drop all per host/service entries
   * called on a new engine configuration; the global switch is left as is
   */
  void reset();

  /**
   * @brief set the enable state of the global switch or of one host/service
   *
   * @param host_id host id, 0 for the global switch
   * @param serv_id service id, 0 for a host
   * @param enable
   */
  void set(uint64_t host_id, uint64_t serv_id, bool enable);

  /**
   * @brief tell if event handlers can run for this host/service
   * both the global switch and the host/service entry must be enabled
   *
   * @param host_id
   * @param serv_id
   * @return true if event handlers may run
   */
  bool is_enabled(uint64_t host_id, uint64_t serv_id) const;
};

/**
 * @brief base class for check
 * start_expected is set by scheduler and increased by check_period on each
 * check
 *
 */
class check : public std::enable_shared_from_this<check> {
 public:
  using completion_handler = std::function<void(
      const std::shared_ptr<check>& caller,
      int status,
      const std::list<com::centreon::common::perfdata>& perfdata,
      const std::list<std::string>& outputs)>;

  using command_executor =
      std::function<void(const std::string&, const std::shared_ptr<check>&)>;

 private:
  //_start_expected is set on construction on config receive
  // it's updated on check_start and added of multiple of check_interval
  // (check_period / nb_check) on check completion
  time_step _start_expected_normal;
  time_step _start_expected_retry;
  const Service& _service;

  // by owning a reference to the original request, we can get only reference to
  // host, service
  // on completion, this pointer is compared to the current config pointer.
  // if not equal result is not processed
  engine_to_agent_request_ptr _conf;

  asio::system_timer _time_out_timer;

  std::optional<duration> _custom_timeout;

  void _start_timeout_timer(const duration& timeout);

  bool _running_check = false;
  // this index is used and incremented by on_completion to insure that
  // async on_completion is called by the actual asynchronous check
  unsigned _running_check_index = 0;
  completion_handler _completion_handler;

  // statistics used by check_health
  time_point _last_start;
  checks_statistics::pointer _stat;

  std::shared_ptr<common::crypto::aes256> _credentials_decrypt;

  int _current_attempt = 1;
  bool _status_confirmed = true; /* we consider the status as confirmed */
  unsigned int _last_status =
      e_status::ok; /* for initial state we consider it as OK */
  bool _last_confirmed = true;

  command_executor _command_executor;
  bool _event_handler_checker = false;

 protected:
  std::shared_ptr<asio::io_context> _io_context;
  std::shared_ptr<spdlog::logger> _logger;

  unsigned _get_running_check_index() const { return _running_check_index; }
  const completion_handler& _get_completion_handler() const {
    return _completion_handler;
  }

  virtual void _timeout_timer_handler(const boost::system::error_code& err,
                                      unsigned start_check_index);

  bool _start_check(const duration& timeout);

  virtual void _on_timeout() {};

  void _run_event_handler();

  void _run_command(const std::string& raw_cmd);

 public:
  using pointer = std::shared_ptr<check>;

  static const std::array<std::string_view, 4> status_label;

  static std::string_view status_to_label(int status);

  check(const std::shared_ptr<asio::io_context>& io_context,
        const std::shared_ptr<spdlog::logger>& logger,
        time_point first_start_expected,
        const Service& serv,
        const engine_to_agent_request_ptr& cnf,
        completion_handler&& handler,
        const checks_statistics::pointer& stat,
        const std::shared_ptr<common::crypto::aes256>& credentials_decrypt,
        command_executor&& cmd_executor);

  virtual ~check() = default;

  void increment_start_expected_to_after_min_timepoint(time_point min_tp) {
    if (_last_confirmed != get_status_confirmed()) {
      if (get_status_confirmed()) {
        // soft -> hard: jump out of retry cadence; wait at least one full
        // normal step
        _start_expected_normal.set_next_exact(_start_expected_retry.value());
      } else {
        // hard -> soft: jump out of normal cadence; wait at least one full
        // retry step
        _start_expected_retry.set_next_exact(_start_expected_normal.value());
      }
    }
    _last_confirmed = get_status_confirmed();

    // no state change: keep current cadence, but never schedule before now
    if (get_status_confirmed()) {
      _start_expected_normal.increment_to_after_min(min_tp);
    } else {
      _start_expected_retry.increment_to_after_min(min_tp);
    }
  }

  time_point get_start_expected() const {
    return get_status_confirmed() ? _start_expected_normal.value()
                                  : _start_expected_retry.value();
  }

  duration get_check_interval() const {
    return get_status_confirmed() ? _start_expected_normal.get_step()
                                  : _start_expected_retry.get_step();
  }

  const time_step& get_raw_start_expected() const {
    return get_status_confirmed() ? _start_expected_normal
                                  : _start_expected_retry;
  }

  const std::string& get_service_description() const {
    return _service.service_description();
  }

  const std::string& get_command_name() const {
    return _service.command_name();
  }

  const std::string& get_command_line() const {
    return _service.command_line();
  }

  uint64_t get_host_id() const { return _service.host_id(); }

  uint64_t get_service_id() const { return _service.service_id(); }

  const engine_to_agent_request_ptr& get_conf() const { return _conf; }

  void set_custom_timeout(const duration& timeout) {
    _custom_timeout = timeout;
  }
  const std::optional<duration>& get_custom_timeout() const {
    return _custom_timeout;
  }

  const time_point& get_last_start() const { return _last_start; }

  void on_completion(unsigned start_check_index,
                     unsigned status,
                     const std::list<com::centreon::common::perfdata>& perfdata,
                     const std::list<std::string>& outputs);

  virtual void start_check(const duration& timeout) = 0;

  static std::optional<double> get_double(const std::string& cmd_name,
                                          const char* field_name,
                                          const rapidjson::Value& val,
                                          bool must_be_positive);
  static std::optional<std::string> get_string(const std::string& cmd_name,
                                               const char* field_name,
                                               const rapidjson::Value& val);

  static std::optional<bool> get_bool(const std::string& cmd_name,
                                      const char* field_name,
                                      const rapidjson::Value& val);

  const checks_statistics& get_stats() const { return *_stat; }
  uint64_t get_max_attempts() const { return _service.max_attempts(); }
  uint64_t get_retry_interval() const { return _service.retry_interval(); }
  uint64_t get_check_interval_service() const {
    return _service.check_interval();
  }

  const std::string& get_check_period_name() const {
    return _service.check_period_name();
  }

  const std::string& get_timezone() const { return _service.timezone(); }

  const Service& get_service() const { return _service; }

  void increment_cur_attempt() { ++_current_attempt; }
  int get_current_attempt() const { return _current_attempt; }
  void set_current_attempt(int attempt) { _current_attempt = attempt; }

  bool get_status_confirmed() const { return _status_confirmed; }
  void set_status_confirmed(bool status) { _status_confirmed = status; }

  unsigned get_last_status() const { return _last_status; }
  void set_last_status(unsigned status) { _last_status = status; }

  void calcul_status_confirmation(unsigned status);

  std::shared_ptr<common::crypto::aes256> get_credentials_decrypt() const {
    return _credentials_decrypt;
  }

  static void decrypt_command_line(
      std::string& command_line,
      const std::shared_ptr<common::crypto::aes256>& credentials_decrypt);

  void set_event_handler_checker(bool value) { _event_handler_checker = value; }
  bool get_event_handler_checker() const { return _event_handler_checker; }
};

}  // namespace com::centreon::agent

#endif
