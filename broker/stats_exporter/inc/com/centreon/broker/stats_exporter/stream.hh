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

#ifndef CCB_STATS_EXPORTER_STREAM_HH
#define CCB_STATS_EXPORTER_STREAM_HH

#include "com/centreon/broker/io/stream.hh"
#include "com/centreon/broker/otlp/otlp_exporter.hh"
#include "com/centreon/broker/stats_exporter/broker_source.hh"
#include "com/centreon/broker/stats_exporter/exporter_config.hh"
#include "com/centreon/broker/stats_exporter/poller_registry.hh"

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Output stream of a stats_exporter endpoint.
 *
 * write() feeds the poller registry with the Instance and InstanceStatus
 * events and acknowledges each one at once: it is stored, and nothing is
 * kept in retention while the collector is down. A start or a stop of a poller
 * is saved to disk first, because Engine does not repeat it. A timer on the
 * asio pool exports a snapshot of Broker and of the pollers every
 * export_interval seconds, one export in flight at a time.
 */
class stream : public io::stream, public std::enable_shared_from_this<stream> {
  const exporter_config::pointer _conf;
  const poller_registry::pointer _registry;
  const std::shared_ptr<broker_source> _source;
  const std::shared_ptr<otlp::exporter_base> _exporter;
  const std::shared_ptr<spdlog::logger> _logger;
  const time_t _start_time;

  mutable absl::Mutex _protect;
  asio::steady_timer _timer ABSL_GUARDED_BY(_protect);
  bool _stopped ABSL_GUARDED_BY(_protect) = false;
  bool _inflight ABSL_GUARDED_BY(_protect) = false;
  /* An export tick (_on_timer) is running. */
  bool _ticking ABSL_GUARDED_BY(_protect) = false;
  uint64_t _exports_sent ABSL_GUARDED_BY(_protect) = 0;
  uint64_t _exports_skipped ABSL_GUARDED_BY(_protect) = 0;
  absl::flat_hash_map<int, uint64_t> _export_failures ABSL_GUARDED_BY(_protect);

  void _schedule() ABSL_EXCLUSIVE_LOCKS_REQUIRED(_protect);
  bool _tick_ended() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(_protect);
  bool _export_ended() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(_protect);
  void _on_timer(const boost::system::error_code& ec)
      ABSL_LOCKS_EXCLUDED(_protect);
  void _on_exported(const ::grpc::Status& status) ABSL_LOCKS_EXCLUDED(_protect);
  void _save_registry() noexcept;

 public:
  stream(const exporter_config::pointer& conf,
         const poller_registry::pointer& registry,
         const std::shared_ptr<broker_source>& source,
         const std::shared_ptr<otlp::exporter_base>& exporter,
         const std::shared_ptr<asio::io_context>& io_context,
         const std::shared_ptr<spdlog::logger>& logger,
         time_t start_time);
  ~stream() noexcept override = default;

  void start() ABSL_LOCKS_EXCLUDED(_protect);
  bool export_now() ABSL_LOCKS_EXCLUDED(_protect);

  bool read(std::shared_ptr<io::data>& d, time_t deadline) override;
  int write(const std::shared_ptr<io::data>& d) override;
  int flush() override;
  int32_t stop() override ABSL_LOCKS_EXCLUDED(_protect);
  void statistics(nlohmann::json& tree) const override
      ABSL_LOCKS_EXCLUDED(_protect);
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_STREAM_HH
