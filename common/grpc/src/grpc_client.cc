/*
** Copyright 2024 Centreon
**
** Licensed under the Apache License, Version 2.0 (the "License");
** you may not use this file except in compliance with the License.
** You may obtain a copy of the License at
**
**     http://www.apache.org/licenses/LICENSE-2.0
**
** Unless required by applicable law or agreed to in writing, software
** distributed under the License is distributed on an "AS IS" BASIS,
** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
** See the License for the specific language governing permissions and
** limitations under the License.
**
** For more information : contact@centreon.com
*/

#include <cstdlib>

#include <grpcpp/create_channel.h>
#include "grpcpp/security/credentials.h"

#include "com/centreon/common/grpc/grpc_client.hh"

using namespace com::centreon::common::grpc;

#ifdef _WIN32
/**
 * @brief Force gRPC to use the OS-native (getaddrinfo-based) DNS resolver
 * instead of its default c-ares resolver.
 *
 */
static void force_native_dns_resolver() {
  if (!std::getenv("GRPC_DNS_RESOLVER")) {
    _putenv_s("GRPC_DNS_RESOLVER", "native");
  }
}
#endif

/**
 * @brief Certificate verifier that unconditionally accepts any peer.
 *
 * Used for the TLS_SKIP_VERIFY_CA_AND_HOST channel (CA bootstrap), where the
 * server identity is validated via CA-fingerprint instead of the TLS checks.
 */
class skip_all_certificate_verifier
    : public ::grpc::experimental::ExternalCertificateVerifier {
 public:
  bool Verify(::grpc::experimental::TlsCustomVerificationCheckRequest*,
              std::function<void(::grpc::Status)>,
              ::grpc::Status* sync_status) override {
    if (sync_status)
      *sync_status = ::grpc::Status::OK;
    return true;
  }
  void Cancel(
      ::grpc::experimental::TlsCustomVerificationCheckRequest*) override {}
};

/**
 * @brief Build the TLS credentials of the modes that relax the verification
 * of the server certificate (TLS_SKIP_VERIFY_CA_AND_HOST, TLS_SKIP_VERIFY_HOST,
 * TLS_SKIP_VERIFY_CA).
 *
 * @param conf configuration: security mode, CA, client certificate and key
 * @return std::shared_ptr<::grpc::ChannelCredentials>
 */
static std::shared_ptr<::grpc::ChannelCredentials> relaxed_tls_credentials(
    const grpc_config& conf) {
  ::grpc::experimental::TlsChannelCredentialsOptions options;
  switch (conf.get_security_mode()) {
    case grpc_config::TLS_SKIP_VERIFY_HOST: {
      // the chain is verified against the configured CA (system roots when
      // none), the host name verifier is replaced by a no-op one
      std::vector<::grpc::experimental::IdentityKeyCertPair> identity;
      if (!conf.get_cert().empty() && !conf.get_key().empty()) {
        identity.push_back({conf.get_key(), conf.get_cert()});
      }
      if (!conf.get_ca().empty() || !identity.empty()) {
        options.set_certificate_provider(
            std::make_shared<
                ::grpc::experimental::StaticDataCertificateProvider>(
                conf.get_ca(), identity));
        if (!conf.get_ca().empty()) {
          options.watch_root_certs();
        }
        if (!identity.empty()) {
          options.watch_identity_key_cert_pairs();
        }
      }
      options.set_verify_server_certs(true);
      options.set_check_call_host(false);
      options.set_certificate_verifier(
          std::make_shared<::grpc::experimental::NoOpCertificateVerifier>());
    } break;
    case grpc_config::TLS_SKIP_VERIFY_CA:
      // the chain is not verified, the endpoint host must be in the server
      // certificate, at the handshake and on each call
      options.set_verify_server_certs(false);
      options.set_certificate_verifier(
          std::make_shared<
              ::grpc::experimental::HostNameCertificateVerifier>());
      break;
    default:  // TLS_SKIP_VERIFY_CA_AND_HOST
      // neither the chain nor the host name, at the handshake and on each call
      options.set_verify_server_certs(false);
      options.set_check_call_host(false);
      options.set_certificate_verifier(
          ::grpc::experimental::ExternalCertificateVerifier::Create<
              skip_all_certificate_verifier>());
      break;
  }
  return ::grpc::experimental::TlsCredentials(options);
}

/**
 * @brief Construct a new grpc client base::grpc client base object
 *
 * @param conf
 * @param logger
 */
grpc_client_base::grpc_client_base(
    const grpc_config::pointer& conf,
    const std::shared_ptr<spdlog::logger>& logger)
    : _conf(conf), _logger(logger) {
#ifdef _WIN32
  force_native_dns_resolver();
#endif

  ::grpc::ChannelArguments args;
  args.SetInt(GRPC_ARG_KEEPALIVE_PERMIT_WITHOUT_CALLS, 1);
  args.SetInt(GRPC_ARG_KEEPALIVE_TIME_MS,
              conf->get_second_keepalive_interval() * 1000);
  args.SetInt(GRPC_ARG_KEEPALIVE_TIMEOUT_MS,
              conf->get_second_keepalive_interval() * 300);
  args.SetInt(GRPC_ARG_HTTP2_MAX_PINGS_WITHOUT_DATA, 0);
  if (!conf->get_ca_name().empty() &&
      conf->get_security_mode() == grpc_config::TLS_INSECURE)
    args.SetString(GRPC_SSL_TARGET_NAME_OVERRIDE_ARG, conf->get_ca_name());
  if (conf->is_compressed()) {
    grpc_compression_algorithm algo = grpc_compression_algorithm_for_level(
        GRPC_COMPRESS_LEVEL_HIGH, calc_accept_all_compression_mask());

    const char* algo_name;
    if (grpc_compression_algorithm_name(algo, &algo_name)) {
      SPDLOG_LOGGER_DEBUG(_logger, "client this={:p} activate compression {}",
                          static_cast<void*>(this), algo_name);
    } else {
      SPDLOG_LOGGER_DEBUG(_logger,
                          "client this={:p} activate compression unknown",
                          static_cast<void*>(this));
    }
    args.SetCompressionAlgorithm(algo);
  }
  std::shared_ptr<::grpc::ChannelCredentials> creds;
  if (conf->is_crypted()) {
    if (conf->get_security_mode() == grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST ||
        conf->get_security_mode() == grpc_config::TLS_SKIP_VERIFY_HOST ||
        conf->get_security_mode() == grpc_config::TLS_SKIP_VERIFY_CA) {
      creds = relaxed_tls_credentials(*conf);
      SPDLOG_LOGGER_INFO(_logger,
                         "relaxed server verification (security mode {}) on "
                         "encrypted connection to {}",
                         static_cast<int>(conf->get_security_mode()),
                         conf->get_hostport());
    } else {
      ::grpc::SslCredentialsOptions ssl_opts = {conf->get_ca(), conf->get_key(),
                                                conf->get_cert()};
      SPDLOG_LOGGER_INFO(
          _logger,
          "encrypted connection to {} cert: {}..., key: {}..., ca: {}...",
          conf->get_hostport(), conf->get_cert().substr(0, 10),
          conf->get_key().substr(0, 10), conf->get_ca().substr(0, 10));
      creds = ::grpc::SslCredentials(ssl_opts);
    }
    if (!_conf->get_token().empty()) {
      std::shared_ptr<::grpc::CallCredentials> jwt =
          ::grpc::AccessTokenCredentials(_conf->get_token());
      creds = ::grpc::CompositeChannelCredentials(creds, jwt);
    }
  } else {
    SPDLOG_LOGGER_INFO(_logger, "unencrypted connection to {}",
                       conf->get_hostport());
    creds = ::grpc::InsecureChannelCredentials();
  }

  if (conf->get_second_max_reconnect_backoff() > 0) {
    args.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS,
                conf->get_second_max_reconnect_backoff() * 1000);
  }

  if (conf->get_max_message_length() > 0) {
    SPDLOG_LOGGER_DEBUG(_logger, "set max message length to {}",
                        conf->get_max_message_length());
    args.SetInt(GRPC_ARG_MAX_RECEIVE_MESSAGE_LENGTH,
                conf->get_max_message_length());
    args.SetInt(GRPC_ARG_MAX_SEND_MESSAGE_LENGTH,
                conf->get_max_message_length());
  }

  if (!conf->is_crypted() && !_conf->get_token().empty()) {
    // No TLS + token → use interceptors to inject Authorization header
    std::vector<std::unique_ptr<
        ::grpc::experimental::ClientInterceptorFactoryInterface>>
        interceptor_creators;
    interceptor_creators.emplace_back(
        std::make_unique<TokenInterceptorFactory>(_conf->get_token()));

    SPDLOG_LOGGER_DEBUG(
        _logger, "creating insecure gRPC channel with token interceptor");

    _channel = ::grpc::experimental::CreateCustomChannelWithInterceptors(
        conf->get_hostport(), creds, args, std::move(interceptor_creators));
  } else {
    // Either secure channel (TLS) or no token: normal channel
    _channel = ::grpc::CreateCustomChannel(conf->get_hostport(), creds, args);
  }
}
