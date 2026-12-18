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

#ifndef CCB_RRD_TEST_RRD_FILES_HH
#define CCB_RRD_TEST_RRD_FILES_HH

#include <gtest/gtest.h>
#include <rrd.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <thread>

#include <fmt/format.h>

namespace com::centreon::broker::rrd::test {

/**
 * @brief A directory unique to the running test, removed at its end.
 */
class test_rrd_dir {
  std::filesystem::path _path;

 public:
  /**
   * @brief Create the directory, named after the test and the process.
   *
   * @param name The prefix of the directory name.
   */
  explicit test_rrd_dir(const std::string& name) {
    const ::testing::TestInfo* info =
        ::testing::UnitTest::GetInstance()->current_test_info();
    _path = std::filesystem::temp_directory_path() /
            fmt::format("{}_{}_{}_{}", name, info ? info->name() : "none",
                        getpid(), reinterpret_cast<uintptr_t>(this));
    std::filesystem::remove_all(_path);
    std::filesystem::create_directories(_path);
  }
  test_rrd_dir(const test_rrd_dir&) = delete;
  test_rrd_dir& operator=(const test_rrd_dir&) = delete;
  ~test_rrd_dir() {
    std::error_code ec;
    std::filesystem::remove_all(_path, ec);
  }
  const std::filesystem::path& path() const { return _path; }
};

/**
 * @brief Read the rows of the AVERAGE archive of an RRD file of the given
 * step, by the time that ends each row.
 *
 * @param path The RRD file.
 * @param start The start of the period read.
 * @param end The end of the period read.
 * @param step The step of the archive.
 *
 * @return The value of each row, by the time that ends it; empty after a
 * failure of rrd_fetch, which fails the test.
 */
inline std::map<uint64_t, double> fetch(const std::filesystem::path& path,
                                        uint64_t start,
                                        uint64_t end,
                                        unsigned long step = 300) {
  std::map<uint64_t, double> retval;
  time_t from = start;
  time_t to = end;
  unsigned long ds_count = 0;
  char** ds_names = nullptr;
  rrd_value_t* data = nullptr;
  rrd_clear_error();
  if (rrd_fetch_r(path.c_str(), "AVERAGE", &from, &to, &step, &ds_count,
                  &ds_names, &data)) {
    ADD_FAILURE() << "rrd_fetch of " << path << ": " << rrd_get_error();
    return retval;
  }
  size_t rows = (to - from) / step;
  for (size_t i = 0; i < rows; ++i)
    retval[from + (i + 1) * step] = data[i * ds_count];
  for (unsigned long i = 0; i < ds_count; ++i)
    free(ds_names[i]);
  free(ds_names);
  free(data);
  return retval;
}

/**
 * @brief Wait for a condition, at most timeout.
 *
 * @param cond The condition, checked every 10 ms.
 * @param timeout The longest wait.
 *
 * @return The last value of the condition.
 */
inline bool wait_for(
    const std::function<bool()>& cond,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(10000)) {
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!cond()) {
    if (std::chrono::steady_clock::now() > deadline)
      return cond();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}

}  // namespace com::centreon::broker::rrd::test

#endif  // !CCB_RRD_TEST_RRD_FILES_HH
