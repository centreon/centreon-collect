/**
 * Copyright 2011 - 2021 Centreon (https://www.centreon.com/)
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

#include <arpa/inet.h>
#include <gtest/gtest.h>

#include "broker/core/bbdo/broker_stream.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/config/applier/modules.hh"
#include "com/centreon/broker/misc/misc.hh"
#include "com/centreon/broker/misc/string.hh"
#include "com/centreon/broker/misc/variant.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/neb/service.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::misc;
using com::centreon::common::log_v2::log_v2;

class into_memory : public io::stream {
 public:
  into_memory() : io::stream("into_memory"), _memory() {}
  ~into_memory() override {}

  bool read(std::shared_ptr<io::data>& d,
            time_t deadline = (time_t)-1) override {
    (void)deadline;
    if (_memory.empty())
      return false;
    std::shared_ptr<io::raw> raw(new io::raw);
    raw->get_buffer() = std::move(_memory);
    _memory.clear();
    d = raw;
    return true;
  }

  int write(std::shared_ptr<io::data> const& d) override {
    _memory = std::static_pointer_cast<io::raw>(d)->get_buffer();
    return 1;
  }

  int32_t stop() override { return 0; }

  std::vector<char> const& get_memory() const { return _memory; }
  std::vector<char>& get_mutable_memory() { return _memory; }

 private:
  std::vector<char> _memory;
};

class OutputTest : public ::testing::Test {
 protected:
  std::shared_ptr<spdlog::logger> _logger;

 public:
  void SetUp() override {
    _logger = log_v2::instance().get(log_v2::CORE);
    io::data::broker_id = 0;
    try {
      config::applier::init<config::applier::broker_state>(0, "broker_test", 0);
    } catch (std::exception const& e) {
      (void)e;
    }
    std::shared_ptr<persistent_cache> pcache(std::make_shared<persistent_cache>(
        "/tmp/broker_test_cache", log_v2::instance().get(log_v2::CORE)));
  }

  void TearDown() override {
    // The cache must be destroyed before the applier deinit() call.
    config::applier::deinit();
    ::remove("/tmp/broker_test_cache");
    ::remove(log_v2::instance().filename().c_str());
  }
};

// When a script is correctly loaded and a neb event has to be sent
// Then this event is translated into a Lua table and sent to the lua write()
// function.
TEST_F(OutputTest, WriteService) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(std::make_shared<neb::service>());
  svc->host_id = 12345;
  svc->service_id = 18;
  svc->output = "Bonjour";
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<into_memory> memory_stream(std::make_shared<into_memory>());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);
  std::vector<char> const& mem1 = memory_stream->get_memory();

  ASSERT_EQ(mem1.size(), 276u);
  // The size is 276 - 16: 16 is the header size.
  ASSERT_EQ(htonl(*reinterpret_cast<uint32_t const*>(&mem1[0] + 150)),
            0x55667788u);
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0] + 2)), 260u);
  ASSERT_EQ(htonl(*reinterpret_cast<uint32_t const*>(&mem1[0] + 91)), 12345u);
  ASSERT_EQ(std::string(&mem1[0] + 265), "Bonjour");

  ASSERT_EQ(std::string(&mem1[0] + 265), "Bonjour");
  svc->host_id = 78113;
  svc->service_id = 18;
  svc->output = "Conjour";
  stm.write(svc);
  std::vector<char> const& mem2 = memory_stream->get_memory();

  ASSERT_EQ(mem2.size(), 276u);
  ASSERT_EQ(htonl(*reinterpret_cast<uint32_t const*>(&mem1[0] + 91)), 78113u);
  // The size is 276 - 16: 16 is the header size.
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0] + 2)), 260u);

  // Check checksum
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0])), 33491u);

  ASSERT_EQ(std::string(&mem1[0] + 265), "Conjour");
}

TEST_F(OutputTest, WriteLongService) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  auto svc = std::make_shared<neb::service>();
  svc->host_id = 12;
  svc->service_id = 18;
  svc->output.reserve(70000);
  char c = 'A';
  for (uint32_t i = 0; i < 70000; i++) {
    svc->output.push_back(c++);
    if (c > 'Z')
      c = 'A';
  }

  std::shared_ptr<io::stream> stream;
  std::shared_ptr<into_memory> memory_stream(new into_memory());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);
  std::vector<char> const& mem1 = memory_stream->get_memory();

  ASSERT_EQ(mem1.size(), 70285u);

  // The buffer is too big. So it is splitted into several -- here 2 -- buffers.
  // They are concatenated, keeped into the same block, but a new header is
  // inserted in the "middle" of the buffer: Something like this:
  //     HEADER | BUFFER1 | HEADER | BUFFER2
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0] + 2)), 0xffffu);
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0])), 48152u);

  ASSERT_EQ(htonl(*reinterpret_cast<uint32_t const*>(&mem1[0] + 91)), 12u);

  // Second block
  // We have 70285 = HeaderSize + block1 + HeaderSize + block2
  //      So 70285 = 16         + 0xffff + 16         + 4718
  ASSERT_EQ(
      htons(*reinterpret_cast<uint16_t const*>(&mem1[0] + 16 + 65535 + 2)),
      4718u);

  // Check checksum
  ASSERT_EQ(htons(*reinterpret_cast<uint16_t const*>(&mem1[0] + 16 + 65535)),
            10233u);
}

TEST_F(OutputTest, WriteReadService) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(new neb::service);
  svc->host_id = 12345;
  svc->service_id = 18;

  svc->output.reserve(1000000);
  char c = 'a';
  for (uint32_t i = 0; i < svc->output.capacity(); i++) {
    svc->output.push_back(c++);
    if (c > 'z')
      c = 'a';
    ASSERT_EQ(svc->output.size(), i + 1);
  }

  svc->perf_data.reserve(1000000);
  c = '0';
  for (uint32_t i = 0; i < svc->perf_data.capacity(); i++) {
    svc->perf_data.push_back(c++);
    if (c > '9')
      c = '0';
    ASSERT_EQ(svc->perf_data.size(), i + 1);
  }
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<into_memory> memory_stream(new into_memory());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);

  std::shared_ptr<io::data> e;
  stm.read(e, time(nullptr) + 1000);
  std::shared_ptr<neb::service> new_svc =
      std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(svc->output, new_svc->output);
  ASSERT_EQ(svc->perf_data, new_svc->perf_data);
  ASSERT_EQ(svc->last_time_ok, new_svc->last_time_ok);
}

TEST_F(OutputTest, ShortPersistentFile) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service_status> svc(new neb::service_status);
  svc->host_id = 12345;
  svc->service_id = 18;
  svc->acknowledged = true;

  svc->output.reserve(1000);
  char c = 'a';
  for (uint32_t i = 0; i < svc->output.capacity(); i++) {
    svc->output.push_back(c++);
    if (c > 'z')
      c = 'a';
  }

  svc->perf_data.reserve(100);
  c = '0';
  for (uint32_t i = 0; i < 100; i++) {
    svc->perf_data.push_back(c++);
    if (c > '9')
      c = '0';
  }
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<io::stream> mf(
      new persistent_file("/tmp/test_output", nullptr));
  mf->write(svc);

  std::shared_ptr<io::data> e;
  mf.reset();

  mf.reset(new persistent_file("/tmp/test_output"));
  mf->read(e, 0);

  std::shared_ptr<neb::service_status> new_svc =
      std::static_pointer_cast<neb::service_status>(e);
  ASSERT_EQ(svc->acknowledged, new_svc->acknowledged);
  ASSERT_EQ(svc->output, new_svc->output);
  ASSERT_EQ(svc->perf_data, new_svc->perf_data);

  std::remove("/tmp/test_output");
}

TEST_F(OutputTest, LongPersistentFile) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(new neb::service);
  svc->host_id = 12345;
  svc->service_id = 18;
  svc->acknowledged = true;

  svc->output.reserve(100000);
  char c = 'a';
  for (uint32_t i = 0; i < svc->output.capacity(); i++) {
    svc->output.push_back(c++);
    if (c > 'z')
      c = 'a';
  }

  svc->perf_data.reserve(100000);
  c = '0';
  for (uint32_t i = 0; i < svc->perf_data.capacity(); i++) {
    svc->perf_data.push_back(c++);
    if (c > '9')
      c = '0';
  }
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<io::stream> mf(new persistent_file("/tmp/long_output"));
  mf->write(svc);

  std::shared_ptr<io::data> e;
  mf.reset();

  mf.reset(new persistent_file("/tmp/long_output"));
  mf->read(e, 0);

  std::shared_ptr<neb::service> new_svc =
      std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(svc->acknowledged, new_svc->acknowledged);
  ASSERT_EQ(svc->output, new_svc->output);
  ASSERT_EQ(svc->perf_data, new_svc->perf_data);

  std::remove("/tmp/long_output");
}

TEST_F(OutputTest, WriteReadBadChksum) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(new neb::service);
  svc->host_id = 12345;
  svc->service_id = 18;

  svc->output = "ServiceOutput";
  svc->perf_data = "value=18.0";
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<into_memory> memory_stream(std::make_shared<into_memory>());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);
  /* Duplication of the serialized service in the stream. */
  std::vector<char> m1(memory_stream->get_memory().begin(),
                       memory_stream->get_memory().end());

  svc->perf_data = "metric=3.14";
  svc->output = "SecondOutput";
  stm.write(svc);
  auto& m = memory_stream->get_mutable_memory();
  m.insert(m.end(), m1.begin(), m1.end());
  /* Corruption of the first chksum. */
  m[0]++;

  std::shared_ptr<io::data> e;
  stm.read(e, time(nullptr) + 1000);
  std::shared_ptr<neb::service> new_svc =
      std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(new_svc->output, std::string("ServiceOutput"));
  ASSERT_EQ(new_svc->perf_data, std::string("value=18.0"));
}

TEST_F(OutputTest, ServiceTooShort) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(new neb::service);
  svc->host_id = 12345;
  svc->service_id = 18;

  svc->output = "ServiceOutput";
  svc->perf_data = "value=18.0";
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<io::stream> stream;
  std::shared_ptr<into_memory> memory_stream(std::make_shared<into_memory>());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);
  /* Duplication of the serialized service in the stream. */
  std::vector<char> m1(memory_stream->get_memory().begin(),
                       memory_stream->get_memory().end());

  svc->perf_data = "metric=3.14";
  svc->output = "SecondOutput";
  stm.write(svc);
  auto& m = memory_stream->get_mutable_memory();
  /* The first event is short cut by 10 bytes. */
  m.erase(m.end() - 10, m.end());
  m.insert(m.end(), m1.begin(), m1.end());

  std::shared_ptr<io::data> e;
  /* Here, we still can read the first event even if it is corrupted. */
  stm.read(e, time(nullptr) + 1000);
  std::shared_ptr<neb::service> new_svc =
      std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(new_svc->output, std::string("SecondOutput"));
  ASSERT_NE(new_svc->perf_data, std::string("metric=3.14"));

  /* We cannot read the second one. */
  stm.read(e, time(nullptr) + 1000);
  new_svc = std::static_pointer_cast<neb::service>(e);
  ASSERT_TRUE(e == nullptr);
}

TEST_F(OutputTest, ServiceTooShortAndAGoodOne) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  std::shared_ptr<neb::service> svc(new neb::service);
  svc->host_id = 12345;
  svc->service_id = 18;

  svc->output = "ServiceOutput";
  svc->perf_data = "value=18.0";
  svc->last_time_ok = timestamp(0x55667788);  // 0x1cbe991a83

  std::shared_ptr<io::stream> stream;
  std::shared_ptr<into_memory> memory_stream(std::make_shared<into_memory>());
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(svc);
  /* Duplication of the serialized service in the stream. */
  std::vector<char> m1(memory_stream->get_memory().begin(),
                       memory_stream->get_memory().end());

  svc->perf_data = "metric=3.14";
  svc->output = "SecondOutput";
  stm.write(svc);
  auto& m = memory_stream->get_mutable_memory();
  /* The first event is short cut by 10 bytes. */
  m1.insert(m1.end(), m.begin(), m.end());
  m.erase(m.end() - 12, m.end());
  m.insert(m.end(), m1.begin(), m1.end());

  std::shared_ptr<io::data> e;
  /* Here, we still can read the first event even if it is corrupted. */
  stm.read(e, time(nullptr) + 1000);
  std::shared_ptr<neb::service> new_svc =
      std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(new_svc->output, std::string("SecondOutput"));
  ASSERT_NE(new_svc->perf_data, std::string("metric=3.14"));

  /* We cannot read the second one. */
  /* But the third is readable. */
  stm.read(e, time(nullptr) + 1000);
  new_svc = std::static_pointer_cast<neb::service>(e);
  ASSERT_EQ(new_svc->output, std::string("SecondOutput"));
  ASSERT_EQ(new_svc->perf_data, std::string("metric=3.14"));
}

/**
 * @brief Build a protobuf service status whose payload has exactly the given
 * size.
 *
 * @param size The wanted size, 0 for an empty message.
 *
 * @return The event.
 */
static std::shared_ptr<neb::pb_service_status> make_service_status(
    size_t size) {
  auto retval = std::make_shared<neb::pb_service_status>();
  retval->source_id = 3;
  retval->destination_id = 5;
  if (size > 0) {
    auto& obj = retval->mut_obj();
    std::string output(size, 'a');
    for (size_t i = 0; i < size; i++)
      output[i] = 'a' + i % 26;
    obj.set_output(output);
    // We remove what is taken by the tag and the length of the string.
    output.resize(size - (obj.ByteSizeLong() - size));
    obj.set_output(output);
  }
  return retval;
}

class ProtobufOutputTest : public OutputTest,
                           public ::testing::WithParamInterface<size_t> {};

// Given a protobuf event of a given size
// When it is written on a BBDO stream
// Then it is cut into packets with a good header, the last one is smaller than
// 0xffff bytes, and the payloads put together are the serialized message.
TEST_P(ProtobufOutputTest, Packets) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  auto event = make_service_status(GetParam());
  ASSERT_EQ(event->obj().ByteSizeLong(), GetParam());

  auto memory_stream = std::make_shared<into_memory>();
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(event);

  const std::vector<char>& mem = memory_stream->get_memory();
  constexpr size_t header_size = 16;
  auto get_short = [&mem](size_t pos) {
    uint16_t value;
    memcpy(&value, &mem[pos], sizeof(value));
    return ntohs(value);
  };
  auto get_int = [&mem](size_t pos) {
    uint32_t value;
    memcpy(&value, &mem[pos], sizeof(value));
    return ntohl(value);
  };

  std::string payload;
  size_t pos = 0;
  size_t packet_count = 0;
  size_t packet_size;
  do {
    ASSERT_LE(pos + header_size, mem.size());
    ASSERT_EQ(get_short(pos), misc::crc16_ccitt(&mem[pos + 2], 14));
    packet_size = get_short(pos + 2);
    ASSERT_EQ(get_int(pos + 4), neb::pb_service_status::static_type());
    ASSERT_EQ(get_int(pos + 8), 3u);
    ASSERT_EQ(get_int(pos + 12), 5u);
    pos += header_size;
    ASSERT_LE(pos + packet_size, mem.size());
    payload.append(mem.data() + pos, packet_size);
    pos += packet_size;
    ++packet_count;
  } while (packet_size == 0xffff);

  ASSERT_EQ(pos, mem.size());
  ASSERT_EQ(packet_count, GetParam() / 0xffff + 1);
  ASSERT_TRUE(payload == event->obj().SerializeAsString());
}

// Given a protobuf event of a given size, followed by a small one of the same
// type
// When they are read from a BBDO stream
// Then both of them are received, and they are not mixed.
TEST_P(ProtobufOutputTest, WriteRead) {
  config::applier::modules modules(_logger);
  modules.load_file("./broker/lib/10-neb.so");

  auto first = make_service_status(GetParam());
  auto second = make_service_status(0);
  second->mut_obj().set_host_id(12);
  second->mut_obj().set_service_id(18);

  auto memory_stream = std::make_shared<into_memory>();
  bbdo::broker_stream stm(config::applier::broker_state::instance(), true);
  stm.set_substream(memory_stream);
  stm.set_coarse(false);
  stm.set_negotiate(false);
  stm.negotiate(bbdo::stream::negotiate_first);
  stm.write(first);
  std::vector<char> mem = memory_stream->get_memory();
  stm.write(second);
  std::vector<char>& all = memory_stream->get_mutable_memory();
  all.insert(all.begin(), mem.begin(), mem.end());

  for (const auto& expected : {first, second}) {
    std::shared_ptr<io::data> d;
    ASSERT_TRUE(stm.read(d, time(nullptr) + 1000));
    ASSERT_TRUE(d);
    ASSERT_EQ(d->type(), neb::pb_service_status::static_type());
    ASSERT_EQ(d->source_id, 3u);
    ASSERT_EQ(d->destination_id, 5u);
    ASSERT_TRUE(std::static_pointer_cast<neb::pb_service_status>(d)
                    ->obj()
                    .SerializeAsString() ==
                expected->obj().SerializeAsString());
  }
}

INSTANTIATE_TEST_SUITE_P(
    Sizes,
    ProtobufOutputTest,
    ::testing::Values(0, 100, 0xfffe, 0xffff, 0x10000, 2 * 0xffff, 200000));
