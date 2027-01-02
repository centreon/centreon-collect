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

#include <absl/strings/ascii.h>
#include <absl/strings/str_cat.h>
#include <absl/strings/strip.h>
#include <gtest/gtest.h>

#include "com/centreon/common/rapidjson_helper.hh"

#include "drive_size.hh"

extern std::shared_ptr<asio::io_context> g_io_context;

using namespace com::centreon::agent;
using namespace com::centreon::agent::check_drive_size_detail;

struct sample {
  std::string_view fs;
  std::string_view mount_point;
  uint64_t drive_type;
  std::string_view fs_format;
  uint64_t used;
  uint64_t total;
};

std::array<sample, 13> _samples = {
    {{"udev", "/dev",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 0, 6024132000},

     {"tmpfs", "/run",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 16760000, 1212868000},
     {"/dev/sda12", "/",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk, "ext4",
      136830444000, 346066920000},
     {"tmpfs", "/dev/shm",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 0, 6072708000},
     {"tmpfs", "/run/lock",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 4000, 5116000},
     {"tmpfs", "/sys/fs/cgroup",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 0, 6072708000},
     {"/dev/sda11", "/boot/efi",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk, "fat",
      24000, 524248000},
     {"/dev/sda5", "/data",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk, "fat32",
      3072708000, 6072708000},
     {"tmpfs", "/run/user/1001",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk,
      "other_format", 100000, 1214440000},
     {"A:\\", "",
      check_drive_size_detail::e_drive_fs_type::hr_storage_floppy_disk, "", 0,
      0},
     {"c:\\", "",
      check_drive_size_detail::e_drive_fs_type::hr_storage_fixed_disk, "ntfs",
      3072708000, 6072708000},
     {"D:\\", "",
      check_drive_size_detail::e_drive_fs_type::hr_storage_removable_disk, "",
      0, 0},
     {"Z:\\", "",
      check_drive_size_detail::e_drive_fs_type::hr_storage_network_disk,
      "vboxsharedfolderfs", 32212254720, 107374182400}}};

class drive_size_test : public ::testing::Test {
 public:
  Service serv;

  drive_size_test() {
    serv.set_service_description("serv");
    serv.set_command_name("cmd_name");
    serv.set_command_line("cmd_line");
  }

  static std::list<fs_stat> compute(
      filter& filt,
      const std::shared_ptr<spdlog::logger>& logger);

  static void SetUpTestCase() { drive_size_thread::os_fs_stats = compute; }
  static void TearDownTestCase() { check_drive_size::thread_kill(); }

  static void check_storage_perfs(
      const std::vector<com::centreon::common::perfdata>& perfs,
      std::string_view threshold_metric,
      std::vector<com::centreon::common::perfdata>* legacy_perfs);
};

std::list<fs_stat> drive_size_test::compute(
    filter& filt,
    const std::shared_ptr<spdlog::logger>&) {
  std::list<fs_stat> result;
  for (const auto& s : _samples) {
    if (filt.is_fs_allowed(s.fs, s.mount_point, spdlog::default_logger()) &&
        filt.is_allowed(s.fs, drive_fs_type_from_string(s.fs_format),
                        s.fs_format, static_cast<e_drive_fs_type>(s.drive_type),
                        spdlog::default_logger())) {
      result.emplace_back(s.fs, s.mount_point, s.used, s.total);
    }
  }
  return result;
}

/**
 * @brief check the perfdata that every storage check emits besides the
 * used_<mount point> or free_<mount point> one: count first, then after each
 * used_ or free_ perfdata, <mount point>#storage.space.free.bytes,
 * <mount point>#storage.space.usage.bytes and
 * <mount point>#storage.space.usage.percentage.
 * Values are checked against _samples, thresholds against the used_ or free_
 * perfdata.
 *
 * @param perfs perfdata returned by the check
 * @param threshold_metric the one of the three metrics above that carries the
 * thresholds, empty if none does
 * @param legacy_perfs filled with the used_ or free_ perfdata
 */
void drive_size_test::check_storage_perfs(
    const std::vector<com::centreon::common::perfdata>& perfs,
    std::string_view threshold_metric,
    std::vector<com::centreon::common::perfdata>* legacy_perfs) {
  auto same_threshold = [](float left, float right) {
    return (std::isnan(left) && std::isnan(right)) || left == right;
  };

  ASSERT_FALSE(perfs.empty());
  ASSERT_EQ((perfs.size() - 1) % 4, 0u);
  size_t nb_storages = (perfs.size() - 1) / 4;

  auto perf_it = perfs.begin();
  ASSERT_EQ(perf_it->name(), "count");
  ASSERT_EQ(perf_it->min(), 0);
  ASSERT_EQ(perf_it->value(), static_cast<float>(nb_storages));
  ++perf_it;

  // perfdata follow the order of _samples
  auto sample_it = _samples.begin();
  while (perf_it != perfs.end()) {
    const com::centreon::common::perfdata& legacy = *perf_it++;
    legacy_perfs->push_back(legacy);
    std::string_view mount_point = legacy.name();
    ASSERT_TRUE(absl::ConsumePrefix(&mount_point, "used_") ||
                absl::ConsumePrefix(&mount_point, "free_"))
        << legacy.name();
    sample_it =
        std::find_if(sample_it, _samples.end(), [mount_point](const sample& s) {
          return s.mount_point == mount_point || s.fs == mount_point;
        });
    ASSERT_NE(sample_it, _samples.end()) << legacy.name();
    const sample& expected = *sample_it++;
    // C:\ => C:#storage.space.free.bytes
    std::string_view name_prefix = absl::StripSuffix(mount_point, "\\");

    for (std::string_view metric :
         {"storage.space.free.bytes", "storage.space.usage.bytes",
          "storage.space.usage.percentage"}) {
      const com::centreon::common::perfdata& p = *perf_it++;
      ASSERT_EQ(p.name(), absl::StrCat(name_prefix, "#", metric));
      ASSERT_EQ(p.min(), 0);
      if (metric == "storage.space.free.bytes") {
        ASSERT_EQ(p.unit(), "B") << p.name();
        ASSERT_EQ(p.value(), static_cast<float>(expected.total - expected.used))
            << p.name();
        ASSERT_EQ(p.max(), static_cast<float>(expected.total)) << p.name();
      } else if (metric == "storage.space.usage.bytes") {
        ASSERT_EQ(p.unit(), "B") << p.name();
        ASSERT_EQ(p.value(), static_cast<float>(expected.used)) << p.name();
        ASSERT_EQ(p.max(), static_cast<float>(expected.total)) << p.name();
      } else {
        ASSERT_EQ(p.unit(), "%") << p.name();
        ASSERT_NEAR(
            p.value(),
            expected.total ? expected.used * 100.0 / expected.total : 0.0, 0.01)
            << p.name();
        ASSERT_EQ(p.max(), 100) << p.name();
      }

      if (metric == threshold_metric) {
        ASSERT_TRUE(same_threshold(p.warning(), legacy.warning())) << p.name();
        ASSERT_TRUE(same_threshold(p.warning_low(), legacy.warning_low()))
            << p.name();
        ASSERT_TRUE(same_threshold(p.critical(), legacy.critical()))
            << p.name();
        ASSERT_TRUE(same_threshold(p.critical_low(), legacy.critical_low()))
            << p.name();
      } else {
        ASSERT_TRUE(std::isnan(p.warning())) << p.name();
        ASSERT_TRUE(std::isnan(p.warning_low())) << p.name();
        ASSERT_TRUE(std::isnan(p.critical())) << p.name();
        ASSERT_TRUE(std::isnan(p.critical_low())) << p.name();
      }
    }
  }
}

using namespace std::string_literals;

TEST_F(drive_size_test, test_fs_filter1) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 20000000, "unit": "b",
        "filter-type": "^other_format$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, "WARNING: /run Total: 1G Used: 0G Free: 1G");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(
      check_storage_perfs(perfs, "storage.space.usage.bytes", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 6);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "B");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 1000000);
    ASSERT_EQ(p.critical(), 20000000);
    if (p.name() == "used_/dev") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 6024132000);
    } else if (p.name() == "used_/run") {
      ASSERT_EQ(p.value(), 16760000);
      ASSERT_EQ(p.max(), 1212868000);
    } else if (p.name() == "used_/dev/shm") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 6072708000);
    } else if (p.name() == "used_/run/lock") {
      ASSERT_EQ(p.value(), 4000);
      ASSERT_EQ(p.max(), 5116000);
    } else if (p.name() == "used_/sys/fs/cgroup") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 6072708000);
    } else if (p.name() == "used_/run/user/1001") {
      ASSERT_EQ(p.value(), 100000);
      ASSERT_EQ(p.max(), 1214440000);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_percent) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1", "critical" : 5, "unit": "%",
        "filter-type": "^other_format$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, "WARNING: /run Total: 1G Used: 1.38% Free: 98.62%");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
      perfs, "storage.space.usage.percentage", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 6);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 1);
    ASSERT_EQ(p.critical(), 5);
    if (p.name() == "used_/dev") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run") {
      ASSERT_NEAR(p.value(), 1.38, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/dev/shm") {
      ASSERT_NEAR(p.value(), 0, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/lock") {
      ASSERT_NEAR(p.value(), 0.08, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/sys/fs/cgroup") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/user/1001") {
      ASSERT_NEAR(p.value(), 0, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter2) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 20000000, "unit": "b",
        "filter-type": "^(hrfsfat$|hrfsfat32)$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, "CRITICAL: /data Total: 5G Used: 2G Free: 2G");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(
      check_storage_perfs(perfs, "storage.space.usage.bytes", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 2);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "B");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 1000000);
    ASSERT_EQ(p.critical(), 20000000);
    if (p.name() == "used_/boot/efi") {
      ASSERT_EQ(p.value(), 24000);
      ASSERT_EQ(p.max(), 524248000);
    } else if (p.name() == "used_/data") {
      ASSERT_EQ(p.value(), 3072708000);
      ASSERT_EQ(p.max(), 6072708000);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_percent_2) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1", "critical" : "5", "unit": "%",
        "filter-type": "^other_format$", "filter-fs": "^tmp.*$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, "WARNING: /run Total: 1G Used: 1.38% Free: 98.62%");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
      perfs, "storage.space.usage.percentage", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 5);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 1);
    ASSERT_EQ(p.critical(), 5);
    if (p.name() == "used_/run") {
      ASSERT_NEAR(p.value(), 1.38, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/dev/shm") {
      ASSERT_NEAR(p.value(), 0, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/lock") {
      ASSERT_NEAR(p.value(), 0.08, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/sys/fs/cgroup") {
      ASSERT_EQ(p.value(), 0);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/user/1001") {
      ASSERT_NEAR(p.value(), 0, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_percent_3) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1", "critical" : "5", "unit": "%",
        "filter-type": "^other_format$", "filter-fs": "tmpfs", "filter-mountpoint":"^/run/.*$" })"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, "OK: All storages are ok");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
      perfs, "storage.space.usage.percentage", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 2);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 1);
    ASSERT_EQ(p.critical(), 5);
    if (p.name() == "used_/run") {
      ASSERT_NEAR(p.value(), 1.38, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/lock") {
      ASSERT_NEAR(p.value(), 0.08, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/run/user/1001") {
      ASSERT_NEAR(p.value(), 0, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_percent_4) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1", "critical" : "5", "unit": "%",
        "filter-type": "^other_format$", "filter-fs": "tmpfs", "filter-mountpoint":"^/run.*$", "exclude-mountpoint": ".*lock.*" })"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));
  {
    absl::MutexLock lck(wait_m);
    wait_m.Await(absl::Condition(&is_complete));

    ASSERT_EQ(output, "WARNING: /run Total: 1G Used: 1.38% Free: 98.62%");
    std::vector<com::centreon::common::perfdata> legacy_perfs;
    ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
        perfs, "storage.space.usage.percentage", &legacy_perfs));
    ASSERT_EQ(legacy_perfs.size(), 2);

    for (const auto& p : legacy_perfs) {
      ASSERT_EQ(p.unit(), "%");
      ASSERT_EQ(p.min(), 0);
      ASSERT_EQ(p.warning_low(), 0);
      ASSERT_EQ(p.critical_low(), 0);
      ASSERT_EQ(p.warning(), 1);
      ASSERT_EQ(p.critical(), 5);
      if (p.name() == "used_/run") {
        ASSERT_NEAR(p.value(), 1.38, 0.01);
        ASSERT_EQ(p.max(), 100);
      } else if (p.name() == "used_/run/user/1001") {
        ASSERT_NEAR(p.value(), 0, 0.01);
        ASSERT_EQ(p.max(), 100);
      } else {
        FAIL() << "Unexpected perfdata name: " << p.name();
      }
    }
  }
  // recheck to validate filter cache
  std::string output_save = output;
  std::vector<com::centreon::common::perfdata> perfs_save = perfs;

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output, output_save);
  ASSERT_EQ(perfs, perfs_save);
}

TEST_F(drive_size_test, test_fs_filter_percent_5) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "30", "critical" : "50", "unit": "%",
         "exclude-fs": "tmpfs|[A-Z]:\\\\", "exclude-mountpoint":"/dev" })"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output,
            "WARNING: / Total: 322G Used: 39.54% Free: 60.46% CRITICAL: /data "
            "Total: 5G Used: 50.60% Free: 49.40%");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
      perfs, "storage.space.usage.percentage", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 3);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_EQ(p.critical_low(), 0);
    ASSERT_EQ(p.warning(), 30);
    ASSERT_EQ(p.critical(), 50);
    if (p.name() == "used_/") {
      ASSERT_NEAR(p.value(), 39.54, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/data") {
      ASSERT_NEAR(p.value(), 50.60, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/boot/efi") {
      ASSERT_NEAR(p.value(), 0.0045, 0.0001);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_percent_6) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "30", "critical" : "", "unit": "%",
         "exclude-fs": "tmpfs|[A-Z]:\\\\", "exclude-mountpoint":"/dev" })"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output,
            "WARNING: / Total: 322G Used: 39.54% Free: 60.46% WARNING: /data "
            "Total: 5G Used: 50.60% Free: 49.40%");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(
      perfs, "storage.space.usage.percentage", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 3);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 0);
    ASSERT_TRUE(std::isnan(p.critical_low()));
    ASSERT_EQ(p.warning(), 30);
    ASSERT_TRUE(std::isnan(p.critical()));
    if (p.name() == "used_/") {
      ASSERT_NEAR(p.value(), 39.54, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/data") {
      ASSERT_NEAR(p.value(), 50.60, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "used_/boot/efi") {
      ASSERT_NEAR(p.value(), 0.0045, 0.0001);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_free_percent) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "70:", "critical" : "50:", "unit": "%", "free": true,
         "exclude-fs": "tmpfs|[A-Z]:\\\\", "exclude-mountpoint":"/dev" })"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(output,
            "WARNING: / Total: 322G Used: 39.54% Free: 60.46% CRITICAL: /data "
            "Total: 5G Used: 50.60% Free: 49.40%");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  // no threshold on the new perfdata: there is no free percentage one
  ASSERT_NO_FATAL_FAILURE(check_storage_perfs(perfs, "", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 3);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "%");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 70);
    ASSERT_EQ(p.critical_low(), 50);
    ASSERT_TRUE(std::isnan(p.warning()));
    ASSERT_TRUE(std::isnan(p.critical()));
    if (p.name() == "free_/") {
      ASSERT_NEAR(p.value(), 60.46, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "free_/data") {
      ASSERT_NEAR(p.value(), 49.40, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else if (p.name() == "free_/boot/efi") {
      ASSERT_NEAR(p.value(), 99.99, 0.01);
      ASSERT_EQ(p.max(), 100);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_filter_free_bytes) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000000:", "critical" : "100000000:", "unit": "b",
        "free": true, "filter-type": "^(hrfsfat$|hrfsfat32)$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  e_status status = e_status::unknown;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          int check_status,
          const std::vector<com::centreon::common::perfdata>& perfdata,
          const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        status = static_cast<e_status>(check_status);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(status, e_status::warning);
  ASSERT_EQ(output, "WARNING: /boot/efi Total: 0G Used: 0G Free: 0G");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(
      check_storage_perfs(perfs, "storage.space.free.bytes", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 2);

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "B");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning_low(), 1000000000);
    ASSERT_EQ(p.critical_low(), 100000000);
    ASSERT_TRUE(std::isnan(p.warning()));
    ASSERT_TRUE(std::isnan(p.critical()));
    if (p.name() == "free_/boot/efi") {
      ASSERT_EQ(p.value(), 524224000);
      ASSERT_EQ(p.max(), 524248000);
    } else if (p.name() == "free_/data") {
      ASSERT_EQ(p.value(), 3000000000);
      ASSERT_EQ(p.max(), 6072708000);
    } else {
      FAIL() << "Unexpected perfdata name: " << p.name();
    }
  }
}

TEST_F(drive_size_test, test_fs_no_storage_found) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 20000000, "unit": "b",
        "filter-fs": "^no_such_fs$"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  e_status status = e_status::unknown;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          int check_status,
          const std::vector<com::centreon::common::perfdata>& perfdata,
          const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        status = static_cast<e_status>(check_status);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(status, e_status::critical);
  ASSERT_EQ(output, "No storage found (filters issue)");
  ASSERT_EQ(perfs.size(), 1);
  ASSERT_EQ(perfs.front().name(), "count");
  ASSERT_EQ(perfs.front().min(), 0);
  ASSERT_EQ(perfs.front().value(), 0);
}

TEST_F(drive_size_test, test_fs_no_storage_found_unknown) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "80", "critical" : "90",
        "filter-fs": "^no_such_fs$", "no-storage-status": "Unknown"})"_json;

  absl::Mutex wait_m;
  std::list<com::centreon::common::perfdata> perfs;
  std::string output;
  e_status status = e_status::ok;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          int check_status,
          const std::list<com::centreon::common::perfdata>& perfdata,
          const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        status = static_cast<e_status>(check_status);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(status, e_status::unknown);
  ASSERT_EQ(output, "No storage found (filters issue)");
  ASSERT_EQ(perfs.size(), 1);
  ASSERT_EQ(perfs.front().name(), "count");
  ASSERT_EQ(perfs.front().value(), 0);
}

TEST_F(drive_size_test, test_fs_no_storage_status_does_not_change_alerts) {
  using namespace com::centreon::common::literals;
  // A storage is selected: no-storage-status must not change its status.
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 20000000, "unit": "b",
        "no-storage-status": "unknown"})"_json;

  absl::Mutex wait_m;
  std::list<com::centreon::common::perfdata> perfs;
  std::string output;
  e_status status = e_status::ok;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          int check_status,
          const std::list<com::centreon::common::perfdata>& perfdata,
          const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        status = static_cast<e_status>(check_status);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(status, e_status::critical);
  ASSERT_NE(output, "No storage found (filters issue)");
}

TEST_F(drive_size_test, test_fs_no_storage_status_invalid) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "filter-fs": "^no_such_fs$", "no-storage-status": "maybe"})"_json;

  ASSERT_THROW(
      std::make_shared<check_drive_size>(
          g_io_context, spdlog::default_logger(),
          std::chrono::system_clock::now(), serv, check_args, nullptr,
          [](const std::shared_ptr<check>&, int,
             const std::list<com::centreon::common::perfdata>&,
             const std::list<std::string>&) {},
          std::make_shared<checks_statistics>(), nullptr,
          [](const std::string&, const std::shared_ptr<check>&) {}),
      std::exception);
}

TEST_F(drive_size_test, test_fs_format_filter) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 32212254710, "unit": "b",
        "filter-type": "VBoxSharedFolderFs|ntfs"})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto debug_logger = spdlog::default_logger();

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_EQ(
      output,
      "WARNING: c:\\ Total: 5G Used: 2G Free: 2G CRITICAL: Z:\\ Total: 100G "
      "Used: 30G Free: 70G");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(
      check_storage_perfs(perfs, "storage.space.usage.bytes", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), 2);
}

TEST_F(drive_size_test, test_fs_empty_filters) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({ "warning" : "1000000", "critical" : 20000000, "unit": "b",
        "filter-storage-type": "", "filter-type": "", "filter-fs": "",
        "exclude-fs": "", "filter-mountpoint": "", "exclude-mountpoint": ""})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;

  auto is_complete = [&]() { return !perfs.empty(); };

  auto checker = std::make_shared<check_drive_size>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        perfs = perfdata;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(1));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  // empty filters are ignored => all storages are checked
  ASSERT_EQ(output,
            "WARNING: /run Total: 1G Used: 0G Free: 1G CRITICAL: / Total: 322G "
            "Used: 127G Free: 194G CRITICAL: /data Total: 5G Used: 2G Free: 2G "
            "CRITICAL: c:\\ Total: 5G Used: 2G Free: 2G CRITICAL: Z:\\ Total: "
            "100G Used: 30G Free: 70G");
  std::vector<com::centreon::common::perfdata> legacy_perfs;
  ASSERT_NO_FATAL_FAILURE(
      check_storage_perfs(perfs, "storage.space.usage.bytes", &legacy_perfs));
  ASSERT_EQ(legacy_perfs.size(), _samples.size());

  for (const auto& p : legacy_perfs) {
    ASSERT_EQ(p.unit(), "B");
    ASSERT_EQ(p.min(), 0);
    ASSERT_EQ(p.warning(), 1000000);
    ASSERT_EQ(p.critical(), 20000000);
  }
}

TEST_F(drive_size_test, drive_fs_type_from_string) {
  using namespace check_drive_size_detail;
  ASSERT_EQ(drive_fs_type_from_string("hrfsntfs"), hr_fs_ntfs);
  // windows returns format without hrfs prefix
  ASSERT_EQ(drive_fs_type_from_string("ntfs"), hr_fs_ntfs);
  ASSERT_EQ(drive_fs_type_from_string("fat32"), hr_fs_fat32);
  ASSERT_EQ(drive_fs_type_from_string("exfat"), hr_fs_exfat);
  ASSERT_EQ(drive_fs_type_from_string("hrstoragefixeddisk"),
            hr_storage_fixed_disk);
  ASSERT_EQ(drive_fs_type_from_string("vboxsharedfolderfs"), hr_unknown);
  ASSERT_EQ(drive_fs_type_from_string(""), hr_unknown);
}

TEST_F(drive_size_test, default_storage_type_filter_allows_ntfs_fixed_disk) {
  using namespace check_drive_size_detail;
  // default value of FILTERSTORAGETYPE macro (MON-199565)
  for (const char* json_filter :
       {R"({"filter-storage-type": "hrstoragefixeddisk"})",
        R"({"filter-storage-type": "hrStorageFixedDisk"})",
        R"({"filter-storage-type": "hrfsntfs"})",
        R"({"filter-storage-type": "other|ntfs"})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_TRUE(filt.is_allowed("C:\\", drive_fs_type_from_string("ntfs"),
                                "ntfs", hr_storage_fixed_disk,
                                spdlog::default_logger()))
        << json_filter;
  }
  rapidjson::Document args;
  args.Parse(R"({"filter-storage-type": "hrstoragenetworkdisk"})");
  filter filt(args);
  ASSERT_FALSE(filt.is_allowed("C:\\", drive_fs_type_from_string("ntfs"),
                               "ntfs", hr_storage_fixed_disk,
                               spdlog::default_logger()));
}

TEST_F(drive_size_test, storage_type_filter_allows_format_unknown_by_agent) {
  using namespace check_drive_size_detail;
  // refs is not in hrfs* list => hr_unknown
  ASSERT_EQ(drive_fs_type_from_string("refs"), hr_unknown);
  for (const char* json_filter :
       {R"({"filter-storage-type": "hrstoragefixeddisk"})",
        R"({"filter-storage-type": "other|refs"})", R"({})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_TRUE(filt.is_allowed("E:\\", drive_fs_type_from_string("refs"),
                                "refs", hr_storage_fixed_disk,
                                spdlog::default_logger()))
        << json_filter;
  }
  for (const char* json_filter :
       {R"({"filter-storage-type": "hrstoragenetworkdisk"})",
        R"({"filter-storage-type": "hrfsntfs"})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_FALSE(filt.is_allowed("E:\\", drive_fs_type_from_string("refs"),
                                 "refs", hr_storage_fixed_disk,
                                 spdlog::default_logger()))
        << json_filter;
  }
}

TEST_F(drive_size_test, fs_filters_are_case_insensitive_and_keep_escapes) {
  using namespace check_drive_size_detail;
  rapidjson::Document args;
  // \D must not be turned into \d
  args.Parse(R"({"exclude-fs": "\\D:\\\\"})");
  filter exclude_filt(args);
  ASSERT_FALSE(
      exclude_filt.is_fs_allowed("C:\\", "", spdlog::default_logger()));

  args.Parse(R"({"filter-fs": "C:\\\\", "filter-mountpoint": "/DATA"})");
  filter case_filt(args);
  ASSERT_TRUE(
      case_filt.is_fs_allowed("c:\\", "/data", spdlog::default_logger()));
  ASSERT_FALSE(
      case_filt.is_fs_allowed("d:\\", "/data", spdlog::default_logger()));

  // \p{Greek} must stay a valid regex
  args.Parse(R"({"filter-fs": "\\p{Greek}+"})");
  ASSERT_NO_THROW(filter{args});
}

TEST_F(drive_size_test, fs_filters_accept_backslash_escaped_once_or_twice) {
  using namespace check_drive_size_detail;
  // FILTERFS macro is copied as is in json command line, so these json strings
  // are FILTERFS escaped once (C:\\) and twice (C:\\\\, legacy form)
  for (const char* json_filter :
       {R"({"filter-fs": "C:\\"})", R"({"filter-fs": "C:\\\\"})",
        R"({"filter-fs": "[C-D]:\\.*"})", R"({"filter-fs": "[C-D]:\\\\.*"})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_TRUE(filt.is_fs_allowed("c:\\", "", spdlog::default_logger()))
        << json_filter;
    ASSERT_FALSE(filt.is_fs_allowed("E:\\", "", spdlog::default_logger()))
        << json_filter;
  }

  for (const char* json_filter :
       {R"({"exclude-fs": "C:\\"})", R"({"exclude-fs": "C:\\\\"})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_FALSE(filt.is_fs_allowed("C:\\", "", spdlog::default_logger()))
        << json_filter;
    ASSERT_TRUE(filt.is_fs_allowed("D:\\", "", spdlog::default_logger()))
        << json_filter;
  }

  // \b and \d are path separators, not regex escapes
  for (const char* json_filter : {R"({"filter-fs": "\\boot\\data"})",
                                  R"({"filter-fs": "\\\\boot\\\\data"})"}) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    ASSERT_TRUE(
        filt.is_fs_allowed("\\boot\\data", "", spdlog::default_logger()))
        << json_filter;
    ASSERT_FALSE(
        filt.is_fs_allowed("\\boot\\other", "", spdlog::default_logger()))
        << json_filter;
  }

  rapidjson::Document args;
  // no form matches
  args.Parse(R"({"filter-fs": "D:\\"})");
  filter no_match_filt(args);
  ASSERT_FALSE(
      no_match_filt.is_fs_allowed("C:\\", "", spdlog::default_logger()));

  // no form is a valid regex
  args.Parse(R"({"filter-fs": "C:(\\"})");
  ASSERT_THROW(filter{args}, std::exception);
}

TEST_F(drive_size_test, fs_filters_legacy_double_escaped_backslash) {
  using namespace check_drive_size_detail;
  re2::RE2::Options options;
  options.set_case_sensitive(false);
  // legacy filters only gain names with doubled backslashes, that no file
  // system has
  constexpr std::string_view fs_names[] = {"C:\\",   "c:\\",     "D:\\",
                                           "Z:\\",   "C:",       "C:\\Windows",
                                           "\\boot", "/dev/sda1"};

  // FILTERFS and EXCLUDEFS macros where backslashes are escaped for json and
  // for regex (legacy form), \\w is a regex escape
  for (std::string_view macro :
       {R"(C:\\\\)", R"([C-D]:\\\\)", R"([C-D]:\\\\.*)", R"(C:\\\\|Z:\\\\)",
        R"([^C]:\\\\)", R"(\\w:\\\\)", R"(\\\\boot)"}) {
    for (std::string_view key : {"filter-fs", "exclude-fs"}) {
      // engine copies the macro as is in the json command line
      rapidjson::Document args;
      args.Parse(absl::StrCat(R"({")", key, R"(": ")", macro, R"("})").c_str());
      ASSERT_FALSE(args.HasParseError()) << macro;
      // before MON-207863, json decoded regex was used as is
      re2::RE2 before(args.MemberBegin()->value.GetString(), options);
      ASSERT_TRUE(before.ok()) << macro;

      filter filt(args);
      for (std::string_view fs : fs_names) {
        bool matched_before = RE2::FullMatch(fs, before);
        ASSERT_EQ(filt.is_fs_allowed(fs, "", spdlog::default_logger()),
                  key == "filter-fs" ? matched_before : !matched_before)
            << key << ": " << macro << ", fs: " << fs;
      }
    }
  }
}

TEST_F(drive_size_test, drive_type_to_string_64_bits) {
  using namespace check_drive_size_detail;
  ASSERT_EQ(drive_type_to_string(hr_fs_exfat), "hrfsexfat");
  ASSERT_EQ(drive_type_to_string(hr_fs_linux_ext4), "hrfslinuxext4");
}

TEST_F(drive_size_test, unknown_drive_type_filter) {
  using namespace check_drive_size_detail;
  auto is_allowed = [](const char* json_filter, e_drive_fs_type media_type) {
    rapidjson::Document args;
    args.Parse(json_filter);
    filter filt(args);
    return filt.is_allowed("E:\\", drive_fs_type_from_string("ntfs"), "ntfs",
                           media_type, spdlog::default_logger());
  };
  // no filter => drive of unknown type is allowed
  ASSERT_TRUE(is_allowed(R"({})", hr_unknown));
  ASSERT_TRUE(is_allowed(R"({"filter-storage-type": "hrfsntfs"})", hr_unknown));
  ASSERT_FALSE(is_allowed(R"({"filter-storage-type": "hrstoragefixeddisk"})",
                          hr_unknown));
  // hrunknown selects only drives of unknown type
  ASSERT_TRUE(
      is_allowed(R"({"filter-storage-type": "hrunknown"})", hr_unknown));
  ASSERT_FALSE(is_allowed(R"({"filter-storage-type": "hrunknown"})",
                          hr_storage_fixed_disk));
}
