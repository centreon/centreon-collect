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

#include "com/centreon/broker/otlp/otlp_exporter.hh"

#include <gtest/gtest.h>

#include <future>

#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker::otlp;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace {

/* Accepts TCP connections on localhost and never answers: the gRPC channel
 * stays connecting, so an Export call stays pending until its deadline. */
class silent_collector {
  asio::io_context _io;
  asio::ip::tcp::acceptor _acceptor;
  std::vector<std::shared_ptr<asio::ip::tcp::socket>> _sockets;
  std::thread _thread;

  void _accept() {
    auto socket = std::make_shared<asio::ip::tcp::socket>(_io);
    _acceptor.async_accept(*socket,
                           [this, socket](const boost::system::error_code& ec) {
                             if (ec)
                               return;
                             _sockets.push_back(socket);
                             _accept();
                           });
  }

 public:
  silent_collector()
      : _acceptor(
            _io,
            asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)) {
    _accept();
    _thread = std::thread([this] { _io.run(); });
  }
  ~silent_collector() {
    _io.stop();
    _thread.join();
  }
  std::string hostport() const {
    return fmt::format("127.0.0.1:{}", _acceptor.local_endpoint().port());
  }
};

}  // namespace

TEST(otlp_exporter_test, cancel_ends_the_pending_export) {
  silent_collector collector;
  auto conf = std::make_shared<com::centreon::common::grpc::grpc_config>(
      collector.hostport());
  auto exporter = std::make_shared<otlp_exporter>(
      conf, 60, log_v2::instance().get(log_v2::OTL), "test");

  /* Shared: on failure, the callback runs after the test has ended. */
  auto result = std::make_shared<std::promise<::grpc::StatusCode>>();
  auto done = result->get_future();
  exporter->export_async(
      {}, 0,
      [result](const ::grpc::Status& status,
               const exporter_base::ExportResponse&,
               uint64_t) { result->set_value(status.error_code()); });
  ASSERT_EQ(done.wait_for(std::chrono::milliseconds(500)),
            std::future_status::timeout)
      << "the silent collector keeps the call pending";

  exporter->cancel_exports();
  ASSERT_EQ(done.wait_for(std::chrono::seconds(5)), std::future_status::ready)
      << "a cancelled call ends before its deadline";
  EXPECT_EQ(done.get(), ::grpc::StatusCode::CANCELLED);
}
