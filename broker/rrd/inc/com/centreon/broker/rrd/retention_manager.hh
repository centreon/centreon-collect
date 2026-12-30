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

#ifndef CCB_RRD_RETENTION_MANAGER_HH
#define CCB_RRD_RETENTION_MANAGER_HH

#include "com/centreon/broker/rrd/merge.hh"

#include <atomic>
#include <chrono>
#include <deque>
#include <tuple>

#include <absl/container/flat_hash_set.h>
#include <absl/synchronization/mutex.h>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json_fwd.hpp>

namespace com::centreon::broker::rrd {

/**
 * @brief Configuration of the retention of an RRD output.
 */
struct retention_config {
  /// Directory of the metric RRD files and of their buffers.
  std::filesystem::path metrics_dir;
  /// Directory of the status RRD files and of their buffers.
  std::filesystem::path status_dir;
  /// A buffer that received nothing during this time is merged (seconds).
  uint32_t orphan_interval = 3600;
  /// A buffer with this number of points is merged.
  uint32_t merge_samples_threshold = 2048;
  /// Memory of all the buffers of the output, in bytes; above it, the biggest
  /// buffers are written to disk.
  uint64_t memory_limit = 256 * 1024 * 1024;
};

/**
 * @class retention_manager
 * @brief Buffers of the points RRD refused because they were older than the
 * last update of their file, and their merge into these files.
 *
 * One per RRD stream, with the directories of this stream.
 *
 * Routing (stream::_write_point()): a point is written directly; if RRD refuses
 * it, the date of the refusal is kept in the buffer of the metric or status,
 * the point goes to the buffer, and the next points older than this date go to
 * the buffer without a write attempt (route()).
 *
 * Buffers: their points in memory, up to memory_limit for the whole output;
 * above it, the biggest ones are appended to their file <id>.prot in the
 * directory of their RRD file, until the memory of the points is under half
 * the limit. At stop(), every buffer
 * is written to its file. At start, these files are known by their header only
 * (number of points and interval), their points are read at the merge.
 *
 * Merges: one at a time, on the shared asio pool. A merge is chosen, in this
 * order, among the buffers that received nothing for orphan_interval, then
 * the buffers of at least merge_samples_threshold points, then the complete
 * episodes (their late points reach the last update of the file refused at
 * their start), then the buffers that received nothing during
 * activity_threshold intervals of their metric while the stream received other
 * events. A buffer is merged by size or as complete only once it received
 * nothing for settle_delay (by size anyway at 4 times the threshold): a backlog
 * arriving in a burst is merged in one go, not cut at the threshold with a
 * tail waiting for the end of its episode. The choice is evaluated by
 * evaluate(), called by the stream after each event and by its flush(), and at
 * the end of each merge, which posts the next one. A buffer whose merge failed
 * waits retry_delay, doubled at each failure up to max_retry_delay.
 *
 * Writes to a file being merged wait for the end of the merge (merge_guard):
 * the stream thread is blocked, the events stay in the muxer, unacknowledged.
 */
class retention_manager {
 public:
  using clock = std::chrono::steady_clock;
  /**
   * @brief A metric or a status: the RRD file and the buffer it designates.
   */
  struct key {
    uint64_t id;  ///< metric_id, or index_id for a status.
    bool is_status;

    bool operator==(const key& other) const {
      return id == other.id && is_status == other.is_status;
    }
    bool operator!=(const key& other) const { return !(*this == other); }
    bool operator<(const key& other) const {
      return std::tie(id, is_status) < std::tie(other.id, other.is_status);
    }
    template <typename H>
    friend H AbslHashValue(H h, const key& k) {
      return H::combine(std::move(h), k.id, k.is_status);
    }
  };

  /**
   * @brief Parameters of the RRD file of a metric or a status, kept with its
   * buffer to create the file if it does not exist anymore.
   */
  struct file_params {
    uint32_t interval = 0;
    uint32_t rrd_len = 0;
    Metric_ValueType value_type = Metric_ValueType_GAUGE;
  };

 private:
  struct buffer {
    file_params params;
    /// Points in memory, in their arrival order.
    std::vector<retention_point> memory_points;
    std::optional<retention_point> primer;
    /// Points in the buffer file, unknown until a merge reads them.
    size_t disk_points = 0;
    bool on_disk = false;
    /// Last update of the RRD file known from a refusal, 0 if unknown.
    uint64_t last_update = 0;
    /// Last update of the file when the episode started (first point of an
    /// empty buffer), 0 if unknown: the episode is complete when its late
    /// points reach it.
    uint64_t episode_end = 0;
    /// Newest time among the points of the episode.
    uint64_t newest_time = 0;
    clock::time_point last_activity;
    /// Events received by the stream at the last activity.
    uint64_t events_at_activity = 0;
    clock::time_point no_merge_before;
    uint32_t failure_count = 0;
    std::string last_error;
    bool in_merge = false;
    bool rebuilding = false;
    /// Changes when the buffer is removed and created again.
    uint64_t generation = 0;

    size_t points() const { return memory_points.size() + disk_points; }
  };

  struct job {
    key k;
    uint64_t generation;
    file_params params;
    std::vector<retention_point> memory_points;
    std::optional<retention_point> primer;
    bool on_disk;
  };

  enum class criterion { orphan, size, complete, activity };

  const retention_config _config;
  const std::function<void(const std::filesystem::path&)> _flush;
  boost::asio::io_context& _io_context;
  const std::function<clock::time_point()> _now;
  std::shared_ptr<spdlog::logger> _logger;

  /// Events received by the stream, see event_received().
  std::atomic<uint64_t> _events;
  /* Number of buffers, read without lock by has_buffers(). Only the stream
   * creates buffers (add()), the merges only remove some: when the stream
   * reads 0, it stays 0 until the stream itself adds a buffer. */
  std::atomic<size_t> _buffer_count;
  /* A summary is still to be logged (merges done, end of the failures):
   * evaluate() keeps posting the jobs that log it even without buffer. */
  std::atomic<bool> _summary_pending;
  /* Copy of _busy, read without lock by evaluate(): while a job is posted,
   * it posts the next one itself. A stale value only delays a merge to the
   * next event. */
  std::atomic<bool> _job_posted;

  mutable absl::Mutex _data_m;
  absl::flat_hash_map<key, buffer> _buffers ABSL_GUARDED_BY(_data_m);
  uint64_t _memory ABSL_GUARDED_BY(_data_m);
  uint64_t _next_generation ABSL_GUARDED_BY(_data_m);
  bool _busy ABSL_GUARDED_BY(_data_m);
  bool _stopping ABSL_GUARDED_BY(_data_m);
  bool _stopped ABSL_GUARDED_BY(_data_m);
  clock::time_point _next_scan ABSL_GUARDED_BY(_data_m);
  std::deque<std::pair<key, criterion>> _candidates ABSL_GUARDED_BY(_data_m);

  /* Statistics and summaries. */
  uint64_t _merges ABSL_GUARDED_BY(_data_m);
  uint64_t _merged_points ABSL_GUARDED_BY(_data_m);
  std::chrono::microseconds _merge_duration ABSL_GUARDED_BY(_data_m);
  uint64_t _summary_merges ABSL_GUARDED_BY(_data_m);
  uint64_t _summary_points ABSL_GUARDED_BY(_data_m);
  std::chrono::microseconds _summary_duration ABSL_GUARDED_BY(_data_m);
  clock::time_point _next_merge_summary ABSL_GUARDED_BY(_data_m);
  absl::flat_hash_set<key> _failing_keys ABSL_GUARDED_BY(_data_m);
  std::string _last_failure ABSL_GUARDED_BY(_data_m);
  clock::time_point _next_failure_summary ABSL_GUARDED_BY(_data_m);
  bool _was_failing ABSL_GUARDED_BY(_data_m);
  /// After a failed write of a buffer file, no other one before this time.
  clock::time_point _next_spill ABSL_GUARDED_BY(_data_m);

  /// The file being merged (see merge_guard).
  absl::Mutex _merging_key_m;
  std::optional<key> _merging_key ABSL_GUARDED_BY(_merging_key_m);

  std::filesystem::path _rrd_path(const key& k) const;
  std::filesystem::path _buffer_path(const key& k) const;
  void _remove_buffer_file(const key& k) const;
  static size_t _capacity(const buffer& b);
  void _release_points(buffer& b) ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  std::vector<retention_point> _take_points(buffer& b)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _erase(absl::flat_hash_map<key, buffer>::iterator it)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  bool _eligible(const buffer& b, criterion c, clock::time_point now) const
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _scan(clock::time_point now) ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  std::optional<job> _next_job(clock::time_point now)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _post_job() ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _set_busy(bool busy) ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _run_job() ABSL_LOCKS_EXCLUDED(_data_m);
  void _merge(job& j) ABSL_LOCKS_EXCLUDED(_data_m, _merging_key_m);
  /**
   * @brief Condition of stop(): no merge task posted or running.
   *
   * @return true if no merge task is posted or running.
   */
  bool _not_busy() const ABSL_SHARED_LOCKS_REQUIRED(_data_m) { return !_busy; }
  void _log_summaries(clock::time_point now)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  void _spill_if_needed() ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  bool _write_to_disk(const key& k, buffer& b)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);
  bool _append_to_disk(const key& k,
                       const file_params& params,
                       const std::vector<retention_point>& points,
                       const std::optional<retention_point>& primer);
  static std::string _rebuild_hint(const key& k);
  /// The content of a buffer file.
  struct disk_buffer {
    file_params params;
    std::vector<retention_point> points;
    std::optional<retention_point> primer;
  };
  std::optional<disk_buffer> _read_disk(const key& k);
  void _load() ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m);

 public:
  /// A buffer is merged after this number of intervals without a new point.
  static constexpr uint32_t activity_threshold = 3;
  /// Delay before the first retry of a failed merge.
  static constexpr std::chrono::seconds retry_delay{120};
  /// The delay doubles at each failure up to this one.
  static constexpr std::chrono::seconds max_retry_delay{3600};
  /// A buffer is merged by size or as complete once it received nothing for
  /// this delay.
  static constexpr std::chrono::seconds settle_delay{2};
  /// Minimum delay between two scans of the buffers to choose merges.
  static constexpr std::chrono::seconds scan_interval{2};
  /// Delay between two summary log lines (merges done, merges failing).
  static constexpr std::chrono::seconds summary_interval{600};

  /**
   * @brief Points received during the rebuild of a file, see take_rebuilt().
   */
  struct rebuilt_points {
    file_params params;
    std::vector<retention_point> points;
  };

  /**
   * @brief What to do with a point (see route()).
   */
  enum class route_decision {
    /// Try to write it in the RRD file: the identifier has no buffer, so no
    /// merge of its file runs nor can start during the write.
    write,
    /// Try to write it under a merge_guard, then tell set_last_update(): the
    /// identifier has a buffer, a merge of its file may run.
    write_with_buffer,
    buffer,     ///< Older than the last update of the file: to the buffer.
    duplicate,  ///< At the last update of the file.
  };

  /**
   * @class merge_guard
   * @brief While it lives, no merge runs on the file of a metric or status:
   * its constructor waits for the end of the merge of this file if one runs.
   */
  class ABSL_SCOPED_LOCKABLE merge_guard {
    retention_manager* const _mgr;
    const key _key;

    bool _file_free() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mgr->_merging_key_m);

   public:
    merge_guard(retention_manager* mgr, const key& k)
        ABSL_EXCLUSIVE_LOCK_FUNCTION(mgr->_merging_key_m);
    ~merge_guard() noexcept ABSL_UNLOCK_FUNCTION();
    merge_guard(const merge_guard&) = delete;
    merge_guard& operator=(const merge_guard&) = delete;
  };

  retention_manager(const retention_config& config,
                    std::function<void(const std::filesystem::path&)> flush,
                    boost::asio::io_context& io_context,
                    std::function<clock::time_point()> now = &clock::now);
  retention_manager(const retention_manager&) = delete;
  retention_manager& operator=(const retention_manager&) = delete;
  ~retention_manager() noexcept;

  /**
   * @brief Count an event received by the stream, for the end of episode
   * criterion. Called by the stream only.
   */
  void event_received() { ++_events; }
  /**
   * @brief Tell if a buffer exists, without lock. Called by the stream only:
   * false stays false until it adds a buffer itself (see _buffer_count).
   *
   * @return true if at least one buffer exists.
   */
  bool has_buffers() const {
    return _buffer_count.load(std::memory_order_acquire) != 0;
  }
  route_decision route(const key& k, uint64_t time) const
      ABSL_LOCKS_EXCLUDED(_data_m);
  void set_last_update(const key& k, uint64_t time)
      ABSL_LOCKS_EXCLUDED(_data_m);
  void add(const key& k,
           const file_params& params,
           const retention_point& p,
           uint64_t last_update,
           bool rebuilding = false) ABSL_LOCKS_EXCLUDED(_data_m);
  void remove(const key& k) ABSL_LOCKS_EXCLUDED(_data_m);
  rebuilt_points take_rebuilt(const key& k) ABSL_LOCKS_EXCLUDED(_data_m);
  void evaluate() ABSL_LOCKS_EXCLUDED(_data_m);
  void stop() ABSL_LOCKS_EXCLUDED(_data_m);
  void statistics(nlohmann::json& tree) const ABSL_LOCKS_EXCLUDED(_data_m);

  /// What the header of a buffer file gives without loading its points.
  struct buffer_header {
    uint32_t interval = 0;  ///< The last interval present.
    size_t points = 0;
  };
  static std::optional<buffer_header> read_header(
      const std::filesystem::path& path,
      bool is_status);

  /* For the tests. */
  size_t buffer_points(const key& k) const ABSL_LOCKS_EXCLUDED(_data_m);
  uint64_t memory() const ABSL_LOCKS_EXCLUDED(_data_m);
  bool idle() const ABSL_LOCKS_EXCLUDED(_data_m);
};

}  // namespace com::centreon::broker::rrd

#endif  // !CCB_RRD_RETENTION_MANAGER_HH
