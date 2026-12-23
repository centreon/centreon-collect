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

#include "agent.grpc.pb.h"
#include "agent_info.hh"
#include "diagnostic.hh"
#include "grpc_ca_bootstrap.hh"

/**
 * Direct mode of the diagnostic: the agent connects to Engine.
 */

namespace com::centreon::agent {

using common::grpc::grpc_config;
using diagnostic_detail::split_endpoint;

namespace {

/**
 * @brief Translate the status of a failed Export stream into an advice.
 */
std::string exchange_failure_message(const ::grpc::Status& status,
                                     const std::string& endpoint,
                                     std::chrono::seconds timeout) {
  switch (status.error_code()) {
    case ::grpc::StatusCode::UNAUTHENTICATED:
      return fmt::format(
          "Engine at {} refused the agent: {} => check the token of the agent "
          "and the tokens trusted by Engine",
          endpoint, status.error_message());
    case ::grpc::StatusCode::UNIMPLEMENTED:
      return fmt::format(
          "the server at {} does not provide the agent service ({}) => check "
          "who is listening on the server: it must be the opentelemetry module "
          "of Engine",
          endpoint, status.error_message());
    case ::grpc::StatusCode::DEADLINE_EXCEEDED:
      return fmt::format(
          "no configuration received from Engine at {} within {}s => check "
          "that Engine is running and that its opentelemetry module accepts "
          "agents",
          endpoint, timeout.count());
    default:
      return fmt::format(
          "can't exchange with Engine at {} (gRPC status {}: {}) => check who "
          "is listening on the server",
          endpoint, static_cast<int>(status.error_code()),
          status.error_message());
  }
}

}  // namespace

/**
 * @brief Connect to an endpoint over TCP, to tell a timeout from a refusal
 * before any gRPC or TLS layer.
 *
 * @param endpoint "host:port"
 * @param timeout maximum duration of the connection
 * @param error filled with the error message when the connection fails
 * @return e_tcp_result
 */
diagnostic::e_tcp_result diagnostic::tcp_connect(
    const std::string& endpoint,
    std::chrono::milliseconds timeout,
    std::string& error) {
  auto [host, port] = split_endpoint(endpoint);
  asio::io_context io_context;
  asio::ip::tcp::resolver resolver(io_context);
  boost::system::error_code ec;
  auto endpoints = resolver.resolve(host, port, ec);
  if (ec) {
    error = ec.message();
    return e_tcp_result::unresolved;
  }

  // each address has its own timeout: Windows reports a refusal only after
  // retrying the SYN (about 2s), and localhost resolves to ::1 and 127.0.0.1
  bool any_timeout = false;
  bool any_refused = false;
  boost::system::error_code last_error;
  for (const auto& entry : endpoints) {
    asio::ip::tcp::socket socket(io_context);
    asio::steady_timer timer(io_context, timeout);
    bool timed_out = false;
    boost::system::error_code connect_error;
    socket.async_connect(entry.endpoint(),
                         [&](const boost::system::error_code& err) {
                           connect_error = err;
                           timer.cancel();
                         });
    timer.async_wait([&](const boost::system::error_code& err) {
      if (!err) {
        timed_out = true;
        boost::system::error_code ignored;
        socket.close(ignored);
      }
    });
    io_context.restart();
    io_context.run();

    if (timed_out || connect_error == asio::error::timed_out) {
      any_timeout = true;
    } else if (!connect_error) {
      return e_tcp_result::connected;
    } else {
      last_error = connect_error;
      if (connect_error == asio::error::connection_refused) {
        any_refused = true;
      }
    }
  }

  if (any_timeout) {
    return e_tcp_result::timeout;
  }
  error = last_error.message();
  if (any_refused) {
    return e_tcp_result::refused;
  }
  return e_tcp_result::error;
}

/**
 * @brief Try to establish a connection (TCP + TLS handshake) without any RPC:
 * no token is sent.
 */
bool diagnostic::_probe(grpc_config::e_security_mode mode) const {
  try {
    bootstrap_grpc_client client(_grpc_conf(mode), _logger);
    std::shared_ptr<::grpc::Channel> channel = client.get_channel();
    return channel && channel->WaitForConnected(
                          std::chrono::system_clock::now() + _options.connect);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(_logger, "fail to connect to {}: {}",
                        _conf.get_endpoint(), e.what());
    return false;
  }
}

/**
 * @brief direct mode: the agent connects to Engine
 */
bool diagnostic::_run_client() {
  const std::string& endpoint = _conf.get_endpoint();
  _info(fmt::format("direct connection: the agent connects to Engine at {}",
                    endpoint));

  std::string error;
  switch (tcp_connect(endpoint, _options.connect, error)) {
    case e_tcp_result::connected:
      _ok(fmt::format("TCP connection to {} established", endpoint));
      break;
    case e_tcp_result::timeout:
      return _fail(fmt::format(
          "no answer from {} within {}s: a firewall probably drops the "
          "connection => check the path from this host with telnet {} {}",
          endpoint, _options.connect.count(), split_endpoint(endpoint).first,
          split_endpoint(endpoint).second));
    case e_tcp_result::refused:
      return _fail(fmt::format(
          "connection to {} refused: nothing is listening at this address and "
          "port => check the address and port of the opentelemetry module of "
          "Engine",
          endpoint));
    case e_tcp_result::unresolved:
      return _fail(
          fmt::format("can't resolve the host of {}: {}", endpoint, error));
    case e_tcp_result::error:
      return _fail(fmt::format(
          "can't connect to {}: {} => check the routing and the firewalls",
          endpoint, error));
  }

  const bool server_tls = _probe(grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST);

  if (!_conf.use_encryption()) {
    if (server_tls) {
      return _fail(fmt::format(
          "TLS is activated on the server {} but not on the agent => activate "
          "it on the agent (encryption)",
          endpoint));
    }
    _ok("TLS is activated neither on the agent nor on the server");
    _warn(
        "connection without TLS: not allowed in production, the agent stops "
        "after one hour");
    return _exchange(_grpc_conf(grpc_config::NONE));
  }

  if (!server_tls) {
    return _fail(fmt::format(
        "TLS is activated on the agent but the server {} doesn't accept a TLS "
        "connection => activate TLS on Engine (opentelemetry module "
        "configuration)",
        endpoint));
  }
  _ok("TLS is activated on the agent and on the server");

  if (!_check_tls_files()) {
    return false;
  }
  return _run_client_tls();
}

/**
 * @brief direct mode, TLS on both sides: connection with the configured
 * verification of the server certificate
 */
bool diagnostic::_run_client_tls() {
  if (_probe(_conf.get_security_mode())) {
    _ok("TLS connection established, the server certificate is verified");
    return _exchange(_grpc_conf(_conf.get_security_mode()));
  }
  _info(
      "TLS connection with verification of the server certificate failed, "
      "looking for the cause");
  return _run_client_skip_verify_ca();
}

/**
 * @brief in insecure mode with ca_name set, ca_name, not the endpoint host, is
 * the name expected in the server certificate
 */
bool diagnostic::_uses_ca_name() const {
  return _conf.get_security_mode() == grpc_config::TLS_INSECURE &&
         !_conf.get_ca_name().empty();
}

/**
 * @brief direct mode: is the CA the only problem?
 * TLS_SKIP_VERIFY_CA checks the endpoint host: with ca_name, the CA is tested
 * with TLS_SKIP_VERIFY_HOST, which checks the CA and no name, first.
 */
bool diagnostic::_run_client_skip_verify_ca() {
  grpc_config::e_security_mode skip_ca_mode = grpc_config::TLS_SKIP_VERIFY_CA;
  if (_uses_ca_name()) {
    if (_probe(grpc_config::TLS_SKIP_VERIFY_HOST)) {
      return _ca_name_not_in_certificate();
    }
    // the CA is wrong, ca_name can only be checked with the right CA
    if (!_probe(grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST)) {
      return _fail(fmt::format(
          "can't establish a TLS connection to {} even without verifying the "
          "server certificate",
          _conf.get_endpoint()));
    }
    skip_ca_mode = grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST;
  } else if (!_probe(grpc_config::TLS_SKIP_VERIFY_CA)) {
    return _run_client_skip_verify_host();
  }

  const std::string ca_source = _conf.get_ca_certificate_file().empty()
                                    ? std::string("the CAs of the system")
                                    : _conf.get_ca_certificate_file().string();

  if (_conf.get_ca_fingerprint().empty()) {
    _fail(fmt::format(
        "the server certificate is not certified by {} => set ca_certificate "
        "to the CA that signed the Engine certificate, or set fingerprint to "
        "download it",
        ca_source));
    if (_uses_ca_name()) {
      _info(fmt::format(
          "ca_name {} can only be checked once the server certificate is "
          "certified by the CA",
          _conf.get_ca_name()));
    }
    _warn(
        "the next step sends the token over a connection whose server is not "
        "verified");
    return _exchange(_grpc_conf(skip_ca_mode));
  }

  _info(fmt::format(
      "the server certificate is not certified by {} and a fingerprint is "
      "configured: downloading the CA from Engine",
      ca_source));
  if (!_check_ca_persistence()) {
    return false;
  }

  ca_bootstrap_workflow bootstrap(
      _conf, _source.reference, _grpc_conf(_conf.get_security_mode()), _logger);
  std::optional<std::string> ca = bootstrap.fetch_and_validate_ca();
  if (!ca) {
    return _fail(
        "the CA could not be downloaded from Engine or does not match the "
        "fingerprint => check the fingerprint in the agent configuration");
  }
  _ok("the CA downloaded from Engine matches the fingerprint (kept in memory, "
      "nothing is written)");
  _ca = *ca;

  if (_probe(_conf.get_security_mode())) {
    _ok("TLS connection established with the downloaded CA");
    return _exchange(_grpc_conf(_conf.get_security_mode()));
  }
  _info("TLS connection with the downloaded CA failed");
  return _run_client_skip_verify_host();
}

/**
 * @brief the CA certifies the server certificate but ca_name is not in it
 */
bool diagnostic::_ca_name_not_in_certificate() {
  _fail(fmt::format(
      "ca_name {} is not in the server certificate (subject or alternative "
      "names) => set ca_name to a name of the certificate",
      _conf.get_ca_name()));
  _warn(
      "the next step sends the token over a connection whose server is not "
      "verified");
  return _exchange(_grpc_conf(grpc_config::TLS_SKIP_VERIFY_HOST));
}

/**
 * @brief direct mode: is the host name the problem, with or without the CA?
 */
bool diagnostic::_run_client_skip_verify_host() {
  const std::string& endpoint = _conf.get_endpoint();
  if (_probe(grpc_config::TLS_SKIP_VERIFY_HOST)) {
    if (_uses_ca_name()) {
      return _ca_name_not_in_certificate();
    }
    _fail(fmt::format(
        "{} is not in the server certificate (subject or alternative names) "
        "=> connect with a name of the certificate, or set ca_name to it with "
        "encryption insecure",
        split_endpoint(endpoint).first));
    _warn(
        "the next step sends the token over a connection whose server is not "
        "verified");
    return _exchange(_grpc_conf(grpc_config::TLS_SKIP_VERIFY_HOST));
  }
  if (_probe(grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST)) {
    // with ca_name, reached only with the downloaded CA: the name can't be
    // checked
    _fail(_uses_ca_name()
              ? std::string("the server certificate is not certified by the "
                            "CA downloaded from Engine")
              : fmt::format("the server certificate is not certified by the "
                            "configured CA and {} is not in it",
                            split_endpoint(endpoint).first));
    _warn(
        "the next step sends the token over a connection whose server is not "
        "verified");
    return _exchange(_grpc_conf(grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST));
  }
  return _fail(fmt::format(
      "can't establish a TLS connection to {} even without verifying the "
      "server certificate",
      endpoint));
}

/**
 * @brief the CA bootstrap can write the CA file and reference it in the
 * configuration
 */
bool diagnostic::_check_ca_persistence() {
  std::filesystem::path ca_path = _options.bootstrap_ca_path.empty()
                                      ? get_default_bootstrap_ca_path(_logger)
                                      : _options.bootstrap_ca_path;
  std::string error;
  if (!_account->can_write(ca_path, error)) {
    return _fail(fmt::format(
        "the agent can't write the CA downloaded with the fingerprint to {}: "
        "{}",
        ca_path.string(), error));
  }
  // the CA bootstrap rewrites the JSON file, or writes the registry key
  if (!(_source.json_file
            ? _account->can_write(_source.reference, error)
            : _account->can_write_registry_key(_source.reference, error))) {
    return _fail(
        fmt::format("the agent can't update {} with the CA downloaded with the "
                    "fingerprint: {}",
                    _source.reference, error));
  }
  _ok(fmt::format("the agent can write a downloaded CA to {} and update {}",
                  ca_path.string(), _source.reference));
  return true;
}

/**
 * @brief open the agent stream, send AgentInfo and wait for the configuration
 */
bool diagnostic::_exchange(const std::shared_ptr<grpc_config>& conf) {
  _info(fmt::format(
      "sending the agent information and waiting for the configuration (at "
      "most {}s)",
      _options.exchange.count()));
  try {
    bootstrap_grpc_client client(conf, _logger);
    std::unique_ptr<AgentService::Stub> stub =
        AgentService::NewStub(client.get_channel());
    ::grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + _options.exchange);
    auto stream = stub->Export(&context);

    MessageFromAgent init;
    fill_agent_info(_conf.get_host(), _conf.get_host_template(),
                    init.mutable_init(), _logger);
    MessageToAgent received;
    bool conf_received = false;
    if (stream->Write(init)) {
      while (stream->Read(&received)) {
        if (received.has_config()) {
          conf_received = true;
          break;
        }
      }
    }
    if (!conf_received) {
      ::grpc::Status status = stream->Finish();
      return _fail(exchange_failure_message(status, _conf.get_endpoint(),
                                            _options.exchange));
    }
    context.TryCancel();
    stream->Finish();
    return _check_received_configuration(received.config());
  } catch (const std::exception& e) {
    return _fail(fmt::format("gRPC exchange with {} failed: {}",
                             _conf.get_endpoint(), e.what()));
  }
}

}  // namespace com::centreon::agent
