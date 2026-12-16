/**
 * Copyright 2020-2024 Centreon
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
#include "com/centreon/broker/tcp/tcp_async.hh"

#include "com/centreon/common/pool.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::exceptions;
using namespace com::centreon::broker;
using namespace com::centreon::broker::tcp;
using log_v2 = com::centreon::common::log_v2::log_v2;

/**
 * @brief this option set the interval in seconds between two keepalive sent
 *
 */
using tcp_keep_alive_interval =
    asio::detail::socket_option::integer<IPPROTO_TCP, TCP_KEEPINTVL>;

/**
 * @brief this option set the delay after the first keepalive will be sent
 *
 */
using tcp_keep_alive_idle =
    asio::detail::socket_option::integer<IPPROTO_TCP, TCP_KEEPIDLE>;
/**
 * @brief this option set the maximum of not answered keepalive paquets
 *
 */
using tcp_keep_alive_cnt =
    asio::detail::socket_option::integer<IPPROTO_TCP, TCP_KEEPCNT>;
/**
 * This option takes an unsigned int as an argument.  When the value is greater
 * than 0, it specifies the maximum amount of time in milliseconds that
 * transmitted data may remain unacknowledged before TCP will forcibly close the
 * corresponding connection and return ETIMEDOUT to the ap‐ plication.  If the
 * option value is specified as 0, TCP will use the system default.
 *
 */
using tcp_user_timeout =
    asio::detail::socket_option::integer<IPPROTO_TCP, TCP_USER_TIMEOUT>;

std::shared_ptr<tcp_async> tcp_async::_instance;

/**
 * @brief Return the tcp_async singleton.
 *
 * @return A tcp_async singleton.
 */
tcp_async& tcp_async::instance() {
  assert(tcp_async::_instance);
  return *_instance;
}

/**
 * @brief Static function to initialize the tcp_sync object. It must be
 * executed before using the tcp_sync object and must be started after the
 * pool initialization.
 */
void tcp_async::load() {
  if (!_instance)
    _instance = std::shared_ptr<tcp_async>(new tcp_async);
  else {
    _instance->_logger->error("tcp_async instance already started.");
  }
}

/**
 * @brief This is the way to stop the tcp_sync instance. To call before the
 * pool unload since tcp_sync is heavily based on it.
 */
void tcp_async::unload() {
  if (_instance) {
    auto logger = _instance->_logger;
    _instance->stop_timer();
    _instance.reset();
    logger->debug("tcp_async instance unloaded.");
  }
}

/**
 * @brief Default constructor. Don't use it, it is private. Instead, call the
 * tcp_async::load() function to initialize it and then, use the instance()
 * method.
 */
tcp_async::tcp_async()
    : _clear_available_con_running(false),
      _logger{log_v2::instance().get(log_v2::TCP)} {}

/**
 * @brief Stop the timer that clears available connections.
 */
void tcp_async::stop_timer() {
  _logger->trace("tcp_async::stop_timer");
  {
    std::lock_guard<std::mutex> l(_acceptor_available_con_m);
    if (_clear_available_con_running) {
      _clear_available_con_running = false;
      _timer->cancel();
    }
    if (_timer)
      _timer.reset();
    _acceptors_to_retry.clear();
    if (_accept_retry_timer) {
      _accept_retry_timer->cancel();
      _accept_retry_timer.reset();
    }
  }
}

/**
 * @brief If the acceptor given in parameter has established a connection.
 * This method returns it. Otherwise, it returns an empty connection.
 *
 * @param acceptor The acceptor we want a connection to.
 *
 * @return A shared_ptr to a connection or nothing.
 */
tcp_connection::pointer tcp_async::get_connection(
    const std::shared_ptr<asio::ip::tcp::acceptor>& acceptor,
    uint32_t timeout_s) {
  auto end = std::chrono::system_clock::now() + std::chrono::seconds{timeout_s};
  tcp_connection::pointer accepted;
  {
    std::unique_lock<std::mutex> l(_acceptor_available_con_m);
    bool available = _acceptor_available_con_cv.wait_until(
        l, end, [this, a = acceptor.get()]() {
          return _acceptor_available_con.find(a) !=
                 _acceptor_available_con.end();
        });
    if (available) {
      auto conn_search = _acceptor_available_con.find(acceptor.get());
      accepted = conn_search->second.first;
      _acceptor_available_con.erase(conn_search);
    }
  }
  return accepted;
}

bool tcp_async::contains_available_acceptor_connections(
    asio::ip::tcp::acceptor* acceptor) const {
  std::lock_guard<std::mutex> l(_acceptor_available_con_m);
  return _acceptor_available_con.find(acceptor) !=
         _acceptor_available_con.end();
}

/**
 * @brief Create an ASIO acceptor listening on the given port. Once it is
 * operational, it begins to accept connections.
 *
 * @param port The port to listen on.
 *
 * @return The created acceptor as a shared_ptr.
 */
std::shared_ptr<asio::ip::tcp::acceptor> tcp_async::create_acceptor(
    const tcp_config::pointer& conf) {
  asio::ip::tcp::endpoint listen_endpoint;
  if (conf->get_host().empty())
    listen_endpoint =
        asio::ip::tcp::endpoint(asio::ip::tcp::v4(), conf->get_port());
  else {
    asio::ip::tcp::resolver resolver(
        com::centreon::common::pool::instance().io_context());
    boost::system::error_code ec;
    auto endpoints = resolver.resolve(conf->get_host(),
                                      std::to_string(conf->get_port()), ec);
    if (ec || endpoints.empty()) {
      _logger->error("TCP: error while resolving '{}' name: {}",
                     conf->get_host(), ec.message());
      listen_endpoint =
          asio::ip::tcp::endpoint(asio::ip::tcp::v4(), conf->get_port());
    } else {
      for (auto ep : endpoints) {
        listen_endpoint = ep;
        _logger->info("TCP: {} gives address {}", conf->get_host(),
                      listen_endpoint.address().to_string());
        if (ep.endpoint().address().is_v4())
          break;
      }
    }
  }
  auto retval{std::make_shared<asio::ip::tcp::acceptor>(
      com::centreon::common::pool::instance().io_context(),
      listen_endpoint)};  // the constructor has the
                          // reuse_address option true by default

  return retval;
}

/**
 * @brief this function works
 *
 * @param ec
 */
void tcp_async::_clear_available_con(boost::system::error_code ec) {
  if (ec)
    log_v2::instance()
        .get(log_v2::CORE)
        ->info("Available connections cleaning: {}", ec.message());
  else {
    std::lock_guard<std::mutex> l(_acceptor_available_con_m);
    if (_clear_available_con_running) {
      log_v2::instance()
          .get(log_v2::CORE)
          ->debug("Available connections cleaning");
      std::time_t now = std::time(nullptr);
      for (auto it = _acceptor_available_con.begin();
           it != _acceptor_available_con.end();) {
        if (now >= it->second.second + 10) {
          log_v2::instance()
              .get(log_v2::TCP)
              ->debug("Destroying connection to '{}'",
                      it->second.first->peer());
          it = _acceptor_available_con.erase(it);
        } else
          ++it;
      }
      if (!_acceptor_available_con.empty()) {
        _timer->expires_after(std::chrono::seconds(10));
        _timer->async_wait(std::bind(&tcp_async::_clear_available_con, this,
                                     std::placeholders::_1));
      } else
        _clear_available_con_running = false;
    } else
      log_v2::instance()
          .get(log_v2::CORE)
          ->debug("Available connections cleaner already stopped");
  }
}

/**
 * @brief Starts an asynchronous accept on the acceptor, unless stop_acceptor()
 * has already closed it. The IO context must be running. Also (re)arms the
 * timer that erases the connections not used within 10s.
 *
 * @param acceptor The acceptor to start.
 * @param conf The configuration of the acceptor.
 */
void tcp_async::start_acceptor(
    const std::shared_ptr<asio::ip::tcp::acceptor>& acceptor,
    const tcp_config::pointer& conf) {
  _logger->trace("Start acceptor");
  std::lock_guard<std::mutex> l(_acceptor_available_con_m);
  /* stop_acceptor() closes the acceptor under the same mutex. */
  if (!acceptor->is_open()) {
    SPDLOG_LOGGER_DEBUG(_logger, "TCP acceptor {}:{} closed, not restarted",
                        conf->get_host(), conf->get_port());
    return;
  }
  if (!_timer)
    _timer = std::make_unique<asio::steady_timer>(
        com::centreon::common::pool::instance().io_context());

  if (!_clear_available_con_running)
    _clear_available_con_running = true;

  _logger->debug("Reschedule available connections cleaning in 10s");
  _timer->expires_after(std::chrono::seconds(10));
  _timer->async_wait(
      [me = shared_from_this()](const boost::system::error_code& err) {
        me->_clear_available_con(err);
      });

  tcp_connection::pointer new_connection = std::make_shared<tcp_connection>(
      com::centreon::common::pool::io_context(), _logger);

  /* The accept operation fills the peer endpoint itself: once accepted, the
   * socket may already be closed by the peer and remote_endpoint() would fail.
   */
  auto peer = std::make_shared<asio::ip::tcp::endpoint>();

  _logger->debug("Waiting for a connection");
  acceptor->async_accept(new_connection->socket(), *peer,
                         [me = shared_from_this(), acceptor, new_connection,
                          peer, conf](const boost::system::error_code& ec) {
                           try {
                             me->handle_accept(acceptor, new_connection, *peer,
                                               ec, conf);
                           } catch (const std::exception& e) {
                             me->_retry_after_exception(acceptor, conf, e);
                           }
                         });
}

/**
 * @brief Handler of _accept_retry_timer: restarts the acceptors whose last
 * accept failed.
 *
 * @param ec An error code, set when the timer is cancelled by stop_timer().
 */
void tcp_async::_retry_accept(const boost::system::error_code& ec) {
  if (ec)
    return;
  std::vector<
      std::pair<std::shared_ptr<asio::ip::tcp::acceptor>, tcp_config::pointer>>
      acceptors;
  {
    std::lock_guard<std::mutex> l(_acceptor_available_con_m);
    acceptors.swap(_acceptors_to_retry);
  }
  /* Outside the lock: start_acceptor() takes the (non-recursive) mutex. */
  for (auto& [acceptor, conf] : acceptors) {
    try {
      start_acceptor(acceptor, conf);
    } catch (const std::exception& e) {
      _retry_after_exception(acceptor, conf, e);
    }
  }
}

/**
 * @brief Restarts the acceptor in 1s. Errors such as EMFILE last a while:
 * restarting it at once would spin on the acceptor.
 *
 * @param acceptor The acceptor to restart.
 * @param conf The configuration of the acceptor.
 */
void tcp_async::_retry_later(
    const std::shared_ptr<asio::ip::tcp::acceptor>& acceptor,
    const tcp_config::pointer& conf) {
  std::lock_guard<std::mutex> l(_acceptor_available_con_m);
  _acceptors_to_retry.emplace_back(acceptor, conf);
  if (!_accept_retry_timer)
    _accept_retry_timer = std::make_unique<asio::steady_timer>(
        com::centreon::common::pool::io_context());
  /* Armed by the first failing acceptor only: rearming it would cancel the
   * wait of the acceptors already in the list. */
  if (_acceptors_to_retry.size() == 1) {
    _accept_retry_timer->expires_after(std::chrono::seconds(1));
    _accept_retry_timer->async_wait(
        [me = shared_from_this()](const boost::system::error_code& err) {
          me->_retry_accept(err);
        });
  }
}

/**
 * @brief Called when an accept handler throws. An exception escaping an asio
 * handler would end its pool thread and leave the acceptor without a pending
 * accept: it is logged and the acceptor restarted in 1s.
 *
 * @param acceptor The acceptor whose handler threw.
 * @param conf The configuration of the acceptor.
 * @param e The exception.
 */
void tcp_async::_retry_after_exception(
    const std::shared_ptr<asio::ip::tcp::acceptor>& acceptor,
    const tcp_config::pointer& conf,
    const std::exception& e) {
  SPDLOG_LOGGER_ERROR(_logger, "TCP acceptor {}:{}: {}, retrying in 1s",
                      conf->get_host(), conf->get_port(), e.what());
  try {
    _retry_later(acceptor, conf);
  } catch (const std::exception& e2) {
    SPDLOG_LOGGER_CRITICAL(_logger,
                           "TCP acceptor {}:{} cannot be restarted: {}",
                           conf->get_host(), conf->get_port(), e2.what());
  }
}

/**
 * @brief Stop the acceptor.
 *
 * @param acceptor The acceptor to stop.
 */
void tcp_async::stop_acceptor(
    std::shared_ptr<asio::ip::tcp::acceptor> acceptor) {
  auto logger = log_v2::instance().get(log_v2::TCP);
  logger->debug("stop acceptor");
  std::lock_guard<std::mutex> l(_acceptor_available_con_m);
  boost::system::error_code ec;
  acceptor->cancel(ec);
  if (ec)
    logger->warn("Error while cancelling acceptor: {}", ec.message());
  acceptor->close(ec);
  if (ec)
    logger->warn("Error while closing acceptor: {}", ec.message());
}

/**
 * @brief The handler called after an async_accept.
 *
 * An error never stops the acceptor: until stop_acceptor() closes it, a new
 * accept is started at once after a success, and after 1s after an error.
 *
 * @param acceptor The acceptor accepting a connection.
 * @param new_connection The connection the accept fills.
 * @param peer The peer endpoint filled by the accept operation.
 * @param ec The error of the accept operation, if any.
 * @param conf The configuration of the acceptor.
 */
void tcp_async::handle_accept(std::shared_ptr<asio::ip::tcp::acceptor> acceptor,
                              tcp_connection::pointer new_connection,
                              const asio::ip::tcp::endpoint& peer,
                              const boost::system::error_code& ec,
                              const tcp_config::pointer& conf) {
  if (ec) {
    bool stopped = ec == asio::error::operation_aborted;
    if (!stopped) {
      /* stop_acceptor() closes the acceptor under this mutex. One closed after
       * this check is not restarted by start_acceptor(). */
      std::lock_guard<std::mutex> l(_acceptor_available_con_m);
      stopped = !acceptor->is_open();
    }
    if (stopped) {
      SPDLOG_LOGGER_INFO(_logger, "TCP acceptor {}:{} interrupted: {}",
                         conf->get_host(), conf->get_port(), ec.message());
      return;
    }
    SPDLOG_LOGGER_ERROR(_logger,
                        "TCP acceptor {}:{}: failed to accept a connection: "
                        "{}, retrying in 1s",
                        conf->get_host(), conf->get_port(), ec.message());
    _retry_later(acceptor, conf);
    return;
  }

  new_connection->set_peer(peer);
  SPDLOG_LOGGER_DEBUG(
      _logger, "TCP acceptor {}:{}: connection accepted from {}",
      conf->get_host(), conf->get_port(), new_connection->peer());
  std::time_t now = std::time(nullptr);
  _set_sock_opt(new_connection->socket(), conf, _logger);
  {
    std::lock_guard<std::mutex> l(_acceptor_available_con_m);
    _acceptor_available_con.insert(
        std::make_pair(acceptor.get(), std::make_pair(new_connection, now)));
  }
  _acceptor_available_con_cv.notify_all();
  start_acceptor(acceptor, conf);
}

/**
 * @brief Creates a connection to the given host on the given port.
 *
 * @param host The host to connect to.
 * @param port The port to use for the connection.
 *
 * @return A shared_ptr to the connection or an empty shared_ptr.
 */
tcp_connection::pointer tcp_async::create_connection(
    const tcp_config::pointer& conf) {
  _logger->trace("create connection to host {}:{}", conf->get_host(),
                 conf->get_port());
  tcp_connection::pointer conn = std::make_shared<tcp_connection>(
      com::centreon::common::pool::instance().io_context(), _logger,
      conf->get_host(), conf->get_port());
  asio::ip::tcp::socket& sock = conn->socket();

  boost::system::error_code err;
  asio::ip::tcp::resolver resolver(
      com::centreon::common::pool::instance().io_context());

  auto endpoints =
      resolver.resolve(conf->get_host(), std::to_string(conf->get_port()), err);

  if (err) {
    _logger->error("TCP: could not resolve {}:{}", conf->get_host(),
                   conf->get_port());
    throw msg_fmt(err.message());
  }

  asio::connect(sock, endpoints, err);

  if (err && err.value() == 111 /* Connection refused */) {
    _logger->error("TCP: Connection refused to {}:{}", conf->get_host(),
                   conf->get_port());
    throw std::system_error(err);
  }
  if (err) {
    _logger->error("TCP: could not connect to {}:{} : {}", conf->get_host(),
                   conf->get_port(), err.message());
    throw std::system_error(err);
  }
  _set_sock_opt(sock, conf, _logger);
  return conn;
}

void tcp_async::_set_sock_opt(asio::ip::tcp::socket& sock,
                              const tcp_config::pointer& conf,
                              const std::shared_ptr<spdlog::logger>& logger) {
  asio::socket_base::keep_alive option1(true);
  tcp_keep_alive_cnt option2(conf->get_keepalive_count());
  tcp_keep_alive_idle option3(conf->get_second_keepalive_interval());
  tcp_keep_alive_interval option4(conf->get_second_keepalive_interval());
  tcp_user_timeout option5(1000 * (conf->get_second_keepalive_interval() *
                                   (conf->get_keepalive_count() + 1)));
  boost::system::error_code err;
  sock.set_option(option1, err);
  if (err) {
    SPDLOG_LOGGER_ERROR(logger, "fail to set keepalive option {}",
                        err.message());
  } else {
    sock.set_option(option2, err);
    if (err) {
      SPDLOG_LOGGER_ERROR(logger, "fail to set keepalive cnt {}",
                          err.message());
    }
    sock.set_option(option3, err);
    if (err) {
      SPDLOG_LOGGER_ERROR(logger, "fail to set keepalive idle {}",
                          err.message());
    }
    sock.set_option(option4, err);
    if (err) {
      SPDLOG_LOGGER_ERROR(logger, "fail to set keepalive interval {}",
                          err.message());
    }
  }
  sock.set_option(option5, err);
  if (err)
    SPDLOG_LOGGER_ERROR(logger, "fail to set keepalive option");
}
