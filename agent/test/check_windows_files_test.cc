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

#include <random>

#include <absl/synchronization/notification.h>
#include <gtest/gtest.h>
#include <re2/re2.h>
#include <spdlog/sinks/ostream_sink.h>

#include "check.hh"
#include "check_files.hh"
#include "com/centreon/common/rapidjson_helper.hh"
#include "com/centreon/common/utf8.hh"

using namespace com::centreon::agent;
using namespace std::string_literals;

extern std::shared_ptr<asio::io_context> g_io_context;

class check_files_test : public ::testing::Test {
 protected:
 public:
  static inline std::filesystem::path root_;
  Service serv;
  static void SetUpTestCase() {
    namespace fs = std::filesystem;

    auto now = std::chrono::high_resolution_clock::now();

    root_ = fs::temp_directory_path() / "check_files_fixture";
    std::cout << "Using root path: " << root_ << std::endl;
    fs::remove_all(root_);
    fs::create_directories(root_);

    constexpr std::string_view dirs[] = {"dirA", "dirB", "dirC", "dirD",
                                         "dirE"};
    constexpr std::string_view top[] = {"dirN1", "dirN2"};
    constexpr std::string_view mid[] = {"level1", "level2"};
    constexpr std::string_view leaf[] = {"deep1", "deep2"};
    constexpr std::string_view exts[] = {".txt",  ".log", ".cpp",
                                         ".json", ".cfg", ".bin"};

    std::mt19937_64 rng{std::random_device{}()};
    std::uniform_int_distribution<int> nLines(1, 400);
    std::uniform_int_distribution<int> nWords(3, 12);

    int id = 0;

    auto emit_file = [&](const fs::path& dir) {
      for (auto e : exts) {
        fs::path p = dir / ("file" + std::to_string(id++) + std::string(e));
        std::ofstream out(p, std::ios::binary);

        int lines = nLines(rng), words = nWords(rng);
        for (int l = 0; l < lines; ++l) {
          for (int w = 0; w < words; ++w)
            out << "w" << w << ' ';
          out << '\n';
        }
        if (e == ".bin") {
          std::vector<char> pad(256 + id);
          out.write(pad.data(), pad.size());
        }
      }
    };

    /* A) flat dirs */
    for (auto d : dirs) {
      fs::create_directories(root_ / d);
      emit_file(root_ / d);
    }

    /* B) nested dirs */
    for (auto t : top)
      for (auto m : mid)
        for (auto l : leaf) {
          fs::path dir = root_ / t / m / l;
          fs::create_directories(dir);
          emit_file(dir);
        }

    std::cout << "time to create files: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::high_resolution_clock::now() - now)
                     .count()
              << " ms" << std::endl;
  }

  static void TearDownTestCase() {
    std::filesystem::remove_all(root_);
    check_files::thread_kill();
  }
};

// Test the default behavior of the check_files class
// It should check files in the specified path and return an OK status
TEST_F(check_files_test, default_behavior) {
  using namespace com::centreon::common::literals;
  std::string json_str = fmt::format(R"({{
    "path": "{}",
    "max-depth": -1
  }})",
                                     root_.generic_string());

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());
  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(20));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  re2::RE2 ok_regex(R"(OK: All \d+ files are ok)");
  ASSERT_TRUE(RE2::FullMatch(output, ok_regex))
      << "Output format does not match expected pattern: " << output;
}

// Test the check_files class with a specific pattern and filter
TEST_F(check_files_test, test_filter) {
  using namespace com::centreon::common::literals;
  std::string json_str = fmt::format(R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "filter-files": "size > 1k"
  }})",
                                     root_.generic_string());

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());
  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(20));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  // Should only list files > 1k (output should not mention "Empty" unless none
  // found)
  ASSERT_EQ(output.find("Empty"), std::string::npos);
}

// Test the check_files class with a warning status condition
TEST_F(check_files_test, warning_status) {
  using namespace com::centreon::common::literals;

  std::vector<std::string_view> confs = {R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "warning-status": "size > 1k",
    "verbose": false
    }})",
                                         R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "filter-files": "size > 1k",
    "warning-status": "count > 0",
    "verbose": false
    }})",
                                         R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "filter-files": "size > 1k and filename == 'turlututu.taratata'",
    "warning-status": "count < 1",
    "verbose": false
    }})"};

  std::string root_path = root_.generic_string();

  for (const std::string_view& check_conf : confs) {
    std::string json_str =
        std::vformat(check_conf, std::make_format_args(root_path));

    std::cout << "JSON String: " << json_str << std::endl;
    rapidjson::Document check_args;
    check_args.Parse(json_str.c_str());

    absl::Mutex wait_m;
    std::vector<com::centreon::common::perfdata> perfs;
    std::string output;
    bool complete = false;

    auto is_complete = [&]() { return complete; };

    auto checker = std::make_shared<check_files>(
        g_io_context, spdlog::default_logger(),
        std::chrono::system_clock::now(), serv, check_args, nullptr,
        [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
            [[maybe_unused]] int status,
            [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
                perfdata,
            [[maybe_unused]] const std::list<std::string>& outputs) {
          absl::MutexLock lck(wait_m);
          complete = true;
          output = outputs.front();
        },
        std::make_shared<checks_statistics>(), nullptr,
        [](const std::string&, const std::shared_ptr<check>&) {});

    checker->start_check(std::chrono::seconds(20));

    absl::MutexLock lck(wait_m);
    wait_m.Await(absl::Condition(&is_complete));

    ASSERT_NE(output.find("WARNING:"), std::string::npos);
  }
}

// Test the check_files class with a critical status condition
TEST_F(check_files_test, critical_status) {
  using namespace com::centreon::common::literals;

  std::vector<std::string_view> confs = {
      R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "critical-status": "size > 1k",
    "verbose": false
    }})",
      R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "filter-files": "size > 1k",
    "warning-status": "count > 0",
    "critical-status": "count > 1",
    "verbose": false
    }})"};

  std::string root_path = root_.generic_string();

  for (const std::string_view& check_conf : confs) {
    std::string json_str =
        std::vformat(check_conf, std::make_format_args(root_path));

    std::cout << "JSON String: " << json_str << std::endl;
    rapidjson::Document check_args;
    check_args.Parse(json_str.c_str());

    absl::Mutex wait_m;
    std::vector<com::centreon::common::perfdata> perfs;
    std::string output;
    bool complete = false;

    auto is_complete = [&]() { return complete; };

    auto checker = std::make_shared<check_files>(
        g_io_context, spdlog::default_logger(),
        std::chrono::system_clock::now(), serv, check_args, nullptr,
        [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
            [[maybe_unused]] int status,
            [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
                perfdata,
            [[maybe_unused]] const std::list<std::string>& outputs) {
          absl::MutexLock lck(wait_m);
          complete = true;
          output = outputs.front();
        },
        std::make_shared<checks_statistics>(), nullptr,
        [](const std::string&, const std::shared_ptr<check>&) {});

    checker->start_check(std::chrono::seconds(120));

    absl::MutexLock lck(wait_m);
    wait_m.Await(absl::Condition(&is_complete));

    ASSERT_NE(output.find("CRITICAL:"), std::string::npos);
  }
}

// Test the check_files class with a critical status condition
TEST_F(check_files_test, ok_status) {
  using namespace com::centreon::common::literals;

  std::vector<std::string_view> confs = {R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "filter-files": "size > 1k",
    "critical-status": "count < 1",
    "verbose": false
    }})",
                                         R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*",
    "files-detail-syntax": "${{filename}}: ${{size}}",
    "filter-files": "size > 1k",
    "warning-status": "count < 2",
    "critical-status": "count < 1",
    "verbose": false
    }})"};

  std::string root_path = root_.generic_string();
  for (const std::string_view& check_conf : confs) {
    std::string json_str =
        std::vformat(check_conf, std::make_format_args(root_path));

    std::cout << "JSON String: " << json_str << std::endl;
    rapidjson::Document check_args;
    check_args.Parse(json_str.c_str());

    absl::Mutex wait_m;
    std::vector<com::centreon::common::perfdata> perfs;
    std::string output;
    bool complete = false;

    auto is_complete = [&]() { return complete; };

    auto checker = std::make_shared<check_files>(
        g_io_context, spdlog::default_logger(),
        std::chrono::system_clock::now(), serv, check_args, nullptr,
        [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
            [[maybe_unused]] int status,
            [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
                perfdata,
            [[maybe_unused]] const std::list<std::string>& outputs) {
          absl::MutexLock lck(wait_m);
          complete = true;
          output = outputs.front();
        },
        std::make_shared<checks_statistics>(), nullptr,
        [](const std::string&, const std::shared_ptr<check>&) {});

    checker->start_check(std::chrono::seconds(120));

    absl::MutexLock lck(wait_m);
    wait_m.Await(absl::Condition(&is_complete));

    ASSERT_NE(output.find("OK:"), std::string::npos);
  }
}

// Test the check_files class with a version detail syntax
TEST_F(check_files_test, version) {
  using namespace com::centreon::common::literals;
  rapidjson::Document check_args =
      R"({
        "path": "C:\\Windows\\System32",
        "max-depth": 0,
        "pattern": "*.exe",
        "filter-files": "filename == 'cmd.exe'",
        "ok-syntax": "${status}: {list}",
        "files-detail-syntax": "${filename}: ${version}",
        "verbose": false
})"_json;

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(120));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));
  if (output.find("Timeout at execution") == std::string::npos) {
    ASSERT_NE(output.find("OK: cmd.exe: "), std::string::npos)
        << "Output does not contain expected version information: " << output;
  }
}

// Helper function for checking if a string matches a glob pattern
void ExpectMatches(const std::string& glob,
                   std::list<std::string_view> should_match,
                   std::list<std::string_view> should_fail) {
  std::string re_str = glob_to_regex(glob);
  re2::RE2 re(re_str);

  for (auto s : should_match)
    EXPECT_TRUE(RE2::FullMatch(std::string{s}, re))
        << "glob \"" << glob << "\"  regex \"" << re_str
        << "\"  SHOULD match  \"" << s << '"';

  for (auto s : should_fail)
    EXPECT_FALSE(RE2::FullMatch(std::string{s}, re))
        << "glob \"" << glob << "\"  regex \"" << re_str
        << "\"  SHOULD NOT match  \"" << s << '"';
}

// Test glob pattern matching
TEST_F(check_files_test, globs) {
  // * and ? wildcards
  ExpectMatches("*", {"abc", "", "file.txt"}, {});
  ExpectMatches("file?.txt", {"file1.txt", "filea.txt"},
                {"file.txt", "file12.txt"});
  // [] wildcard
  ExpectMatches("data[0-9].csv", {"data0.csv", "data5.csv"},
                {"data.csv", "data12.csv", "dataX.csv"});
  // {} for alternation
  ExpectMatches("*.{txt,log,cpp,TXT}",
                {"readme.TXT", "readme.txt", "error.log", "main.cpp"},
                {"image.png", "filetxt", "main.c"});
  // complex patterns
  ExpectMatches("lib{foo?,bar*}.so",
                {"libfoo1.so", "libbar.so", "libbar_old.so"},
                {"libfoo12.so", "libbaz.so"});

  ExpectMatches("lib{foo[1-2],bar*}.so",
                {"libfoo1.so", "libfoo2.so", "libbar.so", "libbar_old.so"},
                {"libfoo12.so", "libfoo3.so", "libbaz.so"});
  // nested patterns
  ExpectMatches("lib{{foo1,foo2},bar*}.so",
                {"libfoo1.so", "libfoo2.so", "libbar.so", "libbar_old.so"},
                {"libfoo12.so", "libfoo3.so", "libbaz.so"});

  // should throw missing }
  EXPECT_THROW(glob_to_regex("*.{txt,log"), std::runtime_error);

  // No changes
  std::string regex = glob_to_regex("file(+).txt");
  EXPECT_EQ(regex, R"(file\(\+\)\.txt)");
  re2::RE2 re(regex);
  EXPECT_TRUE(RE2::FullMatch("file(+).txt", re));
  EXPECT_FALSE(RE2::FullMatch("file12.txt", re));
}

// Test regex failures
// This test checks that the check_files class handles invalid regex patterns
TEST_F(check_files_test, regex_failures) {
  using namespace com::centreon::common::literals;
  std::string json_str = fmt::format(R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "[0-9*.*",
    "verbose": false,
    "files-detail-syntax": "${{filename}}",
    "ok-syntax": "${{status}}: {{list}}"
}})",
                                     root_.generic_string());

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(120));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  // Expect an error due to invalid regex pattern
  re2::RE2 error_regex("Invalid regex pattern:");
  ASSERT_TRUE(RE2::PartialMatch(output, error_regex))
      << "Output should indicate regex failure: " << output;
}

// Test regex pattern matching
// This test checks if the regex pattern correctly matches files with specific
TEST_F(check_files_test, pattern_matching) {
  using namespace com::centreon::common::literals;
  std::string json_str = R"({
        "path": ")" + root_.string() +
                         R"(",
        "max-depth": -1,
        "pattern": "*.{txt,log}",
        "verbose": false,
        "files-detail-syntax": "${filename}",
        "ok-syntax": "${status}: {list}"
})";
  // Replace all '\' with '\\' in the path for JSON
  size_t pos = 0;
  while ((pos = json_str.find("\\", pos)) != std::string::npos) {
    json_str.replace(pos, 1, "\\\\");
    pos += 2;
  }
  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  checker->start_check(std::chrono::seconds(120));

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  ASSERT_TRUE(output.starts_with("OK: "))
      << "Unexpected status line: " << output;

  pos = output.find(':');
  ASSERT_NE(pos, std::string::npos);  // we just tested starts_with

  std::string list_str = output.substr(pos + 1);  // after "OK:"
  std::string_view list = list_str;
  list.remove_prefix(list.find_first_not_of(' '));  // trim

  size_t count = 0;
  while (!list.empty()) {
    auto comma = list.find(',');
    std::string_view file =
        list.substr(0, comma == std::string_view::npos ? list.size() : comma);

    ASSERT_TRUE(file.ends_with(".txt") || file.ends_with(".log"))
        << "Found unexpected extension in \"" << file << '"';

    ++count;
    if (comma == std::string_view::npos)
      break;
    list.remove_prefix(comma + 1);
  }

  EXPECT_EQ(count, 26u) << "Fixture should contain 26 *.txt / *.log files";
}

// Test for dangling pointers in check_files class
TEST_F(check_files_test, no_dangling_pointer) {
  using namespace com::centreon::common::literals;
  std::string json_str = fmt::format(R"({{
    "path": "{}",
    "max-depth": -1,
    "pattern": "*.*"
    }})",
                                     root_.generic_string());

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  {
    auto checker = std::make_shared<check_files>(
        g_io_context, spdlog::default_logger(),
        std::chrono::system_clock::now(), serv, check_args, nullptr,
        [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
            [[maybe_unused]] int status,
            [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
                perfdata,
            [[maybe_unused]] const std::list<std::string>& outputs) {
          absl::MutexLock lck(wait_m);
          complete = true;
          output = outputs.front();
        },
        std::make_shared<checks_statistics>(), nullptr,
        [](const std::string&, const std::shared_ptr<check>&) {});

    checker->start_check(std::chrono::seconds(10));
    checker.reset();  // Reset the checker to ensure it is deleted
  }

  absl::MutexLock lck(wait_m);
  wait_m.Await(absl::Condition(&is_complete));

  re2::RE2 ok_regex(R"(OK: All \d+ files are ok)");
  ASSERT_TRUE(RE2::FullMatch(output, ok_regex))
      << "Output format does not match expected pattern: " << output;
}

TEST_F(check_files_test, two_checks_same_path) {
  using namespace com::centreon::common::literals;
  std::string json_str = R"({
        "path": ")" + root_.string() +
                         R"(",
        "max-depth": -1,
        "pattern": "*.{txt,log}",
        "verbose": false,
        "files-detail-syntax": "${filename} ${line_count}",
        "ok-syntax": "${status}: {list}"
  })";
  // Replace all '\' with '\\' in the path for JSON
  size_t pos = 0;
  while ((pos = json_str.find("\\", pos)) != std::string::npos) {
    json_str.replace(pos, 1, "\\\\");
    pos += 2;
  }

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());

  absl::Mutex wait_m;
  std::vector<com::centreon::common::perfdata> perfs;
  std::string output;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller,
          [[maybe_unused]] int status,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          [[maybe_unused]] const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  auto run_one_check = [&](std::chrono::seconds timeout) {
    {
      absl::MutexLock lk(&wait_m);
      complete = false;
    }
    checker->start_check(timeout);

    // wait until the completion‑handler flips 'complete'
    absl::MutexLock lk(&wait_m);
    wait_m.Await(absl::Condition(&is_complete));
  };

  run_one_check(std::chrono::seconds(20));

  // extract the numbre of line for the file.72
  auto re = re2::RE2(R"(file72\.txt\s+(\d+))");
  int number_lines = 0;
  RE2::PartialMatch(output, re, &number_lines);

  // open file dirN2\level2\deep2\file72.txt  and add 100 lines
  std::filesystem::path file_to_modify =
      root_ / "dirN2" / "level2" / "deep2" / "file72.txt";
  std::ofstream out(file_to_modify, std::ios::app);
  std::mt19937 rng{std::random_device{}()};
  std::uniform_int_distribution<int> char_dist('a', 'z');
  for (int i = 0; i < 20; i++) {
    out << '\n';
  }
  out.close();

  run_one_check(std::chrono::seconds(20));
  int new_number_lines = 0;
  RE2::PartialMatch(output, re, &new_number_lines);

  // check if a change of lines is detected
  ASSERT_EQ(number_lines + 20, new_number_lines);
}

// the status must be re-evaluated on every check.
// A "critical-status": "count > 0" check must go CRITICAL when a matching file
// appears and go back to OK once that file is removed. Before the fix the
// filter metadata map was never cleared, so a deleted file lingered and the
// check stayed CRITICAL forever.
TEST_F(check_files_test, status_updates_when_file_added_and_removed) {
  namespace fs = std::filesystem;

  fs::path dir = fs::temp_directory_path() / "check_files_add_remove_fixture";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path watched = dir / "test.txt";

  std::string json_str = fmt::format(R"cfg({{
    "path": "{}",
    "max-depth": 0,
    "pattern": "test.txt",
    "critical-status": "count > 0",
    "output-syntax": "${{status}}: ${{problem_count}}/${{count}} files (${{problem_list}})",
    "ok-syntax": "${{status}}: ${{ok_count}} files found",
    "verbose": false
  }})cfg",
                                     dir.generic_string());

  std::cout << "JSON String: " << json_str << std::endl;
  rapidjson::Document check_args;
  check_args.Parse(json_str.c_str());

  absl::Mutex wait_m;
  std::string output;
  int status = -1;
  bool complete = false;

  auto is_complete = [&]() { return complete; };

  auto checker = std::make_shared<check_files>(
      g_io_context, spdlog::default_logger(), std::chrono::system_clock::now(),
      serv, check_args, nullptr,
      [&]([[maybe_unused]] const std::shared_ptr<check>& caller, int st,
          [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
              perfdata,
          const std::list<std::string>& outputs) {
        absl::MutexLock lck(wait_m);
        complete = true;
        status = st;
        output = outputs.front();
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  auto run_one_check = [&]() {
    {
      absl::MutexLock lk(&wait_m);
      complete = false;
    }
    checker->start_check(std::chrono::seconds(20));
    absl::MutexLock lk(&wait_m);
    wait_m.Await(absl::Condition(&is_complete));
  };

  // 1) no matching file yet -> OK
  run_one_check();
  EXPECT_EQ(status, e_status::ok)
      << "expected OK when no file is present, got: " << output;

  // 2) create the file -> count > 0 -> CRITICAL
  {
    std::ofstream(watched) << "hello\n";
  }
  run_one_check();
  EXPECT_EQ(status, e_status::critical)
      << "expected CRITICAL once the file exists, got: " << output;

  // 3) remove the file -> status must return to OK
  fs::remove(watched);
  run_one_check();
  EXPECT_EQ(status, e_status::ok)
      << "expected OK after the file is removed, got: " << output;

  fs::remove_all(dir);
}
// path, pattern and filters are UTF-8: a directory and files with non ASCII
// names (inside and outside of the ANSI code page) must be found and matched
TEST_F(check_files_test, non_ascii_path_pattern_and_filter) {
  namespace fs = std::filesystem;

  fs::path dir = fs::temp_directory_path() / L"check_files_Données";
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    std::ofstream(dir / L"Café.csv") << "a\nb\n";
  }
  {
    std::ofstream(dir / L"Москва.csv") << "a\n";
  }
  {
    std::ofstream(dir / L"plain.txt") << "a\n";
  }

  std::string dir_utf8 =
      com::centreon::common::wstring_to_utf8(dir.generic_wstring());

  auto run_check = [&](std::string_view pattern, std::string_view critical,
                       std::string* output) {
    std::string json_str = fmt::format(R"cfg({{
    "path": "{}",
    "max-depth": 0,
    "pattern": "{}",
    "files-detail-syntax": "${{filename}}",
    "critical-status": "{}",
    "output-syntax": "${{status}}: ${{problem_count}}/${{total}} files (${{problem_list}})",
    "ok-syntax": "${{status}}: ${{total}} files are ok",
    "verbose": false
  }})cfg",
                                       dir_utf8, pattern, critical);
    rapidjson::Document check_args;
    check_args.Parse(json_str.c_str());

    absl::Mutex wait_m;
    int status = -1;
    bool complete = false;
    auto is_complete = [&]() { return complete; };

    auto checker = std::make_shared<check_files>(
        g_io_context, spdlog::default_logger(),
        std::chrono::system_clock::now(), serv, check_args, nullptr,
        [&]([[maybe_unused]] const std::shared_ptr<check>& caller, int st,
            [[maybe_unused]] const std::vector<com::centreon::common::perfdata>&
                perfdata,
            const std::list<std::string>& outputs) {
          absl::MutexLock lck(wait_m);
          complete = true;
          status = st;
          *output = outputs.front();
        },
        std::make_shared<checks_statistics>(), nullptr,
        [](const std::string&, const std::shared_ptr<check>&) {});

    checker->start_check(std::chrono::seconds(20));
    absl::MutexLock lck(wait_m);
    wait_m.Await(absl::Condition(&is_complete));
    return status;
  };

  std::string output;
  // default pattern must not skip accented names
  EXPECT_EQ(run_check("*.*", "count > 10", &output), e_status::ok) << output;
  EXPECT_EQ(output, "OK: 3 files are ok");

  EXPECT_EQ(run_check("*.csv", "filename == 'Café.csv'", &output),
            e_status::critical)
      << output;
  EXPECT_NE(output.find("1/2 files"), std::string::npos) << output;
  EXPECT_NE(output.find("Café.csv"), std::string::npos) << output;
  EXPECT_EQ(output.find("Москва.csv"), std::string::npos) << output;

  EXPECT_EQ(run_check("Моск*", "count > 0", &output), e_status::critical)
      << output;
  EXPECT_NE(output.find("/1 files"), std::string::npos) << output;

  fs::remove_all(dir);
}

/**
 * @brief state of late_result_of_timed_out_scan_is_ignored. The worker, the
 * check and the handlers share its ownership, so it stays valid if the test
 * gives up waiting for them.
 */
struct hung_scan_state {
  // check keeps a reference to its service
  Service serv;
  std::ostringstream logs;
  std::atomic_uint nb_scan{0};
  absl::Notification scan_started;
  absl::Notification release_scan;
  absl::Notification second_run_started;
  std::atomic_uint nb_completed{0};
  absl::Notification completed[2];
  std::atomic_int status[2] = {-1, -1};
  std::string output[2];

  // scan is a function pointer, it can't capture the state
  static inline std::shared_ptr<hung_scan_state> current;
};

/**
 * @brief The first scan hangs until its check times out and the same check
 * starts again. Its late result must be ignored without being read, because the
 * worker is then scanning for the second run, which must succeed.
 * The first scan ends with an error: reading a late error leaves a log, whereas
 * reading late metadata would only be a data race.
 */
TEST_F(check_files_test, late_result_of_timed_out_scan_is_ignored) {
  using check_files_detail::check_files_thread;

  auto state = std::make_shared<hung_scan_state>();
  state->serv = serv;
  hung_scan_state::current = state;

  // no worker uses scan while it is replaced
  check_files::thread_kill();
  auto real_scan = check_files_thread::scan;
  check_files_thread::scan = [](check_files_detail::filter& to_scan) {
    auto state = hung_scan_state::current;
    if (state->nb_scan++ == 0) {
      state->scan_started.Notify();
      state->release_scan.WaitForNotificationWithTimeout(absl::Seconds(30));
      throw std::runtime_error("late error");
    }
    to_scan.find_files();
  };

  rapidjson::Document check_args;
  check_args.Parse(fmt::format(R"({{"path": "{}", "max-depth": -1}})",
                               root_.generic_string())
                       .c_str());

  auto logger = std::make_shared<spdlog::logger>(
      "late_result",
      std::make_shared<spdlog::sinks::ostream_sink_mt>(state->logs));

  auto checker = std::make_shared<check_files>(
      g_io_context, logger, std::chrono::system_clock::now(), state->serv,
      check_args, nullptr,
      [state](const std::shared_ptr<check>&, int status,
              const std::vector<com::centreon::common::perfdata>&,
              const std::list<std::string>& outputs) {
        unsigned run = state->nb_completed++;
        if (run < 2) {
          state->status[run] = status;
          state->output[run] = outputs.front();
          state->completed[run].Notify();
        }
      },
      std::make_shared<checks_statistics>(), nullptr,
      [](const std::string&, const std::shared_ptr<check>&) {});

  // first run: hangs and times out
  asio::post(*g_io_context,
             [checker] { checker->start_check(std::chrono::seconds(1)); });
  EXPECT_TRUE(
      state->scan_started.WaitForNotificationWithTimeout(absl::Seconds(10)))
      << "the worker never started the first scan";
  EXPECT_TRUE(
      state->completed[0].WaitForNotificationWithTimeout(absl::Seconds(10)))
      << "the first run did not time out while its scan was hung";

  // second run, queued while the first scan is still hung. Its timeout is
  // longer than all the waits below: a lost request can't end as a timeout
  asio::post(*g_io_context, [state, checker] {
    checker->start_check(std::chrono::seconds(120));
    state->second_run_started.Notify();
  });
  EXPECT_TRUE(state->second_run_started.WaitForNotificationWithTimeout(
      absl::Seconds(5)))
      << "the io_context thread waited for the end of the hung scan";

  state->release_scan.Notify();
  bool second_completed =
      state->completed[1].WaitForNotificationWithTimeout(absl::Seconds(20));
  EXPECT_TRUE(second_completed) << "the second run did not complete";

  check_files::thread_kill();
  check_files_thread::scan = real_scan;

  EXPECT_EQ(state->status[0], e_status::unknown);
  EXPECT_EQ(state->nb_scan, 2u);
  if (second_completed) {
    EXPECT_EQ(state->nb_completed, 2u);
    EXPECT_EQ(state->status[1], e_status::ok) << state->output[1];
    EXPECT_TRUE(
        RE2::FullMatch(state->output[1], R"(OK: All [1-9]\d* files are ok)"))
        << state->output[1];
    // the late result is handled before the one of the second run
    EXPECT_EQ(state->logs.str().find("check_files error"), std::string::npos)
        << "the late result of the first run was read: " << state->logs.str();
  }
}
