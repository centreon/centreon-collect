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

using namespace com::centreon::broker::otlp;

/**
 * @brief Construct the exporter and its MetricsService stub.
 *
 * The gRPC channel is created by grpc_client_base from grpc.
 *
 * @param grpc gRPC channel options (endpoint, TLS, compression, keepalive)
 * @param export_timeout deadline of an Export call, in seconds
 * @param logger
 * @param module name of the module using the exporter, prefix of its logs
 */
otlp_exporter::otlp_exporter(
    const com::centreon::common::grpc::grpc_config::pointer& grpc,
    uint32_t export_timeout,
    const std::shared_ptr<spdlog::logger>& logger,
    std::string module)
    : com::centreon::common::grpc::grpc_client_base(grpc, logger),
      _in_flight(std::make_shared<calls_in_flight>()),
      _stub(::opentelemetry::proto::collector::metrics::v1::MetricsService::
                NewStub(_channel)),
      _export_timeout(export_timeout),
      _module(std::move(module)) {}

/**
 * @brief Send a batch with a unary MetricsService::Export call, without waiting
 * for the collector.
 *
 * The client context, request and response are kept in a pending_call held by
 * the completion lambda. The call deadline is export_timeout seconds. On
 * completion, a failed call or datapoints rejected by the collector
 * (partial_success) are logged, then cb is called on a gRPC thread.
 *
 * @param request batch to send, moved into the pending call
 * @param nb_data number of datapoints of the batch, passed back to cb
 * @param cb completion callback, moved into the completion lambda
 */
void otlp_exporter::export_async(ExportRequest&& request,
                                 uint64_t nb_data,
                                 export_callback&& cb) {
  auto call = std::make_shared<pending_call>();
  call->request = std::move(request);
  call->nb_data = nb_data;
  call->ctx.set_deadline(std::chrono::system_clock::now() +
                         std::chrono::seconds(_export_timeout));

  {
    absl::MutexLock l(_in_flight->protect);
    _in_flight->calls.emplace(call.get(), call);
  }

  auto logger = get_logger();
  _stub->async()->Export(
      &call->ctx, &call->request, &call->response,
      [call, cb = std::move(cb), logger, in_flight = _in_flight,
       module = _module](const ::grpc::Status& status) {
        {
          absl::MutexLock l(in_flight->protect);
          in_flight->calls.erase(call.get());
        }
        if (!status.ok()) {
          SPDLOG_LOGGER_ERROR(logger, "{}: export of {} datapoints failed: {}",
                              module, call->nb_data, status.error_message());
        } else if (call->response.has_partial_success() &&
                   call->response.partial_success().rejected_data_points() >
                       0) {
          SPDLOG_LOGGER_ERROR(
              logger, "{}: collector rejected {} datapoints: {}", module,
              call->response.partial_success().rejected_data_points(),
              call->response.partial_success().error_message());
        }
        cb(status, call->response, call->nb_data);
      });
}

/**
 * @brief Cancel the Export calls in flight without waiting: gRPC completes
 * each one with CANCELLED soon after, on one of its threads.
 */
void otlp_exporter::cancel_exports() {
  std::vector<std::shared_ptr<pending_call>> calls;
  {
    absl::MutexLock l(_in_flight->protect);
    for (const auto& entry : _in_flight->calls)
      if (auto call = entry.second.lock())
        calls.push_back(std::move(call));
  }
  /* Outside the lock, which the completion lambda takes. */
  for (const auto& call : calls)
    call->ctx.TryCancel();
}
