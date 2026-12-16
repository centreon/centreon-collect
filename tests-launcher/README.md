# tests-launcher

A graphical launcher for the Robot tests of centreon-collect. You check the `.robot` files to play in a tree, press **Start**, and each file runs in its own throwaway podman container, several at a time. The status of each file updates live, and a double-click opens its report.

## What it does

When you press **Start**, `launcher.py`:

1. Optionally compiles `build/` on the host (**Compile before running**), with `cmake --build build --parallel <jobs>`. The containers compile nothing: they only install what `build/` already holds.
2. Builds the podman image `localhost/centreon-collect-tests:latest` the first time (`scripts/build-image.sh`, a few minutes). The image is Debian 13 (trixie) with the system packages of `create-dev-container.sh`, the Centreon service users and an empty MariaDB data directory. It holds no Centreon binary, no database content and no Python venv, so it never goes stale when the code changes.
3. Pulls `docker.io/library/mysql:8.4` when MySQL is chosen instead of MariaDB.
4. Runs `tests/init-proto.sh` in a container of the image when the Python modules it generates are missing (a new worktree) or older than `bbdo/*.proto`, `broker.proto`, `engine.proto` or `process_stat.proto`. It runs once, before the test containers, which all import these modules. Its output goes to `init-proto.log` in the results directory.
5. Plays each checked file with `scripts/run-robot.sh`, in at most **Parallel containers** containers at a time. For each file, the script:
   - starts a container from the image, with the repository mounted on `/work` (and its host path linked to it, so host paths resolve unchanged);
   - starts MariaDB inside the container, or a `mysql:8.4` container next to it in a pod;
   - creates the `centreon` and `centreon_storage` databases from `resources/*.sql`;
   - runs `cmake --install build` inside the container;
   - runs `robot -e unstable` on the file with the venv `tests/robotframework`, with a `-t <test>` for each checked test when only some tests of the file are checked, and a listener (`scripts/progress_listener.py`) that writes the current test to `progress.json`;
   - removes the container, whatever the result.

Each file therefore gets a fresh system and a fresh database: files cannot disturb each other, and nothing is left behind on the host but the results.

Results go to `tests-launcher/results/<date>-<mariadb|mysql>/<robot file>/`: `output.xml`, `log.html`, `report.html`, `console.log` (the output of `run-robot.sh`) and `progress.json`. The logs of a failed test are saved by the suite itself, as usual, under `tests/failed/<test>/`.

### The window

- The tree lists every `.robot` file of `tests/`, and each file opens on one line per test case, read in its `*** Test Cases ***` section. Files whose tests are all tagged `unstable` (in the file or in the `__init__.robot` of a parent directory) are not shown, nor the tests tagged `unstable` in their `[Tags]`: CI skips them. A `mysql` label marks the files that CI also plays on MySQL (a `<file>.robot.mysql` marker next to them).
- A test multiplied by `Examples:` is one line, under its name with variables (`Start_Stop_Broker_Engine_${id}`): it is played with all its examples, and its line sums up their results.
- The filter field above the tree takes a regular expression, searched in the path of each file relative to `tests/` (`rrd`, `.*rrd.*`, `^bam/`…) and in the test names (`DTOVL`). A file whose path matches is shown with all its tests; a file shown for some of its tests is opened on them only. An invalid expression is outlined in red and leaves the tree as it was; Escape clears the field.
- A directory or a file is checked when all its tests are, and half-checked when only some of them are, whether the filter shows them or not. Checking it only checks its visible tests, or unchecks them when they are all checked already. **Start** only plays the checked tests that are visible: a test checked before changing the filter is not played if the filter hides it. A file whose tests are all checked and visible is played whole, otherwise with its checked tests only.
- **MariaDB (otherwise MySQL)**: the database the files run against.
- **Compile before running** and **jobs**: compile `build/` first. `0` jobs lets ninja or make choose; with gcc the default is bounded by the available memory.
- **Parallel containers**: how many files run at the same time. The default assumes about 4 cores and 2 GB of memory per container.
- **Start** / **Stop**: Stop cancels the files not started yet and stops the running containers.
- Each file shows its state: `running 3/11 — <test>`, `11 passed`, `2 failed / 11`, or an error (environment setup failed, robot crashed…). Each played test shows `running`, then, as soon as it ends, `PASS`, `skipped` or the first line of its failure message (from `progress.json`, confirmed by `output.xml` when the file ends). A double-click on a file or a test opens `log.html`, or `console.log` when robot produced no report.
- The bottom line sums up the run and gives its results directory.

## Requirements

- Linux on x86_64, with **podman** (rootless is fine). The containers run `--privileged`.
- A **build tree in `build/`** at the root of the repository (or of the worktree), configured with the `/usr` prefix that the Robot tests expect:

  ```bash
  cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib/x86_64-linux-gnu \
        -DVCPKG_OVERLAY_TRIPLETS=custom-triplets -DVCPKG_TARGET_TRIPLET=x64-linux \
        -DVCPKG_OVERLAY_PORTS=overlays -DWITH_TESTING=On -S .
  ```

  `run-robot.sh` refuses any other prefix. The binaries are installed into a Debian 13 container, so they must run there: build them on Debian 13, or in the dev container of `create-dev-container.sh`. A build made on another distribution may link against libraries Debian 13 does not have.
- A worktree must live **inside the main repository directory** (for example `centreon-collect/chk`): only the main repository is mounted in the container, and the worktree is reached through it.
- The **Robot venv** `tests/robotframework`, with the generated protobuf modules (see [Robot venv](#robot-venv)). A worktree without its own venv uses the one of the main repository.
- For the window: **Python 3**, **GTK 4** and its Python bindings (**PyGObject**, **pycairo**). GTK 4.10 or later is needed to open a report with a double-click (`Gtk.FileLauncher`); everything else works with any GTK 4.

## Installation

Install podman and the GTK 4 bindings with the package manager (recommended), or the bindings with pip/uv in a venv.

### Debian 12/13, Ubuntu 24.04 and later

```bash
sudo apt install podman python3 python3-gi python3-gi-cairo gir1.2-gtk-4.0
```

Debian 12 ships GTK 4.8: the double-click on a result does nothing there. Ubuntu 22.04 (GTK 4.6) has the same limit.

### AlmaLinux 9 and later (and other EL 9 derivatives)

```bash
sudo dnf install podman python3 python3-gobject gtk4
```

AlmaLinux 9 ships GTK 4.6: the double-click on a result does nothing there; open `log.html` from the results directory instead.

### With uv or pip

Only the Python bindings come from PyPI: GTK 4 itself and the headers needed to build PyGObject and pycairo still come from the distribution.

Packages to build the bindings:

```bash
# Debian, Ubuntu
sudo apt install podman gir1.2-gtk-4.0 libgirepository-2.0-dev libcairo2-dev pkg-config python3-dev gcc
# AlmaLinux 9 (gobject-introspection 1.x: see below)
sudo dnf install podman gtk4 gobject-introspection-devel cairo-gobject-devel cairo-devel pkg-config python3-devel gcc
```

Then, from `tests-launcher/`:

```bash
# uv
uv venv .venv
uv pip install --python .venv -r requirements.txt
# or pip
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

Recent PyGObject (3.52 and later) needs `girepository-2.0`, which comes with GLib 2.80 (Debian 13, Ubuntu 24.04). On AlmaLinux 9 (GLib 2.68), use an older one instead:

```bash
uv pip install --python .venv pycairo 'PyGObject<3.51'
```

Run the launcher with that interpreter: `.venv/bin/python launcher.py`.

## Robot venv

The tests run inside the container with the venv `tests/robotframework` of the repository, so this venv must work on Debian 13: its interpreter is `/usr/bin/python3` (Python 3.13). On a Debian 13 host, create it as described in `tests/README.md`:

```bash
cd tests
uv venv --python=/usr/bin/python3 robotframework
source robotframework/bin/activate
uv pip install -U -r requirements.txt
./init-proto.sh
```

On another distribution, create it from the launcher image instead, so that it uses the Python of the container. Build the image once if needed:

```bash
tests-launcher/scripts/build-image.sh
REPO=$(git rev-parse --path-format=absolute --git-common-dir | sed 's#/\.git/*$##')
podman run --rm -v "$REPO:/work" -w /work/tests localhost/centreon-collect-tests:latest bash -c '
  python3 -m venv robotframework &&
  robotframework/bin/pip install -U -r requirements.txt &&
  . robotframework/bin/activate && ./init-proto.sh'
```

The launcher runs `./init-proto.sh` again when a `.proto` file changes; run it yourself only to use the venv outside the launcher.

## Running

```bash
cd tests-launcher
./launcher.py                  # system packages
.venv/bin/python launcher.py   # uv/pip installation
```

Check files or directories, choose the options, press **Start**.

`scripts/run-robot.sh` can also be used alone, without the window:

```bash
tests-launcher/scripts/run-robot.sh mariadb broker-engine/bbdo-protobuf.robot \
    "$PWD/tests-launcher/results/manual/bbdo-protobuf" my-container
```

Its arguments are the database (`mariadb` or `mysql`), the file relative to `tests/`, an absolute output directory inside the repository and a container name. Its exit code is the number of failed tests, or 250 and above when the environment could not be set up. The image must exist (`scripts/build-image.sh`).

## Troubleshooting

- **`build has CMAKE_INSTALL_PREFIX=…, the tests need /usr`**: configure `build/` with the prefix given in [Requirements](#requirements).
- **Every test fails at start-up, or `cmake --install failed`**: the binaries of `build/` do not run on Debian 13, or `build/` is not compiled. See `console.log` of the file.
- **`error: environment setup failed`**: the database did not start or the image is missing. `console.log` says which.
- **`podman commit` runs out of space while building the image**: `build-image.sh` assembles it in `~/.local/share/containers/tmp`; set `TMPDIR_BUILD` to a directory with more room.
- **Image out of date** (new system package in `create-dev-container.sh`): `podman rmi localhost/centreon-collect-tests:latest`; the launcher builds it again at the next Start.
