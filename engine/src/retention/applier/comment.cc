/**
 * Copyright 2011-2013 Merethis
 * Copyright 2014-2026 Centreon
 *
 * This file is part of Centreon Engine.
 *
 * Centreon Engine is free software: you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version 2
 * as published by the Free Software Foundation.
 *
 * Centreon Engine is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Centreon Engine. If not, see
 * <http://www.gnu.org/licenses/>.
 */

#include "com/centreon/engine/comment.hh"
#include "com/centreon/engine/configuration/applier/state.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/retention/applier/comment.hh"

using namespace com::centreon::engine::retention;
using namespace com::centreon::engine;

/**
 *  Add comments on appropriate hosts and services.
 *
 *  @param[in] lst The comment list to add.
 */
void applier::comment::apply(list_comment const& lst) {
  // Big speedup when reading retention.dat in bulk.

  for (list_comment::const_iterator it(lst.begin()), end(lst.end()); it != end;
       ++it) {
    if ((*it)->comment_type() == retention::comment::host)
      _add_host_comment(**it);
    else
      _add_service_comment(**it);
  }
}

/**
 *  Add host comment.
 *
 *  @param[in] obj The comment to add into the host.
 */
void applier::comment::_add_host_comment(
    retention::comment const& obj) throw() {
  std::shared_ptr<host> hst = host::find_host(obj.host_name());
  if (!hst)
    return;

  // add the comment.
  auto com{std::make_shared<engine::comment>(
      engine::comment::host,
      static_cast<engine::comment::e_type>(obj.entry_type()), hst->host_id(), 0,
      obj.entry_time(), obj.author(), obj.comment_data(), obj.persistent(),
      static_cast<engine::comment::src>(obj.source()), obj.expires(),
      obj.expire_time(), obj.comment_id())};

  engine::comment::comments.insert({com->get_comment_id(), com});

  // acknowledgement comments get deleted if they're not persistent
  // and the original problem is no longer acknowledged.
  if (obj.entry_type() == com::centreon::engine::comment::acknowledgment) {
    if (!hst->problem_has_been_acknowledged() && !obj.persistent())
      engine::comment::delete_comment(obj.comment_id());
  }
  // non-persistent comments don't last past restarts UNLESS
  // they're acks (see above).
  else if (!obj.persistent())
    engine::comment::delete_comment(obj.comment_id());
}

/**
 *  Add service comment.
 *
 *  @param[in] obj The comment to add into the service.
 */
void applier::comment::_add_service_comment(
    retention::comment const& obj) noexcept {
  std::shared_ptr<service> svc =
      service::find_service(obj.host_name(), obj.service_description());
  if (!svc)
    return;

  // add the comment.
  auto com{std::make_shared<engine::comment>(
      engine::comment::service,
      static_cast<engine::comment::e_type>(obj.entry_type()), svc->host_id(),
      svc->service_id(), obj.entry_time(), obj.author(), obj.comment_data(),
      obj.persistent(), static_cast<engine::comment::src>(obj.source()),
      obj.expires(), obj.expire_time(), obj.comment_id())};

  engine::comment::comments.insert({com->get_comment_id(), com});

  // acknowledgement comments get deleted if they're not persistent
  // and the original problem is no longer acknowledged.
  if (obj.entry_type() == com::centreon::engine::comment::acknowledgment) {
    if (!svc->problem_has_been_acknowledged() && !obj.persistent())
      engine::comment::delete_comment(obj.comment_id());
  }
  // non-persistent comments don't last past restarts UNLESS
  // they're acks (see above).
  else if (!obj.persistent())
    engine::comment::delete_comment(obj.comment_id());
}
