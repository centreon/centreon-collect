/**
 * Copyright 2023 Centreon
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

#include <gtest/gtest.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include "com/centreon/common/process/child_process.hh"
#include "com/centreon/common/process/process_args.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/crypto/aes256.hh"

#include "com/centreon/common/process/process.hh"

#ifndef _WIN32
#include <dirent.h>
#include <sys/resource.h>
#else
#include <tlhelp32.h>
#endif

using namespace com::centreon::common;

#ifdef _WIN32
#define ECHO_PATH "tests\\echo.bat"
#define SLEEP_PATH "tests\\sleep.bat"
#define ECHO_ENV1_ENV2 "tests\\echo_env1_env2.bat"
#define END_OF_LINE "\r\n"
#else
#define ECHO_PATH "/bin/echo"
#define SLEEP_PATH "/bin/sleep"
#define ECHO_ENV1_ENV2 "tests/echo_env1_env2.sh"
#define END_OF_LINE "\n"
#endif

extern std::shared_ptr<asio::io_context> g_io_context;

static std::shared_ptr<spdlog::logger> _logger =
    spdlog::stdout_color_mt("process_test");

class process_test : public ::testing::Test {
 public:
  static void SetUpTestSuite() {
    _logger->set_level(spdlog::level::trace);
    _logger->set_pattern("[%Y-%m-%dT%H:%M:%S.%e%z] [%s:%#] [%n] [%l] [%P] %v");
  }
};

class process_wait : public process<true> {
  absl::Mutex _waiter;

  std::string _stdout;
  std::string _stderr;
  int _exit_code;
  int _exit_status;
  bool _completed = false;

 public:
  template <typename string_type>
  process_wait(const std::shared_ptr<boost::asio::io_context>& io_context,
               const std::shared_ptr<spdlog::logger>& logger,
               const std::string_view& exe_path,
               const std::initializer_list<string_type>& args)
      : process<true>(io_context, logger, exe_path, true, true, args, nullptr) {
  }

  process_wait(const std::shared_ptr<boost::asio::io_context>& io_context,
               const std::shared_ptr<spdlog::logger>& logger,
               const std::string_view& cmd_line)
      : process<true>(io_context, logger, cmd_line, true, true, nullptr) {}

  process_wait(
      const std::shared_ptr<boost::asio::io_context>& io_context,
      const std::shared_ptr<spdlog::logger>& logger,
      const std::string_view& cmd_line,
      const std::shared_ptr<boost::process::v2::process_environment>& env)
      : process<true>(io_context, logger, cmd_line, true, true, env) {}

  const std::string& get_stdout() const { return _stdout; }
  const std::string& get_stderr() const { return _stderr; }
  int get_exit_code() const { return _exit_code; }
  int get_exit_status() const { return _exit_status; }

  void start_process() {
    process<true>::start_process(
        [this](const process<true>&, int exit_code, int exit_status,
               const std::string& std_out, const std::string& std_err) {
          absl::MutexLock l(_waiter);
          _completed = true;
          _stdout = std_out;
          _stderr = std_err;
          _exit_code = exit_code;
          _exit_status = exit_status;
        },
        {});
  }

  void start_process(const std::chrono::system_clock::duration& timeout) {
    process<true>::start_process(
        [this](const process<true>&, int exit_code, int exit_status,
               const std::string& std_out, const std::string& std_err) {
          absl::MutexLock l(_waiter);
          _completed = true;
          _stdout = std_out;
          _stderr = std_err;
          _exit_code = exit_code;
          _exit_status = exit_status;
        },
        timeout);
  }

  void wait() {
    absl::MutexLock l(_waiter);
    if (!_completed) {
      _waiter.Await(absl::Condition(&_completed));
    }
  }
};

TEST_F(process_test, echo) {
  using namespace std::literals;
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, ECHO_PATH, {"hello"s}));
  to_wait->start_process();
  to_wait->wait();
  EXPECT_EQ(to_wait->get_exit_code(), 0);
  EXPECT_EQ(to_wait->get_exit_status(), e_exit_status::normal);
  EXPECT_EQ(to_wait->get_stdout(), "hello" END_OF_LINE);
  EXPECT_EQ(to_wait->get_stderr(), "");
}

#ifndef _WIN32
#if defined(SYS_pidfd_open)

namespace {
/**
 * @brief Counts the number of file descriptors currently opened by this
 * process, by listing /proc/self/fd.
 */
static unsigned count_open_fds() {
  unsigned count = 0;
  DIR* dir = opendir("/proc/self/fd");
  if (dir) {
    struct dirent* elem = readdir(dir);
    while (elem) {
      if (elem->d_type != DT_DIR) {
        ++count;
      }
      elem = readdir(dir);
    }
    closedir(dir);
    return count - 1;
  }
  return 0;
}

/**
 * @brief RAII helper that restores the RLIMIT_NOFILE soft limit on
 * destruction, even if the test fails before reaching the end of its body.
 */
class rlimit_nofile_guard {
 public:
  rlimit_nofile_guard() { getrlimit(RLIMIT_NOFILE, &_original); }
  ~rlimit_nofile_guard() { setrlimit(RLIMIT_NOFILE, &_original); }

  const struct rlimit& original() const { return _original; }

 private:
  struct rlimit _original;
};
}  // namespace

/**
 * @brief Lowers the number of file descriptors this process is allowed to
 * open, just enough so the stdin/stdout/stderr pipes of the child process
 * can still be created, but not enough for the additional pidfd_open() call
 * used to watch the child process. We then check that an exception is thrown
 * ⚠️ This test can't be launched alone, another process_test must be launched
 * before in order to initialize asio fds
 */
TEST_F(process_test, pidfd_open_failure) {
  using namespace std::literals;

  rlimit_nofile_guard rlimit_guard;

  struct rlimit low_limit = rlimit_guard.original();
  // 3 pipes (stdin, stdout, stderr) need 2 file descriptors each to be
  // created: that leaves no room left for the pidfd_open() call.
  low_limit.rlim_cur = count_open_fds() + 6;
  ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &low_limit), 0);

  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, ECHO_PATH, {"hello"s}));

  EXPECT_THROW(to_wait->start_process(), com::centreon::exceptions::msg_fmt);
}

#endif  // defined(SYS_pidfd_open)
#endif  // !_WIN32

TEST_F(process_test, throw_on_error) {
  using namespace std::literals;
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, "turlututu", {"hello"s}));
  ASSERT_THROW(to_wait->start_process(), std::exception);
}

TEST_F(process_test, script_error) {
  using namespace std::literals;
#ifdef _WIN32
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, "tests\\\\bad_script.bat"));
#else
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, "/bin/sh", {"taratata"s}));
#endif
  to_wait->start_process();
  to_wait->wait();
  ASSERT_NE(to_wait->get_exit_code(), 0);
  ASSERT_EQ(to_wait->get_stdout(), "");
  ASSERT_GT(to_wait->get_stderr().length(), 10);
}

#ifndef _WIN32

TEST_F(process_test, stdin_to_stdout) {
  ::remove("toto.sh");
  std::ofstream script("toto.sh");
  script << "while read line ; do echo receive $line ; done" << std::endl;

  std::shared_ptr<process_wait> loopback(
      new process_wait(g_io_context, _logger, "/bin/sh  toto.sh"));

  loopback->start_process();

  std::string expected;
  for (unsigned ii = 0; ii < 10; ++ii) {
    if (ii > 5) {
      // in order to let some async_read_some complete
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    loopback->write_to_child_stdin(fmt::format("hello{}\n", ii));
    expected += fmt::format("receive hello{}\n", ii);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  loopback->kill();
  loopback->wait();
  ASSERT_EQ(expected, loopback->get_stdout());
}

TEST_F(process_test, shell_stdin_to_stdout) {
  std::shared_ptr<process_wait> loopback(
      new process_wait(g_io_context, _logger, "/bin/sh"));

  loopback->start_process();

  std::string expected;
  for (unsigned ii = 0; ii < 10; ++ii) {
    if (ii > 5) {
      // in order to let some async_read_some complete
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    loopback->write_to_child_stdin(fmt::format("echo hello{}\n", ii));
    expected += fmt::format("hello{}\n", ii);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  loopback->kill();
  loopback->wait();
  ASSERT_EQ(expected, loopback->get_stdout());
}

#endif

TEST_F(process_test, kill_process) {
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, SLEEP_PATH, {"10"}));
  to_wait->start_process();

  // wait process starts
  std::this_thread::sleep_for(std::chrono::seconds(1));
  int pid = to_wait->get_pid();
  // kill process
  to_wait->kill();
  std::this_thread::sleep_for(std::chrono::seconds(1));
#ifdef _WIN32
  auto process_handle =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  ASSERT_NE(process_handle, nullptr);
  DWORD exit_code;
  ASSERT_EQ(GetExitCodeProcess(process_handle, &exit_code), TRUE);
  ASSERT_NE(exit_code, STILL_ACTIVE);
  CloseHandle(process_handle);
#else
  ASSERT_EQ(kill(pid, 0), -1);
#endif
}

#ifdef _WIN32
/**
 * @brief Returns the id of the first process named exe_name whose parent is
 * parent_pid, 0 if there is none.
 */
static DWORD find_child_process(DWORD parent_pid, const wchar_t* exe_name) {
  DWORD found = 0;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return 0;
  }
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL ok = Process32FirstW(snapshot, &entry); ok && !found;
       ok = Process32NextW(snapshot, &entry)) {
    if (entry.th32ParentProcessID == parent_pid &&
        !_wcsicmp(entry.szExeFile, exe_name)) {
      found = entry.th32ProcessID;
    }
  }
  CloseHandle(snapshot);
  return found;
}

/**
 * The children of a killed process must not survive it: a plugin killed on
 * timeout must not leave processes that keep its files open.
 */
TEST_F(process_test, kill_process_kills_descendants) {
  char system_dir[MAX_PATH];
  ASSERT_NE(GetSystemDirectoryA(system_dir, MAX_PATH), 0u);
  std::shared_ptr<process_wait> to_wait(new process_wait(
      g_io_context, _logger, std::string(system_dir) + "\\cmd.exe",
      {"/c", "ping", "-n", "30", "127.0.0.1"}));
  to_wait->start_process();

  DWORD child_pid = 0;
  for (auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
       !child_pid && std::chrono::steady_clock::now() < end;
       std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
    child_pid = find_child_process(to_wait->get_pid(), L"ping.exe");
  }
  ASSERT_NE(child_pid, 0u);
  // opened before the kill, so that its id cannot be reused meanwhile
  HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, child_pid);
  ASSERT_NE(child, nullptr);

  to_wait->kill();
  DWORD wait_result = WaitForSingleObject(child, 10000);
  EXPECT_EQ(wait_result, WAIT_OBJECT_0);
  if (wait_result != WAIT_OBJECT_0) {
    TerminateProcess(child, 1);
  }
  CloseHandle(child);
  to_wait->wait();
}
#endif

TEST_F(process_test, timeout) {
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, SLEEP_PATH, {"2"}));
  to_wait->start_process(std::chrono::milliseconds(500));
  to_wait->wait();
  EXPECT_EQ(to_wait->get_exit_status(), e_exit_status::timeout);
#ifndef _WIN32
  EXPECT_EQ(to_wait->get_exit_code(), 9);
  EXPECT_EQ(to_wait->get_stdout(), "");
#endif
  EXPECT_EQ(to_wait->get_stderr(), "");
}

TEST_F(process_test, environment) {
  std::unordered_map<boost::process::v2::environment::key,
                     boost::process::v2::environment::value>
      my_env = {{"env1", "env1_value"}, {"env2", "env2_value"}};

  std::shared_ptr<boost::process::v2::process_environment> env =
      std::make_shared<boost::process::v2::process_environment>(my_env);
  std::shared_ptr<process_wait> to_wait(
      new process_wait(g_io_context, _logger, ECHO_ENV1_ENV2, env));
  to_wait->start_process();
  to_wait->wait();
  EXPECT_EQ(to_wait->get_exit_code(), 0);
  EXPECT_EQ(to_wait->get_exit_status(), e_exit_status::normal);
  EXPECT_EQ(to_wait->get_stdout(), "env1_value env2_value" END_OF_LINE);
  EXPECT_EQ(to_wait->get_stderr(), "");
}

#ifndef _WIN32

TEST_F(process_test, stdout_to_file) {
  using namespace std::literals;
  std::shared_ptr<process_wait> to_wait(new process_wait(
      g_io_context, _logger,
      "/bin/sh -c '/bin/echo \"tototiti tata \" >> toto.txt'"));
  to_wait->start_process();
  to_wait->wait();
  EXPECT_EQ(to_wait->get_exit_code(), 0);
  EXPECT_EQ(to_wait->get_exit_status(), e_exit_status::normal);
  EXPECT_EQ(to_wait->get_stdout(), "");
  EXPECT_EQ(to_wait->get_stderr(), "");
  std::ifstream f("toto.txt");
  std::string first_line;
  std::getline(f, first_line);
  EXPECT_EQ(first_line, "tototiti tata ");
}

#endif

#ifndef _WIN32

/**
 * @brief Helper: run a process with streaming stdout/stderr handlers and wait
 * for completion. Returns the accumulated output.
 *
 */
static void run_with_streaming_handler(const std::string& cmd,
                                       bool use_stdout_handler,
                                       std::string& accumulated_out,
                                       bool& order_ok_out,
                                       int& chunk_count_out) {
  absl::Mutex mutex;
  bool completed = false;
  accumulated_out.clear();
  order_ok_out = true;
  chunk_count_out = 0;
  size_t expected_pos = 0;

  using reader_type = std::function<void(const boost::system::error_code&,
                                         const std::string_view&)>;

  reader_type chunk_handler = [&](const boost::system::error_code& err,
                                  const std::string_view& data) {
    if (err) {
      return;
    }
    absl::MutexLock l(mutex);
    ++chunk_count_out;
    for (unsigned char c : data) {
      if (c != static_cast<unsigned char>('0' + expected_pos % 10)) {
        order_ok_out = false;
      }
      ++expected_pos;
    }
    accumulated_out.append(data);
  };

  reader_type noop_handler = [](const boost::system::error_code&,
                                const std::string_view&) {};

  auto proc = std::make_shared<process<true>>(g_io_context, _logger, cmd, true,
                                              false, nullptr);
  proc->start_process(
      [&](const process<true>&, int, e_exit_status, const std::string&,
          const std::string&) {
        absl::MutexLock l(mutex);
        completed = true;
      },
      std::move(use_stdout_handler ? chunk_handler : noop_handler),
      std::move(use_stdout_handler ? noop_handler : chunk_handler),
      std::chrono::seconds(10));

  absl::MutexLock l(mutex);
  mutex.Await(absl::Condition(&completed));
}

// Outputs 20000 bytes of cycling digits "0123456789..."
static constexpr const char* kLargeStdoutCmd =
    "/bin/sh -c 'i=0; while [ $i -lt 2000 ]; do "
    "printf \"0123456789\"; i=$((i+1)); done'";

// Same but to stderr.
static constexpr const char* kLargeStderrCmd =
    "/bin/sh -c 'i=0; while [ $i -lt 2000 ]; do "
    "printf \"0123456789\" >&2; i=$((i+1)); done'";

static constexpr size_t kLargeOutputSize = 20000;  // 10 chars × 2000

/**
 * @brief Verifies that when stdout output exceeds the 4096-byte read buffer,
 * all chunks are delivered to the stdout_handler in order and no data is lost.
 *
 */
TEST_F(process_test, stdout_handler_ordering_large_output) {
  std::string accumulated;
  bool order_ok;
  int chunk_count;

  run_with_streaming_handler(kLargeStdoutCmd, /*stdout=*/true, accumulated,
                             order_ok, chunk_count);

  EXPECT_EQ(accumulated.size(), kLargeOutputSize)
      << "incomplete stdout: received " << accumulated.size() << " of "
      << kLargeOutputSize << " bytes";
  EXPECT_TRUE(order_ok) << "stdout chunks received out of order";
  // Must have been split into multiple 4096-byte reads
  EXPECT_GT(chunk_count, 1) << "expected multiple chunks for a "
                            << kLargeOutputSize << "-byte output";
}

/**
 * @brief Same ordering guarantee for the stderr_handler path.
 */
TEST_F(process_test, stderr_handler_ordering_large_output) {
  std::string accumulated;
  bool order_ok;
  int chunk_count;

  run_with_streaming_handler(kLargeStderrCmd, /*stdout=*/false, accumulated,
                             order_ok, chunk_count);

  EXPECT_EQ(accumulated.size(), kLargeOutputSize)
      << "incomplete stderr: received " << accumulated.size() << " of "
      << kLargeOutputSize << " bytes";
  EXPECT_TRUE(order_ok) << "stderr chunks received out of order";
  EXPECT_GT(chunk_count, 1);
}

#endif  // !_WIN32

static bool check(std::string const& cmdline,
                  std::vector<std::string_view> const& res) {
  try {
    process_args cmd(cmdline);
    if (cmd.get_c_args().size() != res.size() + 1)  // nullptr at the end
      return false;
    auto parse_iter = cmd.get_c_args().begin();
    auto expected_iter = res.begin();
    for (; expected_iter != res.end(); ++parse_iter, ++expected_iter)
      if (*expected_iter != *parse_iter)
        return false;
  } catch (std::exception const& e) {
    (void)e;
    return false;
  }
  return true;
}

static bool check_invalid_cmdline() {
  try {
    process_args arg("'12 12");
  } catch (std::exception const& e) {
    (void)e;
    return true;
  }
  return false;
}

TEST_F(process_test, parse_commandline) {
  EXPECT_TRUE(check_invalid_cmdline());
  {
    std::string cmdline("\\ echo -n \"test\"");
    std::vector<std::string_view> res;
    res.push_back(" echo");
    res.push_back("-n");
    res.push_back("test");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("test \"|\" \"\" \"|\"");
    std::vector<std::string_view> res;
    res.push_back("test");
    res.push_back("|");
    res.push_back("");
    res.push_back("|");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("");
    std::vector<std::string_view> res;
    EXPECT_FALSE(check(cmdline, res));
  }

  {
    std::string cmdline("        \t\t\t\t\t       ");
    std::vector<std::string_view> res;
    EXPECT_FALSE(check(cmdline, res));
  }

  {
    std::string cmdline("aa\tbbb c\tdd ee");
    std::vector<std::string_view> res;
    res.push_back("aa");
    res.push_back("bbb");
    res.push_back("c");
    res.push_back("dd");
    res.push_back("ee");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline(" aa    bbb \t  c  dd  ee    \t");
    std::vector<std::string_view> res;
    res.push_back("aa");
    res.push_back("bbb");
    res.push_back("c");
    res.push_back("dd");
    res.push_back("ee");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("    'aa bbb   cc' dddd   ");
    std::vector<std::string_view> res;
    res.push_back("aa bbb   cc");
    res.push_back("dddd");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("    \" aa bbb   cc \" dddd");
    std::vector<std::string_view> res;
    res.push_back(" aa bbb   cc ");
    res.push_back("dddd");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("  ' \" aa bbb bbb  cc ' ");
    std::vector<std::string_view> res;
    res.push_back(" \" aa bbb bbb  cc ");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline(" \" '\\n aaa 42 ' \" 4242 ");
    std::vector<std::string_view> res;
    res.push_back(" '\n aaa 42 ' ");
    res.push_back("4242");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("\\\\\" 1 2 \"");
    std::vector<std::string_view> res;
    res.push_back("\\ 1 2 ");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("\\\\\\\" 1 2 \\\"");
    std::vector<std::string_view> res;
    res.push_back("\\\"");
    res.push_back("1");
    res.push_back("2");
    res.push_back("\"");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline(" '12\\t ''34 56' \t \" 12 12 12 \" '99 9 9'");
    std::vector<std::string_view> res;
    res.push_back("12\t 34 56");
    res.push_back(" 12 12 12 ");
    res.push_back("99 9 9");
    EXPECT_TRUE(check(cmdline, res));
  }

  {
    std::string cmdline("\\.\\/\\-\\*\\1");
    std::vector<std::string_view> res;
    res.push_back("./-*1");
    EXPECT_TRUE(check(cmdline, res));
  }
}

TEST_F(process_test, encryption) {
  crypto::aes256 crypt("SGVsbG8gd29ybGQsIGRvZywgY2F0LCBwdXBwaWVzLgo=",
                       "U2FsdA==");

  std::string cmdline(" '12\\t ''34 56' \t \" 12 12 12 \" '99 9 9'");

  process_args cmd(cmdline);
  cmd.encrypt_args(crypt);
  cmd.clear_unencrypted_args();

  EXPECT_EQ(cmd.get_exe_path(), "12\t 34 56");
  ASSERT_EQ(cmd.get_c_args().size(), 4);  // nullptr at the end
  EXPECT_EQ(std::string_view(cmd.get_c_args()[0]), "12\t 34 56");
  EXPECT_EQ(std::string_view(cmd.get_c_args()[1]), std::string_view(""));
  EXPECT_EQ(std::string_view(cmd.get_c_args()[2]), std::string_view(""));
  EXPECT_EQ(cmd.get_c_args()[3], nullptr);

  cmd.decrypt_args(crypt);
  EXPECT_EQ(std::string_view(cmd.get_c_args()[0]), "12\t 34 56");
  EXPECT_EQ(std::string_view(cmd.get_c_args()[1]), " 12 12 12 ");
  EXPECT_EQ(std::string_view(cmd.get_c_args()[2]), "99 9 9");
  EXPECT_EQ(cmd.get_c_args()[3], nullptr);
}

TEST_F(process_test, dump_shows_plain_args) {
  process_args cmd("/usr/bin/echo a b");
  EXPECT_EQ(fmt::format("{}", cmd), R"(["/usr/bin/echo", "a", "b", ])");
}

// arguments may hold credentials: once encrypted, dump shows the executable
// only, even while the arguments are decrypted for start_process
TEST_F(process_test, dump_masks_encrypted_args) {
  crypto::aes256 crypt("SGVsbG8gd29ybGQsIGRvZywgY2F0LCBwdXBwaWVzLgo=",
                       "U2FsdA==");
  process_args cmd("/usr/bin/echo secret1 secret2");
  cmd.encrypt_args(crypt);
  cmd.clear_unencrypted_args();
  EXPECT_EQ(fmt::format("{}", cmd), R"(["/usr/bin/echo", ***, ***, ])");

  cmd.decrypt_args(crypt);
  EXPECT_EQ(fmt::format("{}", cmd), R"(["/usr/bin/echo", ***, ***, ])");
}
