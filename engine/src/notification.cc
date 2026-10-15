/**
 * Copyright 2019-2024 Centreon (https://www.centreon.com/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 *
 */
#include "com/centreon/engine/notification.hh"

#include <absl/strings/str_join.h>

#include "com/centreon/engine/broker.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/logging/logger.hh"
#include "engine/macros/macro_context.hh"
#include "engine/macros/process.hh"
#include "com/centreon/engine/neberrors.hh"
#include "com/centreon/engine/notifier.hh"
#include "com/centreon/engine/service.hh"

using namespace com::centreon::engine;
using namespace com::centreon::engine::logging;

notification::notification(notifier* parent,
                           notifier::reason_type type,
                           std::string const& author,
                           std::string const& message,
                           uint32_t options,
                           uint64_t notification_id,
                           uint32_t notification_number,
                           uint32_t notification_interval,
                           bool escalated,
                           const std::set<std::string>& notified_contacts)
    : _parent{parent},
      _type{type},
      _author{author},
      _message{message},
      _options{options},
      _id{notification_id},
      _number{notification_number},
      _escalated{escalated},
      _interval{notification_interval},
      _notified_contact{notified_contacts} {}

/**
 * @brief Execute the notification, that is to say, for each contact to
 * notify, the notification is sent to him.
 *
 * @param to_notify the set of contact to notify.
 *
 * @return OK on success, ERROR otherwise.
 */
int notification::execute(
    const std::unordered_set<std::shared_ptr<contact>>& to_notify) {
  uint32_t contacts_notified{0};

  struct timeval start_time;
  gettimeofday(&start_time, nullptr);

  macro_context local_macros;
  macro_context* mac(&local_macros);

  /* The macros are about the resource; a service also brings its host. */
  if (_parent->get_notifier_type() == notifier::host_notification)
    mac->set_host(static_cast<host*>(_parent));
  else {
    service* svc = static_cast<service*>(_parent);
    mac->set_host(svc->get_host_ptr().get());
    mac->set_service(svc);
  }

  contact* author{nullptr};
  contact_map::const_iterator it{contact::contacts.find(_author)};
  if (it != contact::contacts.end())
    author = it->second.get();
  else {
    for (contact_map::const_iterator cit{contact::contacts.begin()},
         cend{contact::contacts.end()};
         cit != cend; ++cit) {
      if (cit->second->get_alias() == _author) {
        author = cit->second.get();
        break;
      }
    }
  }

  notification_values& values = mac->notification.emplace();
  values.type = _type;
  values.number = _number;
  values.is_escalated = _escalated;
  /* Every notification command knows all the recipients. */
  values.recipients = absl::StrJoin(
      to_notify, ",", [](std::string* out, const std::shared_ptr<contact>& c) {
        out->append(c->get_name());
      });
  values.author = _author;
  values.comment = _message;
  if (author) {
    values.author_name = author->get_name();
    values.author_alias = author->get_alias();
  }

  for (const std::shared_ptr<contact>& ctc_ptr : to_notify) {
    /* get the contact */
    auto ctc = ctc_ptr.get();

    /* grab the macro variables for this contact, the summary macros are
     * computed again for each of them */
    mac->set_contact(ctc);

    /* notify this contact */
    if (_parent->notify_contact(mac, ctc, _type, _author.c_str(),
                                _message.c_str(), _options, _escalated) == OK) {
      /* keep track of how many contacts were notified */
      contacts_notified++;
      _notified_contact.insert(ctc->get_name());
    }
  }

  engine_logger(dbg_notifications, basic)
      << contacts_notified << " contacts were notified.";
  notifications_logger->trace("{} contacts were notified.", contacts_notified);
  return OK;
}

notifier::reason_type notification::get_reason() const {
  return _type;
}

uint32_t notification::get_notification_interval() const {
  return _interval;
}

/**
 * @brief Return a boolean telling if this notification has been sent to the
 * given user.
 *
 * @param user The name of the user.
 *
 * @return a boolean.
 */
bool notification::sent_to(const std::string& user) const {
  return std::find(_notified_contact.begin(), _notified_contact.end(), user) !=
         _notified_contact.end();
}

/**
 * @brief insert contacts notified.
 *
 * @param contact_notified The names of users notified.
 */

void notification::add_contacts(const std::set<std::string>& contact_notified) {
  _notified_contact.insert(contact_notified.begin(), contact_notified.end());
}

/**
 * @brief Return a list of contact notified
 *
 * @return contacts_notified.
 */
const std::set<std::string>& notification::get_contacts() const {
  return _notified_contact;
}

namespace com::centreon::engine {
/**
 *  operator<< to dump a notification in a stream
 *
 * @param os The output stream
 * @param obj The notification to dump.
 *
 * @return The output stream
 */
std::ostream& operator<<(std::ostream& os, notification const& obj) {
  os << "type: " << obj._type << ", author: " << obj._author
     << ", options: " << obj._options << ", escalated: " << obj._escalated
     << ", id: " << obj._id << ", number: " << obj._number
     << ", interval: " << obj._interval << ", contacts: ";

  for (auto& c : obj._notified_contact)
    os << c << ",";
  os << "\n";
  return os;
}
}  // namespace com::centreon::engine
