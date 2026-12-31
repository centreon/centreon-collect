# Collect benchmarks

A benchmark gives figures, it does not check anything. It is not run by the CI: its file name contains `unstable`.

## `bam-startup-unstable.robot`: loading a BAM configuration

It measures how long cbd takes to load its BAM configuration at startup, step by step, and the memory it uses. The durations come from the lines that `reader_v2::read()` logs at `info`.

**It empties the configuration tables of the `centreon` database (`host`, `service`, `mod_bam`...) before filling them: never run it on a database you want to keep.**

It needs the same setup as the robot tests (see `tests/README.md`). From `tests/`:

```bash
export GRPC_ENABLE_FORK_SUPPORT=0
robot benchmarks/bam-startup-unstable.robot                       # 10,000 services
robot -v nb_hosts:10000 benchmarks/bam-startup-unstable.robot     # 200,000 services
```

| Variable | Default | Meaning |
|---|---|---|
| `nb_hosts` | 500 | hosts |
| `svc_by_host` | 20 | services of each host |
| `nb_ba` | 100 | BAs |
| `kpi_per_ba` | 5 | service KPIs of each BA |
| `boolexp_per_ba` | 1 | boolean expressions of each BA, each one naming two services |
| `nb_meta` | 100 | meta-service KPIs, spread over the BAs |
| `nb_starts` | 5 | measured starts of cbd, after a first one that is not counted |

The figures of each start and their medians are displayed in the console:

| Figure | Meaning |
|---|---|
| `dimensions_ms`, `bas_ms`, `kpis_ms`, `boolexps_ms` | loading of the BAM tables: they follow the number of BAs |
| `mapping_ms` | loading of the services used by BAM: it should not follow the number of services of the platform |
| `total_ms` | the whole load |
| `peak_mb`, `rss_mb` | highest and current resident memory of cbd once the configuration is loaded |

To compare two versions, run both on the same machine, with the same database and the same build type.
