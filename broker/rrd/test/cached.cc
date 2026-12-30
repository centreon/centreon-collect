/**
 * Copyright 2020 Centreon (https://www.centreon.com/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 *
 */

#include "com/centreon/broker/rrd/cached.hh"
#include <absl/cleanup/cleanup.h>
#include <absl/strings/str_split.h>

#include <gtest/gtest.h>

using namespace com::centreon::exceptions;
using namespace com::centreon::broker;

/**
 * Reads one line from socket, the commands of the client being sent in
 * separate writes that a single read may receive together: what follows the
 * line stays in data.
 */
template <typename Socket>
static std::string read_line(Socket& socket, std::string& data) {
  while (data.find('\n') == std::string::npos) {
    char buf[128];
    size_t n = socket.read_some(asio::buffer(buf, sizeof(buf)));
    data.append(buf, n);
  }
  size_t eol = data.find('\n');
  std::string line = data.substr(0, eol);
  data.erase(0, eol + 1);
  return line;
}

/**
 * Fake rrdcached: answers three UPDATE with a refusal, a success and another
 * error, and gives back the commands received.
 */
template <typename Socket>
static std::vector<std::string> answer_updates(Socket& socket) {
  static constexpr std::string_view answers[]{
      "-1 illegal attempt to update using time 100 when last update time is "
      "200.000000 (minimum one second step)\n",
      "0 errors, enqueued 1 value(s).\n",
      "-1 No such file: /tmp/rrd_cached_test.rrd\n"};
  std::vector<std::string> received;
  std::string data;
  for (std::string_view answer : answers) {
    received.push_back(read_line(socket, data));
    asio::write(socket, asio::buffer(answer.data(), answer.size()));
  }
  return received;
}

/**
 * Sends the three UPDATE that answer_updates() expects and checks how each
 * answer is read.
 */
template <typename Cached>
static void check_updates(Cached& cached) {
  rrd::update_result r = cached.update(100, "1");
  EXPECT_EQ(r.outcome, rrd::update_outcome::refused);
  EXPECT_EQ(r.last_update, 200);
  r = cached.update(300, "2");
  EXPECT_EQ(r.outcome, rrd::update_outcome::written);
  r = cached.update(400, "3");
  EXPECT_EQ(r.outcome, rrd::update_outcome::failed);
}

TEST(RRDCached, LibExisting) {
  rrd::cached<asio::local::stream_protocol::socket> cached{"/tmp", 42};
  std::remove("/tmp/test_rrd");
  ASSERT_THROW(cached.open("/tmp/test_rrd"), msg_fmt);
  std::ofstream ofs("/tmp/test_rrd");
  ofs.close();
  cached.clean();
  ASSERT_NO_THROW(cached.open("/tmp/test_rrd"));
  cached.remove("/tmp/test_rrd");
  cached.remove("/tmp/test_rrd");
}

TEST(RRDCached, LibNew) {
  rrd::cached<asio::ip::tcp::socket> cached{"/tmp", 42};

  std::remove("/tmp/test_rrd");
  cached.open("/tmp/test_rrd", 3600, time(nullptr), 1);
  cached.remove("/tmp/test_rrd");
}

/* Each UPDATE waits for the answer of rrdcached: a refusal gives the last
 * update of the file, another error is neither written nor refused. */
TEST(RRDCached, UpdateLocal) {
  const std::string path{"/tmp/rrd_cached_test.sock"};
  ::unlink(path.c_str());
  auto cached =
      std::make_unique<rrd::cached<asio::local::stream_protocol::socket>>(
          "/tmp", 42);
  ASSERT_THROW(cached->update(100, "1"), msg_fmt);

  asio::io_context io;
  asio::local::stream_protocol::acceptor acceptor(
      io, asio::local::stream_protocol::endpoint(path));
  ASSERT_THROW(cached->connect_local("/tmp/rrd_cached_test_no_socket"),
               msg_fmt);
  /* The connection waits in the queue of the acceptor until accept(). */
  ASSERT_NO_THROW(cached->connect_local(path));

  std::vector<std::string> received;
  std::thread t{[&] {
    try {
      asio::local::stream_protocol::socket socket(io);
      acceptor.accept(socket);
      received = answer_updates(socket);
    } catch (const std::exception& e) {
      ADD_FAILURE() << "fake rrdcached: " << e.what();
    }
  }};
  /* Whatever fails below, the client is closed, which ends the fake
   * rrdcached, and the thread is joined. */
  absl::Cleanup stop = [&] {
    cached.reset();
    t.join();
    ::unlink(path.c_str());
    std::remove("/tmp/rrd_cached_test.rrd");
  };
  std::ofstream("/tmp/rrd_cached_test.rrd").close();
  cached->open("/tmp/rrd_cached_test.rrd");
  check_updates(*cached);
  std::move(stop).Invoke();

  ASSERT_EQ(received.size(), 3u);
  ASSERT_EQ(received[0], "UPDATE /tmp/rrd_cached_test.rrd 100:1");
  ASSERT_EQ(received[2], "UPDATE /tmp/rrd_cached_test.rrd 400:3");
}

/* Same answers through a TCP connection. */
TEST(RRDCached, UpdateRemote) {
  auto cached =
      std::make_unique<rrd::cached<asio::ip::tcp::socket>>("/tmp", 42);
  ASSERT_THROW(cached->update(100, "1"), msg_fmt);

  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(
      io, asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), 0));
  uint16_t port = acceptor.local_endpoint().port();
  ASSERT_THROW(cached->connect_remote("127.0.0.1", 2), msg_fmt);
  /* The connection waits in the queue of the acceptor until accept(). */
  ASSERT_NO_THROW(cached->connect_remote("127.0.0.1", port));

  std::vector<std::string> received;
  std::thread t{[&] {
    try {
      asio::ip::tcp::socket socket(io);
      acceptor.accept(socket);
      received = answer_updates(socket);
    } catch (const std::exception& e) {
      ADD_FAILURE() << "fake rrdcached: " << e.what();
    }
  }};
  /* Whatever fails below, the client is closed, which ends the fake
   * rrdcached, and the thread is joined. */
  absl::Cleanup stop = [&] {
    cached.reset();
    t.join();
    std::remove("/tmp/rrd_cached_test.rrd");
  };
  std::ofstream("/tmp/rrd_cached_test.rrd").close();
  cached->open("/tmp/rrd_cached_test.rrd");
  check_updates(*cached);
  std::move(stop).Invoke();

  ASSERT_EQ(received.size(), 3u);
  ASSERT_EQ(received[1], "UPDATE /tmp/rrd_cached_test.rrd 300:2");
}
