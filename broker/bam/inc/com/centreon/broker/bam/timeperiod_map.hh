/**
 * Copyright 2014, 2020-2024 Centreon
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

#ifndef CCB_BAM_TIMEPERIOD_MAP_HH
#define CCB_BAM_TIMEPERIOD_MAP_HH

#include "common/timeperiods/timeperiod.hh"

namespace com::centreon::broker::bam {

/* BAM now evaluates timeperiods with the shared library; the numeric id stays
 * external (it is the map key here, as common::timeperiods has no id). */
using timeperiod_ptr =
    std::shared_ptr<com::centreon::common::timeperiods::timeperiod>;

/* A timeperiod attached to a BA, with its (external) id and default flag. */
struct ba_timeperiod {
  uint32_t id;
  timeperiod_ptr tp;
  bool is_default;
};

/**
 *  @class timeperiod_map timeperiod_map.hh
 * "com/centreon/broker/bam/timeperiod_map.hh"
 *  @brief Timeperiod map made to be shared between threads.
 */
class timeperiod_map {
 public:
  timeperiod_map();
  ~timeperiod_map();
  timeperiod_map(timeperiod_map const&);
  timeperiod_map& operator=(timeperiod_map const&);
  bool operator==(timeperiod_map const& other) const;

  timeperiod_ptr get_timeperiod(uint32_t id) const;
  /* The timeperiods by id, to resolve their exclusions. */
  const absl::btree_map<uint32_t, timeperiod_ptr>& get_timeperiods() const {
    return _map;
  }
  void add_timeperiod(uint32_t id, timeperiod_ptr ptr);
  void clear();
  void add_relation(uint32_t ba_id, uint32_t timeperiod_id, bool is_default);
  std::vector<ba_timeperiod> get_timeperiods_by_ba_id(uint32_t ba_id) const;

 private:
  absl::btree_map<uint32_t, timeperiod_ptr> _map;
  typedef std::multimap<uint32_t, std::pair<uint32_t, bool> >
      timeperiod_relation_map;
  timeperiod_relation_map _timeperiod_relations;
};
}  // namespace com::centreon::broker::bam

#endif  // !CCB_BAM_TIMEPERIOD_MAP_HH
