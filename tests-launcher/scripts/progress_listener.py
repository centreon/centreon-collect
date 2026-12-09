#
# Copyright 2026 Centreon
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# For more information : contact@centreon.com
#

"""Robot Framework listener writing the progress of a run to a JSON file.

    robot --listener progress_listener.py:<path/to/progress.json> ...

The file is rewritten at the start and at the end of each test, so that
launcher.py can show which test is running while the container plays a robot
file. It holds the number of the current test, the total, the name of the
current test, the counts of finished tests by status and the result of each
finished test (name, status, first line of its message).
"""

import json
import os


class progress_listener:
    ROBOT_LISTENER_API_VERSION = 3

    def __init__(self, path):
        self.path = path
        self.total = None
        self.index = 0
        self.counts = {"PASS": 0, "FAIL": 0, "SKIP": 0}
        self.results = []

    def start_test(self, data, result):
        # Counted at the first test rather than at the start of the suite: the
        # Examples library generates its tests when the suite starts.
        if self.total is None:
            self.total = len(data.parent.tests)
        self.index += 1
        self._write(data.name, True)

    def end_test(self, data, result):
        if result.status in self.counts:
            self.counts[result.status] += 1
        message = (result.message or "").splitlines()
        self.results.append([result.name, result.status,
                             message[0][:200] if message else ""])
        self._write(data.name, False)

    def _write(self, name, running):
        state = {
            "index": self.index,
            "total": self.total,
            "name": name,
            "running": running,
            "passed": self.counts["PASS"],
            "failed": self.counts["FAIL"],
            "skipped": self.counts["SKIP"],
            "results": self.results,
        }
        # Written aside then renamed: the reader never sees a half-written file.
        tmp = f"{self.path}.tmp"
        try:
            with open(tmp, "w") as f:
                json.dump(state, f)
            os.replace(tmp, self.path)
        except OSError:
            # The progress is a convenience: never fail the run for it.
            pass
