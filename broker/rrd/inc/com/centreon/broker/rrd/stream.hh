/**
 * Copyright 2011-2013, 2026 Centreon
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

#ifndef CCB_RRD_STREAM_HH
#define CCB_RRD_STREAM_HH

#include "bbdo/rebuild_message.pb.h"
#include "bbdo/remove_graph_message.pb.h"
#include "bbdo/storage.pb.h"
#include "com/centreon/broker/io/stream.hh"
#include "com/centreon/broker/rrd/backend.hh"
#include "com/centreon/broker/rrd/cached.hh"
#include "com/centreon/broker/rrd/lib.hh"
#include "com/centreon/broker/rrd/retention_manager.hh"

namespace com::centreon::broker {

namespace rrd {
/**
 *  @class stream stream.hh "com/centreon/broker/rrd/stream.hh"
 *  @brief RRD stream class.
 *
 *  Write RRD files. A point older than the last update of its file is not
 *  lost: it goes to the retention, which merges it later into the file (see
 *  retention_manager and write()).
 */
template <typename T>
class stream : public io::stream {
  /// Metrics or statuses being rebuilt, with the last time written by the
  /// rebuild.
  using rebuild_cache = absl::flat_hash_map<uint64_t, uint64_t>;

  using rebuild_metric_to_index =
      boost::container::flat_map<uint64_t, uint64_t>;

  std::filesystem::path _metrics_path;
  rebuild_cache _metrics_last_rebuilt;
  rebuild_metric_to_index _metrics_to_index_rebuild;
  std::filesystem::path _status_path;
  rebuild_cache _status_last_rebuilt;
  const bool _write_metrics;
  const bool _write_status;
  T _backend;

  /* Loggers */
  std::shared_ptr<spdlog::logger> _logger;

  /// Declared after _backend, which it flushes: destroyed first.
  std::unique_ptr<retention_manager> _retention;

  /// Directories of the RRD files, ending with a separator: a path is built
  /// for each point, and a std::filesystem::path would cost more than the rest
  /// of its routing.
  std::string _metrics_prefix;
  std::string _status_prefix;
  /// The last path built by _path(), reused to avoid an allocation per point.
  std::string _path_buffer;

  void _rebuild_data(const RebuildMessage& rm);
  void _process_metric(const Metric& m);
  void _process_status(const Status& s);
  void _write_point(const retention_manager::key& k,
                    const retention_manager::file_params& params,
                    const retention_point& p);
  void _remove(const retention_manager::key& k, bool keep_retention = false);
  void _end_rebuild(const retention_manager::key& k, uint64_t last_rebuilt);
  const std::string& _path(const retention_manager::key& k);
  void _rebuild(const RebuildMessage& rm);
  void _rebuild_start(const RebuildMessage& rm);
  void _rebuild_end(const RebuildMessage& rm);
  void _remove_graphs(const RemoveGraphMessage& rgm);

  stream(std::filesystem::path metrics_path,
         std::filesystem::path status_path,
         const std::filesystem::path& backend_path,
         uint32_t cache_size,
         bool write_metrics,
         bool write_status);

 public:
  stream(std::filesystem::path metrics_path,
         std::filesystem::path status_path,
         uint32_t cache_size,
         const retention_config& retention_cfg,
         bool write_metrics = true,
         bool write_status = true);
  stream(std::filesystem::path metrics_path,
         std::filesystem::path status_path,
         uint32_t cache_size,
         std::string const& local,
         const retention_config& retention_cfg,
         bool write_metrics = true,
         bool write_status = true);
  stream(std::filesystem::path metrics_path,
         std::filesystem::path status_path,
         uint32_t cache_size,
         unsigned short port,
         const retention_config& retention_cfg,
         bool write_metrics = true,
         bool write_status = true);
  stream(const stream&) = delete;
  stream& operator=(const stream&) = delete;
  ~stream() noexcept = default;
  bool read(std::shared_ptr<io::data>& d, time_t deadline) override;
  void update() override;
  int32_t write(std::shared_ptr<io::data> const& d) override;
  int flush() override;
  int32_t stop() override;
  void statistics(nlohmann::json& tree) const override;

  /**
   * @brief For the tests: the retention of the stream.
   *
   * @return The retention manager.
   */
  retention_manager& retention() { return *_retention; }
};

}  // namespace rrd

}  // namespace com::centreon::broker

#endif  // !CCB_RRD_STREAM_HH
