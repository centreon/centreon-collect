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

#include "check.hh"
#include "absl/strings/str_replace.h"
#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::agent;

event_handler_enable event_handler_enable::_instance;

/**
 * @brief drop all per host/service entries
 * called on a new engine configuration; the global switch is left as is
 */
void event_handler_enable::reset() {
  _by_serv.clear();
}

/**
 * @brief set the enable state of the global switch or of one host/service
 *
 * @param host_id host id, 0 for the global switch
 * @param serv_id service id, 0 for a host
 * @param enable
 */
void event_handler_enable::set(uint64_t host_id,
                               uint64_t serv_id,
                               bool enable) {
  if (!host_id && !serv_id) {
    _global_enable = enable;
  } else {
    _by_serv[{host_id, serv_id}] = enable;
  }
}

/**
 * @brief tell if event handlers can run for this host/service
 * both the global switch and the host/service entry must be enabled
 *
 * @param host_id
 * @param serv_id
 * @return true if event handlers may run
 */
bool event_handler_enable::is_enabled(uint64_t host_id,
                                      uint64_t serv_id) const {
  if (!_global_enable) {
    return false;
  }
  auto search = _by_serv.find({host_id, serv_id});
  return (search == _by_serv.end()) ? false : search->second;
}

/**
 * @brief calc a duration from a string like 3w or 2d1h5m30s
 * allowed units are s, m, h , d, w no case sensitive
 * @param duration_str  string to parse
 * @param default_unit  when a number is given without unit we use default_unit
 * @param erase_sign if true, number signs are not taken into account
 */
duration com::centreon::agent::duration_from_string(
    const std::string_view& duration_str,
    char default_unit,
    bool erase_sign) {
  static re2::RE2 duration_regex("(-?\\d+[sSmMhHdDwW]?)");

  duration ret{0};
  std::string_view captured;
  std::string_view copy_str = duration_str;
  while (RE2::Consume(&copy_str, duration_regex, &captured)) {
    char unit = default_unit;
    if (*captured.rbegin() > '9') {
      unit = *captured.rbegin();
      captured = captured.substr(0, captured.size() - 1);
    }

    int value = 0;
    if (!absl::SimpleAtoi(captured, &value)) {
      throw exceptions::msg_fmt("fail to parse this duration:{}", duration_str);
    }
    if (erase_sign && value < 0) {
      value = -value;
    }
    switch (unit) {
      case 's':
      case 'S':
        ret += std::chrono::seconds(value);
        break;
      case 'm':
      case 'M':
        ret += std::chrono::minutes(value);
        break;
      case 'h':
      case 'H':
        ret += std::chrono::hours(value);
        break;
      case 'd':
      case 'D':
        ret += std::chrono::hours(value * 24);
        break;
      case 'w':
      case 'W':
        ret += std::chrono::hours(value * 24 * 7);
        break;
    }
  }
  return ret;
}

/**
 * @brief update check interval of a check
 *
 * @param cmd_name name of command (entered by user in centreon UI)
 * @param last_check_interval
 */
void checks_statistics::add_interval_stat(const std::string& cmd_name,
                                          const duration& last_check_interval) {
  auto it = _stats.find(cmd_name);
  if (it == _stats.end()) {
    _stats.insert({cmd_name, last_check_interval, {}});
  } else {
    _stats.get<0>().modify(it, [last_check_interval](check_stat& it) {
      it.last_check_interval = last_check_interval;
    });
  }
}

/**
 * @brief update check duration of a check
 *
 * @param cmd_name name of command (entered by user in centreon UI)
 * @param last_check_duration
 */
void checks_statistics::add_duration_stat(const std::string& cmd_name,
                                          const duration& last_check_duration) {
  auto it = _stats.find(cmd_name);
  if (it == _stats.end()) {
    _stats.insert({cmd_name, {}, last_check_duration});
  } else {
    _stats.get<0>().modify(it, [last_check_duration](check_stat& it) {
      it.last_check_duration = last_check_duration;
    });
  }
}

const std::array<std::string_view, 4> check::status_label = {
    "OK", "WARNING", "CRITICAL", "UNKNOWN"};

std::string_view check::status_to_label(int status) {
  if (status >= 0 && status < (int)status_label.size()) {
    return status_label[status];
  }
  return status_to_label(e_status::unknown);
}

/**
 * @brief Construct a new check::check object
 *
 * @param io_context
 * @param logger
 * @param first_start_expected start expected
 * @param serv
 * @param cnf
 * @param handler
 * @param stat statistics of the checks
 * @param credentials_decrypt key used to decrypt the encrypted event
 * handler command lines, null when command lines are not encrypted
 * @param cmd_executor function called to run the expanded event handler
 * command lines
 */
check::check(const std::shared_ptr<asio::io_context>& io_context,
             const std::shared_ptr<spdlog::logger>& logger,
             time_point first_start_expected,
             const Service& serv,
             const engine_to_agent_request_ptr& cnf,
             completion_handler&& handler,
             const checks_statistics::pointer& stat,
             const std::shared_ptr<common::crypto::aes256>& credentials_decrypt,
             command_executor&& cmd_executor)
    : _start_expected_normal(first_start_expected,
                             serv.check_interval()
                                 ? std::chrono::seconds(serv.check_interval())
                                 : std::chrono::seconds(300)),
      _start_expected_retry(first_start_expected,
                            serv.retry_interval()
                                ? std::chrono::seconds(serv.retry_interval())
                                : std::chrono::seconds(60)),
      _service(serv),
      _conf(cnf),
      _time_out_timer(*io_context),
      _completion_handler(handler),
      _stat(stat),
      _credentials_decrypt(credentials_decrypt),
      _command_executor(std::move(cmd_executor)),
      _io_context(io_context),
      _logger(logger) {}

/**
 * @brief start timeout timer and init some flags used by timeout and completion
 * must be called first by daughter check class
 * @code {.c++}
 * void my_check::start_check(const duration & timeout) {
 *    if (!_start_check(timeout))
 *       return;
 *    ....do job....
 * }
 * @endcode
 *
 *
 * @param timeout
 * @return true if check can be done, false otherwise
 */
bool check::_start_check(const duration& timeout) {
  if (_running_check) {
    SPDLOG_LOGGER_ERROR(_logger, "check for service {} is already running",
                        _service.service_description());
    asio::post(*_io_context,
               [me = shared_from_this(), to_call = _completion_handler]() {
                 to_call(me, e_status::unknown,
                         std::vector<com::centreon::common::perfdata>(),
                         {"a check is already running"});
               });
    return false;
  }
  _running_check = true;
  _start_timeout_timer(_custom_timeout.value_or(timeout));
  SPDLOG_LOGGER_TRACE(_logger, "start check for service {}",
                      _service.service_description());

  time_point now = std::chrono::system_clock::now();

  if (_last_start.time_since_epoch().count() != 0) {
    _stat->add_interval_stat(get_command_name(), now - _last_start);
  }

  _last_start = now;

  return true;
}

/**
 * @brief start check timeout timer
 *
 * @param timeout
 */
void check::_start_timeout_timer(const duration& timeout) {
  _time_out_timer.expires_after(timeout);
  _time_out_timer.async_wait(
      [me = shared_from_this(), start_check_index = _running_check_index](
          const boost::system::error_code& err) {
        me->_timeout_timer_handler(err, start_check_index);
      });
}

/**
 * @brief timeout timer handler
 *
 * @param err
 * @param start_check_index
 */
void check::_timeout_timer_handler(const boost::system::error_code& err,
                                   unsigned start_check_index) {
  if (err) {
    return;
  }
  if (start_check_index == _running_check_index) {
    if (_event_handler_checker) {
      SPDLOG_LOGGER_ERROR(_logger, "check timeout for service {} event handler",
                          _service.service_description());
    } else {
      SPDLOG_LOGGER_ERROR(_logger, "check timeout for service {} cmd: {}",
                          _service.service_description(), get_command_name());
    }
    this->_on_timeout();
    on_completion(start_check_index, 3 /*unknown*/,
                  std::vector<com::centreon::common::perfdata>(),
                  {"Timeout at execution of " + get_command_line()});
  }
}

/**
 * @brief called when check is ended
 * _running_check is increased so that next check will be identified by this new
 * id. We also cancel timeout timer
 *
 * @param start_check_index
 * @param status
 * @param perfdata
 * @param outputs
 */
void check::on_completion(
    unsigned start_check_index,
    unsigned status,
    const std::vector<com::centreon::common::perfdata>& perfdata,
    const std::list<std::string>& outputs) {
  if (start_check_index == _running_check_index) {
    _time_out_timer.cancel();
    _running_check = false;
    ++_running_check_index;
    _stat->add_duration_stat(get_command_name(),
                             std::chrono::system_clock::now() - _last_start);
    calcul_status_confirmation(status);
    _completion_handler(shared_from_this(), status, perfdata, outputs);
  }
}

/**
 * @brief get a double value from a json number or a string containing a number
 *
 * @param cmd_name used to trace exception
 * @param field_name used to trace exception
 * @param val rapidjson value
 * @param must_be_positive if true, value must be positive
 * @throw exception-object if value is not a number
 * @return std::optional<double> set if value is not an empty string
 */
std::optional<double> check::get_double(const std::string& cmd_name,
                                        const char* field_name,
                                        const rapidjson::Value& val,
                                        bool must_be_positive) {
  double value;
  if (val.IsNumber()) {
    value = val.GetDouble();
  } else if (val.IsString()) {
    const char* to_conv = val.GetString();
    if (!*to_conv) {
      return {};
    }
    if (!absl::SimpleAtod(to_conv, &value)) {
      throw exceptions::msg_fmt("command: {}, parameter {} is not a number",
                                cmd_name, field_name);
    }
  } else {
    throw exceptions::msg_fmt("command: {}, parameter {} is not a number",
                              cmd_name, field_name);
  }
  if (must_be_positive && value < 0) {
    throw exceptions::msg_fmt("command: {}, {} is negative for parameter {}",
                              cmd_name, value, field_name);
  }
  return value;
}

/**
 * @brief get a string value from a json a string containing a number
 *
 * @param cmd_name used to trace exception
 * @param field_name used to trace exception
 * @param val rapidjson value
 * @throw exception-object if value is not a number
 * @return std::optional<string> set if value is not an empty string
 */
std::optional<std::string> check::get_string(const std::string& cmd_name,
                                             const char* field_name,
                                             const rapidjson::Value& val) {
  std::string value;
  if (val.IsString()) {
    value = val.GetString();
    if (value.empty()) {
      return {};
    }
  } else if (val.IsNumber()) {
    value = std::to_string(val.GetDouble());
  } else {
    throw exceptions::msg_fmt("command: {}, parameter {} is not a string",
                              cmd_name, field_name);
  }
  return value;
}

/**
 * @brief get a boolean value from a json object
 * It can be a boolean value or a string containing a boolean
 *
 * @param cmd_name
 * @param field_name
 * @param val
 * @throw exception-object if value is not a boolean
 * @return std::optional<bool>
 */
std::optional<bool> check::get_bool(const std::string& cmd_name,
                                    const char* field_name,
                                    const rapidjson::Value& val) {
  bool value;
  if (val.IsBool()) {
    value = val.GetBool();
  } else if (val.IsString()) {
    const char* to_conv = val.GetString();
    if (!*to_conv) {
      return {};
    }
    if (!absl::SimpleAtob(to_conv, &value)) {
      throw exceptions::msg_fmt("command: {}, parameter {} is not a boolean",
                                cmd_name, field_name);
    }
  } else {
    throw exceptions::msg_fmt("command: {}, parameter {} is not a boolean",
                              cmd_name, field_name);
  }
  return value;
}

/**
 * @brief decide if status is confirmed and compute next delay
 * according to current status, last status, max_attempts, retry_interval
 * It updates check last_status and status_confirmed
 * @param check
 * @param status
 */
void check::calcul_status_confirmation(unsigned status) {
  const unsigned last_status = get_last_status();
  const bool prev_confirmed = get_status_confirmed();
  const bool is_ok = (status == e_status::ok);
  const int max_attempts = std::max<int>(1, get_max_attempts());
  const bool was_problem = (last_status > 0);
  bool event_handler_to_run = false;

  // ---- Case 1: OK (recovery handling) --------------------------------------
  if (is_ok) {
    // OK inherits HARD/SOFT from *previous* problem confirmation.
    // - If previous problem was HARD, the recovery is HARD (status_confirmed =
    // true).
    // - If previous problem was SOFT, the recovery is SOFT (status_confirmed =
    // false).
    if (was_problem) {
      event_handler_to_run = true;
      set_status_confirmed(prev_confirmed);
      // - If previous confirmed was true, reset attempts.
      if (prev_confirmed)
        set_current_attempt(1);
      else {
        // it s a soft recovery
        increment_cur_attempt();
      }
    } else {
      // - If previous ok was HARD, nothing to do (confirmed = true).
      // - if last_status == -1 it s the first status we consider it as hard ok
      // - If previous ok was SOFT, SOFT recovery.
      if (!prev_confirmed) {
        set_status_confirmed(true);
        set_current_attempt(1);
      }
    }

  } else {
    // ---- Case 2: Non-OK (SOFT/HARD problem progression)
    // - If was_problem, increment attempt.
    // - If coming from OK or a different non-OK, reset attempt to 1.

    if (!was_problem) {
      event_handler_to_run = true;
    }
    if (!get_status_confirmed()) {
      event_handler_to_run = true;
    }
    if (last_status != status) {
      event_handler_to_run = true;
    }
    if (was_problem && get_current_attempt() < max_attempts) {
      increment_cur_attempt();
      set_status_confirmed(false);
    } else if (!was_problem) {
      set_current_attempt(1);
      set_status_confirmed(false);
    }

    if (get_current_attempt() >= max_attempts) {
      if (!get_status_confirmed()) {
        set_status_confirmed(true);  // Problem is now HARD.
      }
    }
  }

  set_last_status(status);
  if (event_handler_to_run) {
    _run_event_handler();
  }
}

/**
 * @brief run the event handlers of this check
 *
 * Called by calcul_status_confirmation when a status transition must raise
 * the event handler. Executes the global event handler and the per
 * host/service event handler, each one only when it is defined.
 * Each command line is expanded and executed by _run_command.
 */
void check::_run_event_handler() {
  if (!event_handler_enable::instance().is_enabled(_service.host_id(),
                                                   _service.service_id()))
    return;
  if (!_service.global_event_handler().empty()) {
    _run_command(_service.global_event_handler());
  }
  if (!_service.event_handler().empty()) {
    _run_command(_service.event_handler());
  }
}

/**
 * @brief expand an event handler command line and give it to the command
 * executor
 *
 * The command line, possibly encrypt::-prefixed, is first decrypted with
 * the credentials given at construction: on decryption failure an error is
 * logged and nothing is executed. Then the state macros resolved
 * by the CMA are substituted: HOSTSTATE, HOSTSTATETYPE and HOSTATTEMPT for
 * a host, SERVICESTATE, SERVICESTATETYPE and SERVICEATTEMPT for a service
 * (they are not expanded earlier by engine so that the values reported here
 * are the ones of the state transition that raised the handler).
 * Finally the command executor injected at construction is invoked with this
 * check as second argument, so that the scheduler can schedule the handler
 * execution as a pseudo check (see scheduler::_run_event_handler).
 *
 * @param raw_cmd event handler command line as configured in engine
 */
void check::_run_command(const std::string& raw_cmd) {
  std::string_view status;
  if (!_service.service_id()) {
    switch (_last_status) {
      // engine uses the code of a passive host result as its state
      case e_status::ok:
        status = "UP";
        break;
      case e_status::critical:
        status = "UNREACHABLE";
        break;
      default:
        status = "DOWN";
        break;
    }
  } else {
    status = status_to_label(_last_status);
  }
  std::string attempt = std::to_string(_current_attempt);
  std::string_view state_type = _status_confirmed ? "HARD" : "SOFT";
  std::string command_line = raw_cmd;

  try {
    decrypt_command_line(command_line, _credentials_decrypt);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(
        _logger, "Fail to decrypt event handler command for service {}: {}",
        _service.service_description(), e.what());
    return;
  }

  if (!_service.service_id())
    absl::StrReplaceAll({{"$HOSTSTATE$", status},
                         {"$HOSTSTATETYPE$", state_type},
                         {"$HOSTATTEMPT$", attempt}},
                        &command_line);
  else
    absl::StrReplaceAll({{"$SERVICESTATE$", status},
                         {"$SERVICESTATETYPE$", state_type},
                         {"$SERVICEATTEMPT$", attempt}},
                        &command_line);
  if (_command_executor) {
    SPDLOG_LOGGER_DEBUG(
        _logger, "service {} ({}/{}): schedule event handler, {} {} attempt {}",
        _service.service_description(), _service.host_id(),
        _service.service_id(), status, state_type, attempt);
    _command_executor(command_line, shared_from_this());
  }
}

void check::decrypt_command_line(
    std::string& command_line,
    const std::shared_ptr<common::crypto::aes256>& credentials_decrypt) {
  if (credentials_decrypt && !command_line.compare(0, 9, "encrypt::")) {
    command_line =
        credentials_decrypt->decrypt(std::string_view(command_line).substr(9));
  }
}
