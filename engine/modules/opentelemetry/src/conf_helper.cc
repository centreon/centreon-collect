/**
 * Copyright 2026 Centreon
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

#include "conf_helper.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/macros/grab_host.hh"
#include "com/centreon/engine/macros/grab_service.hh"
#include "com/centreon/engine/macros/process.hh"

namespace com::centreon::engine::modules::opentelemetry {

/**
 * @brief check if a command line is allowed to be executed on this poller
 * results are cached in whitelist_cache until the whitelist instance changes
 *
 * @param cmd_line the command line to test
 * @param host_name name of the host on which the command would be executed
 * @param whitelist_cache cache of previous whitelist approvals
 * @return true the command is allowed by the whitelist
 * @return false the command is rejected by the whitelist
 */
static bool allowed_by_white_list(const std::string& cmd_line,
                                  const std::string& host_name,
                                  whitelist_cache& whitelist_cache) {
  configuration::whitelist& wchecker = configuration::whitelist::instance();

  if (wchecker.instance_id() != whitelist_cache.whitelist_instance_id) {
    whitelist_cache.whitelist_instance_id = wchecker.instance_id();
    whitelist_cache.data.clear();
  }

  auto cache_iter = whitelist_cache.data.find(cmd_line);
  if (cache_iter != whitelist_cache.data.end()) {
    return cache_iter->second;
  }
  bool allowed = wchecker.is_allowed_by_cma(cmd_line, host_name);

  whitelist_cache.data.emplace(cmd_line, allowed);
  return allowed;
};

/**
 * @brief build the event handler command line of a service
 * host and service macros are grabbed, then the raw command line of the
 * event handler command is expanded into cmdline
 * the result is rejected if not allowed by the whitelist
 *
 * $SERVICESTATE$, $SERVICESTATETYPE$ and $SERVICEATTEMPT$ are kept as is, the
 * agent resolves them when it runs the event handler
 *
 * @param event_handler_command event handler (command name!arg1!arg2...)
 * @param macros global macros
 * @param serv the service concerned by the event handler
 * @param global true for the global service event handler, false for the
 * event handler of the service
 * @param whitelist_cache cache of previous whitelist approvals
 * @param logger logger
 * @param cmdline output: the expanded event handler command line,
 * empty if the event handler cannot be used
 * @return true the event handler command line was built and allowed
 * @return false no event handler, unknown command or not allowed
 */
static bool _fill_service_event_handler(
    const std::string& event_handler_command,
    nagios_macros* macros,
    service& serv,
    bool global,
    whitelist_cache& whitelist_cache,
    const std::shared_ptr<spdlog::logger>& logger,
    std::string& cmdline) {
  cmdline.clear();
  if (event_handler_command.empty()) {
    return false;
  }
  auto cmd =
      global ? global_service_event_handler_ptr : serv.get_event_handler_ptr();

  if (!cmd) {
    SPDLOG_LOGGER_WARN(
        logger,
        "service {}: event handler command {} not found, not "
        "sent to the agent",
        serv.name(),
        event_handler_command.substr(0, event_handler_command.find('!')));
    return false;
  }

  std::shared_ptr<host> host = serv.get_host_ptr();
  if (host) {
    grab_host_macros_r(macros, host.get());
  }
  grab_service_macros_r(macros, &serv);

  macros->kept_macros.insert(
      {"SERVICESTATE", "SERVICESTATETYPE", "SERVICEATTEMPT"});
  std::string raw_cmdline;
  get_raw_command_line_r(macros, cmd, event_handler_command, raw_cmdline, 0);
  process_macros_r(macros, raw_cmdline, cmdline,
                   STRIP_ILLEGAL_MACRO_CHARS | ESCAPE_MACRO_CHARS);
  if (!allowed_by_white_list(cmdline, host ? host->name() : "",
                             whitelist_cache)) {
    SPDLOG_LOGGER_ERROR(
        logger,
        "service {}: event handler {} cannot be executed because of "
        "security restrictions on the poller. A whitelist has "
        "been defined, and it does not include this command.",
        serv.name(),
        event_handler_command.substr(0, event_handler_command.find('!')));
    SPDLOG_LOGGER_DEBUG(logger,
                        "service {}: event handler {} not allowed by whitelist",
                        serv.name(), event_handler_command);
    cmdline.clear();
    return false;
  }
  return true;
}

/**
 * @brief build the event handler command line of an host
 * host macros are grabbed, then the raw command line of the event handler
 * command is expanded into cmdline
 * the result is rejected if not allowed by the whitelist
 *
 * $HOSTSTATE$, $HOSTSTATETYPE$ and $HOSTATTEMPT$ are kept as is, the agent
 * resolves them when it runs the event handler
 *
 * @param event_handler_command event handler (command name!arg1!arg2...)
 * @param macros global macros
 * @param host the host concerned by the event handler
 * @param global true for the global host event handler, false for the event
 * handler of the host
 * @param whitelist_cache cache of previous whitelist approvals
 * @param logger logger
 * @param cmdline output: the expanded event handler command line,
 * empty if the event handler cannot be used
 * @return true the event handler command line was built and allowed
 * @return false no event handler, unknown command or not allowed
 */
static bool _fill_host_event_handler(
    const std::string& event_handler_command,
    nagios_macros* macros,
    host& host,
    bool global,
    whitelist_cache& whitelist_cache,
    const std::shared_ptr<spdlog::logger>& logger,
    std::string& cmdline) {
  cmdline.clear();
  if (event_handler_command.empty()) {
    return false;
  }
  auto cmd =
      global ? global_host_event_handler_ptr : host.get_event_handler_ptr();
  if (!cmd) {
    SPDLOG_LOGGER_WARN(
        logger,
        "host {}: event handler command {} not found, not sent "
        "to the agent",
        host.name(),
        event_handler_command.substr(0, event_handler_command.find('!')));
    return false;
  }

  grab_host_macros_r(macros, &host);
  macros->kept_macros.insert({"HOSTSTATE", "HOSTSTATETYPE", "HOSTATTEMPT"});
  std::string raw_cmdline;
  get_raw_command_line_r(macros, cmd, event_handler_command, raw_cmdline, 0);
  process_macros_r(macros, raw_cmdline, cmdline,
                   STRIP_ILLEGAL_MACRO_CHARS | ESCAPE_MACRO_CHARS);
  if (!allowed_by_white_list(cmdline, host.name(), whitelist_cache)) {
    SPDLOG_LOGGER_ERROR(
        logger,
        "host {}: event handler {} cannot be executed because of "
        "security restrictions on the poller. A whitelist has "
        "been defined, and it does not include this command.",
        host.name(),
        event_handler_command.substr(0, event_handler_command.find('!')));
    SPDLOG_LOGGER_DEBUG(logger,
                        "host {}: event handler {} not allowed by whitelist",
                        host.name(), event_handler_command);
    cmdline.clear();
    return false;
  }
  return true;
}

/**
 * @brief extract the opentelemetry commands of a host and of its services
 * This function must be called from engine main thread, not grpc ones
 *
 * For each command, the global and the host/service event handler command
 * lines are also given to handler, with the event_handler_enabled flag of the
 * object. They are empty when not configured, not managed by the agent,
 * unknown or not allowed by the whitelist. The global enable_event_handlers
 * is not checked here: it is sent to the agent apart. The state macros of the
 * event handler command lines ($SERVICESTATE$, $HOSTSTATE$...) are left for
 * the agent to resolve.
 *
 * @param host_name name of the host supervised by the agent or telegraf
 * @param event_handler_ready false if the agent does not manage event
 * handlers (older CMA, telegraf): no event handler is built, and the
 * configured ones are logged once as not managed
 * @param handler callback called on every opentelemetry command found
 * @param whitelist_cache cache of previous whitelist approvals
 * @param logger logger
 * @return success handler accepted at least one command
 * @return unknown_host the host name was not found in the host list
 * @return no_cma_service no opentelemetry command found or none accepted
 */
e_get_otel_commands_ret get_otel_commands(
    const std::string& host_name,
    bool event_handler_ready,
    command_cb&& handler,
    whitelist_cache& whitelist_cache,
    const std::shared_ptr<spdlog::logger>& logger) {
  auto is_otl_command =
      [](const std::shared_ptr<commands::command>& to_test) -> bool {
    if (to_test) {
      if (to_test->get_type() == commands::command::e_type::otel)
        return true;
      if (to_test->get_type() == commands::command::e_type::forward) {
        return std::static_pointer_cast<commands::forward>(to_test)
                   ->get_sub_command()
                   ->get_type() == commands::command::e_type::otel;
      }
    }
    return false;
  };

  bool event_handler_not_ready_logged = false;
  auto log_event_handler_not_managed = [&]() {
    if (!event_handler_not_ready_logged) {
      event_handler_not_ready_logged = true;
      SPDLOG_LOGGER_WARN(logger,
                         "Event handlers are configured but this "
                         "agent does not manage them for host {}",
                         host_name);
    }
  };

  bool global_event_handler_not_ready_logged = false;
  auto log_global_event_handler_not_managed = [&]() {
    if (!global_event_handler_not_ready_logged) {
      global_event_handler_not_ready_logged = true;
      SPDLOG_LOGGER_INFO(logger,
                         "global Event handlers are configured but this "
                         "agent does not manage them for host {}",
                         host_name);
    }
  };

  e_get_otel_commands_ret ret = e_get_otel_commands_ret::no_cma_service;

  auto hst_iter = host::hosts.find(host_name);
  if (hst_iter == host::hosts.end()) {
    SPDLOG_LOGGER_ERROR(
        logger,
        "Agent with host name '{}' not found in host list; unable to extract "
        "OpenTelemetry commands for this agent",
        host_name);
    return e_get_otel_commands_ret::unknown_host;
  }
  std::shared_ptr<host> hst = hst_iter->second;
  std::string cmd_line;
  std::string global_event_handler;
  std::string event_handler;
  nagios_macros* macros(get_global_macros());

  // host check use otl?
  if (is_otl_command(hst->get_check_command_ptr())) {
    cmd_line = hst->get_check_command_line(macros);

    if (!pb_config.global_host_event_handler().empty()) {
      if (!event_handler_ready) {
        log_global_event_handler_not_managed();
      } else {
        _fill_host_event_handler(pb_config.global_host_event_handler(), macros,
                                 *hst, true, whitelist_cache, logger,
                                 global_event_handler);
      }
    }

    if (!hst->event_handler().empty()) {
      if (!event_handler_ready) {
        log_event_handler_not_managed();
      } else {
        _fill_host_event_handler(hst->event_handler(), macros, *hst, false,
                                 whitelist_cache, logger, event_handler);
      }
    }
    clear_volatile_macros_r(macros);

    if (allowed_by_white_list(cmd_line, hst->name(), whitelist_cache)) {
      if (handler(hst->check_command(), cmd_line, "", hst->host_id(), 0,
                  hst->check_interval(), hst->retry_interval(),
                  hst->max_check_attempts(), hst->check_period(),
                  hst->get_timezone(), global_event_handler, event_handler,
                  hst->event_handler_enabled(), logger)) {
        ret = e_get_otel_commands_ret::success;
      }
    } else {
      SPDLOG_LOGGER_ERROR(
          logger,
          "host {}: this command cannot be executed because of "
          "security restrictions on the poller. A whitelist has "
          "been defined, and it does not include this command.",
          host_name);
      SPDLOG_LOGGER_DEBUG(logger,
                          "host {}: command not allowed by whitelist {}",
                          host_name, cmd_line);
    }
  } else {
    SPDLOG_LOGGER_DEBUG(
        logger, "host {} doesn't use opentelemetry to do his check", host_name);
  }
  // services of host
  auto serv_iter = service::services_by_id.lower_bound({hst->host_id(), 0});
  for (; serv_iter != service::services_by_id.end() &&
         serv_iter->first.first == hst->host_id();
       ++serv_iter) {
    std::shared_ptr<service> serv = serv_iter->second;
    if (is_otl_command(serv->get_check_command_ptr())) {
      cmd_line = serv->get_check_command_line(macros);

      global_event_handler.clear();
      event_handler.clear();
      if (!pb_config.global_service_event_handler().empty()) {
        if (!event_handler_ready) {
          log_global_event_handler_not_managed();
        } else {
          _fill_service_event_handler(pb_config.global_service_event_handler(),
                                      macros, *serv, true, whitelist_cache,
                                      logger, global_event_handler);
        }
      }

      if (!serv->event_handler().empty()) {
        if (!event_handler_ready) {
          log_event_handler_not_managed();
        } else {
          _fill_service_event_handler(serv->event_handler(), macros, *serv,
                                      false, whitelist_cache, logger,
                                      event_handler);
        }
      }
      clear_volatile_macros_r(macros);

      if (allowed_by_white_list(cmd_line, hst->name(), whitelist_cache)) {
        if (handler(serv->check_command(), cmd_line, serv->name(),
                    serv->host_id(), serv->service_id(), serv->check_interval(),
                    serv->retry_interval(), serv->max_check_attempts(),
                    serv->check_period(), serv->get_timezone(),
                    global_event_handler, event_handler,
                    serv->event_handler_enabled(), logger)) {
          ret = e_get_otel_commands_ret::success;
        }
      } else {
        SPDLOG_LOGGER_ERROR(
            logger,
            "service {}: this command cannot be executed because of "
            "security restrictions on the poller. A whitelist has "
            "been defined, and it does not include this command.",
            serv->name());

        SPDLOG_LOGGER_DEBUG(logger,
                            "service {}: command not allowed by whitelist {}",
                            serv->name(), cmd_line);
      }
    } else {
      SPDLOG_LOGGER_DEBUG(
          logger,
          "host {} service {} doesn't use opentelemetry to do his check",
          host_name, serv->name());
    }
  }
  return ret;
}
}  // namespace com::centreon::engine::modules::opentelemetry