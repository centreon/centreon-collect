#!/usr/bin/python3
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
"""Read the figures of the BAM startup benchmark: the duration of each step of
the BAM configuration load, from the log of cbd, and the memory of cbd."""

import datetime
import statistics

# The lines that bam::configuration::reader_v2::read() logs at info, in order.
# A step lasts until the next line.
BAM_LOAD_STEPS = (
    ("dimensions_ms", "loading dimensions."),
    ("bas_ms", "loading BAs."),
    ("kpis_ms", "loading KPIs."),
    ("boolexps_ms", "loading boolean expressions."),
    ("mapping_ms", "loading mapping hosts <-> services."),
    (None, "bam configuration loaded."),
)


def ctn_bench_bam_load_timings(log_path: str) -> dict:
    """Read how long each step of the BAM configuration load took.

    Only the last complete load of the log is returned.

    Args:
        log_path (str): the central broker log file.

    Returns:
        A dict of the step names to milliseconds, plus "total_ms". It is empty
        when the log has no complete load: the bam logger is not at info, or
        cbd did not load its BAM configuration.
    """
    stamps = []
    last = []
    with open(log_path, "r", errors="replace") as f:
        for line in f:
            if BAM_LOAD_STEPS[0][1] in line:
                stamps = []
            if (len(stamps) < len(BAM_LOAD_STEPS)
                    and BAM_LOAD_STEPS[len(stamps)][1] in line):
                stamps.append(datetime.datetime.fromisoformat(
                    line[1:line.index("]")]))
                if len(stamps) == len(BAM_LOAD_STEPS):
                    last = stamps
    if not last:
        return {}

    timings = {}
    for i, (name, _) in enumerate(BAM_LOAD_STEPS[:-1]):
        timings[name] = round((last[i + 1] - last[i]).total_seconds() * 1000)
    timings["total_ms"] = round((last[-1] - last[0]).total_seconds() * 1000)
    return timings


def ctn_bench_process_memory(pid: int) -> dict:
    """Read the memory of a running process.

    Args:
        pid (int): the process id.

    Returns:
        A dict with "peak_mb", the highest resident memory since the process
        started, and "rss_mb", the current one.
    """
    with open(f"/proc/{pid}/status", "r") as f:
        status = dict(line.split(":", 1) for line in f if ":" in line)
    return {"peak_mb": round(int(status["VmHWM"].split()[0]) / 1024, 1),
            "rss_mb": round(int(status["VmRSS"].split()[0]) / 1024, 1)}


def ctn_bench_medians(measures: list) -> dict:
    """Give the median of each figure over several measures.

    Args:
        measures (list): dicts that all have the same keys.

    Returns:
        A dict with these keys, and the medians as values.
    """
    return {key: statistics.median(m[key] for m in measures)
            for key in measures[0]}
