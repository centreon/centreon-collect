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

#include <openssl/evp.h>
#include <openssl/x509.h>

#include "agent.grpc.pb.h"
#include "agent_info.hh"
#include "diagnostic.hh"
#include "grpcpp/support/status.h"
#include "streaming_server.hh"

#include "com/centreon/common/grpc/grpc_server.hh"
#include "common/crypto/cert_tree.hh"

/**
 * Reverse mode of the diagnostic: the agent listens and Engine connects to it.
 */

namespace com::centreon::agent {

using common::grpc::grpc_config;
using diagnostic_detail::split_endpoint;
using exceptions::msg_fmt;

namespace {

/**
 * @brief State shared between the diagnostic thread and the gRPC threads of
 * the reverse mode server.
 */
class incoming_state {
 public:
  /**
   * empty_conf: a configuration without any check is received, a complete one
   * may follow
   */
  enum class e_state {
    waiting,
    refused,
    connected,
    closed,
    empty_conf,
    conf_received
  };

 private:
  mutable std::mutex _protect;
  std::condition_variable _cv;
  e_state _state = e_state::waiting;
  std::string _detail;
  AgentConfiguration _conf;

 public:
  void set(e_state state, const std::string& detail) {
    {
      std::lock_guard l(_protect);
      _state = state;
      _detail = detail;
    }
    _cv.notify_all();
  }

  void set_conf(const AgentConfiguration& conf) {
    {
      std::lock_guard l(_protect);
      _state = conf.services_size() == 0 ? e_state::empty_conf
                                         : e_state::conf_received;
      _conf = conf;
    }
    _cv.notify_all();
  }

  /**
   * @brief the stream ended: it is an error only if no configuration came
   */
  void set_closed(const std::string& detail) {
    {
      std::lock_guard l(_protect);
      if (_state != e_state::connected) {
        return;
      }
      _state = e_state::closed;
      _detail = detail;
    }
    _cv.notify_all();
  }

  /**
   * @brief wait until the state leaves `from` or the timeout expires
   *
   * @return the state, `from` on timeout
   */
  e_state wait_change(e_state from, std::chrono::seconds timeout) {
    std::unique_lock l(_protect);
    _cv.wait_for(l, timeout, [this, from] { return _state != from; });
    return _state;
  }

  e_state state() const {
    std::lock_guard l(_protect);
    return _state;
  }

  std::string get_detail() {
    std::lock_guard l(_protect);
    return _detail;
  }

  AgentConfiguration get_conf() {
    std::lock_guard l(_protect);
    return _conf;
  }
};

/**
 * @brief Reactor of an Engine connection in reverse mode: sends AgentInfo and
 * waits for the first AgentConfiguration that contains checks: Engine may send
 * an empty one before it receives AgentInfo, as it doesn't know the host yet.
 * It deletes itself in OnDone.
 */
class diagnostic_reactor
    : public ::grpc::ServerBidiReactor<MessageToAgent, MessageFromAgent> {
  std::shared_ptr<incoming_state> _state;
  MessageFromAgent _init;
  MessageToAgent _received;

  /**
   * writing: AgentInfo is being written
   * finish_after_write: the stream ends once AgentInfo is written
   * written: AgentInfo is written
   * finished: Finish has been called
   */
  enum class e_stream_state { writing, finish_after_write, written, finished };

  std::mutex _protect;
  e_stream_state _stream_state = e_stream_state::writing;

  /**
   * @brief Finish is called once, and only after the pending write ends.
   */
  void _finish() {
    std::lock_guard l(_protect);
    switch (_stream_state) {
      case e_stream_state::writing:
        _stream_state = e_stream_state::finish_after_write;
        break;
      case e_stream_state::written:
        _stream_state = e_stream_state::finished;
        Finish(::grpc::Status::OK);
        break;
      default:
        break;
    }
  }

 public:
  diagnostic_reactor(std::shared_ptr<incoming_state> state,
                     const std::string& host,
                     const std::string& host_template,
                     const std::shared_ptr<spdlog::logger>& logger)
      : _state(std::move(state)) {
    fill_agent_info(host, host_template, _init.mutable_init(), logger);
    StartWrite(&_init);
    StartRead(&_received);
  }

  void OnWriteDone(bool) override {
    std::lock_guard l(_protect);
    if (_stream_state == e_stream_state::finish_after_write) {
      _stream_state = e_stream_state::finished;
      Finish(::grpc::Status::OK);
    } else if (_stream_state == e_stream_state::writing) {
      _stream_state = e_stream_state::written;
    }
  }

  void OnReadDone(bool ok) override {
    if (!ok) {
      _state->set_closed("stream closed by Engine before any configuration");
      _finish();
      return;
    }
    if (_received.has_config()) {
      _state->set_conf(_received.config());
      if (_received.config().services_size() > 0) {
        _finish();
        return;
      }
    }
    StartRead(&_received);
  }

  void OnDone() override { delete this; }
};

/**
 * @brief Reverse mode server of the diagnostic: same token check as
 * streaming_server, but no scheduler.
 */
class diagnostic_server : public common::grpc::grpc_server_base,
                          public ReversedAgentService::CallbackService {
  std::shared_ptr<incoming_state> _state;
  const std::string _host;
  const std::string _host_template;
  std::shared_ptr<spdlog::logger> _logger;

 public:
  diagnostic_server(const std::shared_ptr<grpc_config>& conf,
                    const std::shared_ptr<spdlog::logger>& logger,
                    std::shared_ptr<incoming_state> state,
                    std::string host,
                    std::string host_template)
      : grpc_server_base(conf, logger),
        _state(std::move(state)),
        _host(std::move(host)),
        _host_template(std::move(host_template)),
        _logger(logger) {}

  bool start() {
    _init([this](::grpc::ServerBuilder& builder) {
      builder.RegisterService(this);
    });
    return initialized();
  }

  ::grpc::ServerBidiReactor<MessageToAgent, MessageFromAgent>* Import(
      ::grpc::CallbackServerContext* context) override {
    std::chrono::system_clock::time_point exp_time;
    ::grpc::Status status = is_token_valid(context, exp_time);
    if (!status.ok()) {
      _state->set(
          incoming_state::e_state::refused,
          fmt::format("{} ({})", status.error_message(), context->peer()));
      return new ImmediateFinishReactor(status);
    }
    if (_state->state() != incoming_state::e_state::waiting) {
      return new ImmediateFinishReactor(::grpc::Status::OK);
    }
    _state->set(incoming_state::e_state::connected, context->peer());
    return new diagnostic_reactor(_state, _host, _host_template, _logger);
  }
};

}  // namespace

/**
 * @brief reverse mode: the agent listens and Engine connects to it
 */
bool diagnostic::_run_server() {
  const std::string& endpoint = _conf.get_endpoint();
  _info(fmt::format(
      "reverse connection: the agent listens on {} and Engine connects to it",
      endpoint));

  // can the agent listen on this interface and port?
  {
    auto [host, port] = split_endpoint(endpoint);
    asio::io_context io_context;
    asio::ip::tcp::resolver resolver(io_context);
    boost::system::error_code ec;
    auto endpoints =
        resolver.resolve(host, port, asio::ip::resolver_base::passive, ec);
    if (!ec && endpoints.empty()) {
      ec = asio::error::host_not_found;
    }
    if (!ec) {
      asio::ip::tcp::acceptor acceptor(io_context);
      const asio::ip::tcp::endpoint listen_endpoint = *endpoints.begin();
      acceptor.open(listen_endpoint.protocol(), ec);
      if (!ec) {
#ifdef _WIN32
        // on Windows, SO_REUSEADDR lets a socket take a port already in use
        acceptor.set_option(
            asio::detail::socket_option::boolean<SOL_SOCKET,
                                                 SO_EXCLUSIVEADDRUSE>(true),
            ec);
#else
        acceptor.set_option(asio::socket_base::reuse_address(true), ec);
#endif
        if (!ec) {
          acceptor.bind(listen_endpoint, ec);
        }
      }
      if (!ec) {
        acceptor.listen(asio::socket_base::max_listen_connections, ec);
      }
    }
    if (ec) {
      return _fail(fmt::format(
          "the agent can't listen on {}: {} => something else is listening "
          "(the agent service?) or the interface is not available; stop the "
          "agent and run the diagnostic again",
          endpoint, ec.message()));
    }
  }
  _ok(fmt::format("the agent can listen on {}", endpoint));

  if (_conf.use_encryption()) {
    if (!_check_tls_files()) {
      return false;
    }
    try {
      if (_cert.empty() || _key.empty()) {
        throw msg_fmt(
            "public_cert and private_key are mandatory for a TLS server");
      }
      std::unique_ptr<X509, decltype(&X509_free)> cert(
          common::crypto::cert_tree::load_cert_from_string(_cert), &X509_free);
      std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
          common::crypto::cert_tree::load_key_from_string(_key, ""),
          &EVP_PKEY_free);
      if (!cert || !key) {
        throw msg_fmt("can't load the certificate or the key");
      }
      if (X509_check_private_key(cert.get(), key.get()) != 1) {
        throw msg_fmt("the private key doesn't match the certificate");
      }
    } catch (const std::exception& e) {
      return _fail(fmt::format(
          "fail to start the TLS server: {} => check public_cert and "
          "private_key",
          e.what()));
    }
  } else {
    _warn(
        "connection without TLS: not allowed in production, the agent stops "
        "after one hour");
  }

  auto state = std::make_shared<incoming_state>();
  std::shared_ptr<diagnostic_server> server;
  try {
    server = std::make_shared<diagnostic_server>(
        _grpc_conf(_conf.get_security_mode()), _logger, state, _conf.get_host(),
        _conf.get_host_template());
    if (!server->start()) {
      throw msg_fmt("gRPC server not started");
    }
  } catch (const std::exception& e) {
    return _fail(fmt::format("fail to start the {}server on {}: {}",
                             _conf.use_encryption() ? "TLS " : "", endpoint,
                             e.what()));
  }
  _ok(fmt::format("the agent listens on {}{}", endpoint,
                  _conf.use_encryption() ? " with TLS" : ""));

  _info(fmt::format("waiting for a connection from Engine (at most {}s)",
                    _options.incoming_connection.count()));
  incoming_state::e_state result = state->wait_change(
      incoming_state::e_state::waiting, _options.incoming_connection);

  bool ret;
  switch (result) {
    case incoming_state::e_state::waiting:
      ret = _fail(fmt::format(
          "nothing has tried to connect to the agent within {}s (or the TLS "
          "handshake failed) => check the Engine configuration: address and "
          "port of the agent, encryption",
          _options.incoming_connection.count()));
      break;
    case incoming_state::e_state::refused:
      ret = _fail(fmt::format(
          "Engine connected but the agent refused its token: {} => check the "
          "token of the agent and the token sent by Engine",
          state->get_detail()));
      break;
    default:
      _ok(fmt::format("connection from Engine accepted: {}",
                      state->get_detail()));
      if (result == incoming_state::e_state::connected) {
        result = state->wait_change(incoming_state::e_state::connected,
                                    _options.exchange);
      }
      if (result == incoming_state::e_state::empty_conf) {
        result = state->wait_change(incoming_state::e_state::empty_conf,
                                    _options.empty_configuration);
      }
      if (result == incoming_state::e_state::conf_received ||
          result == incoming_state::e_state::empty_conf) {
        ret = _check_received_configuration(state->get_conf());
      } else if (result == incoming_state::e_state::closed) {
        ret = _fail(fmt::format("connection from Engine closed: {}",
                                state->get_detail()));
      } else {
        ret = _fail(
            fmt::format("no configuration received from Engine within {}s",
                        _options.exchange.count()));
      }
      break;
  }
  server->shutdown(std::chrono::seconds(1));
  return ret;
}

}  // namespace com::centreon::agent
