# Sim Benchmark Toolkit

This folder contains simulation-only benchmarking utilities and must stay
outside `pipeline/` so it is not carried into the car submodule.

## Scripts

- `capture_benchmark_bag.py` — records simulator-only topics plus a manifest.
- `run_sim_bag_benchmark.py` — runs every ground-truth benchmark (perception and SLAM) on one simulator bag as one session; `--only` / `--skip` pick benchmarks. See [Simulator bag benchmarks in one command](#simulator-bag-benchmarks-in-one-command).
- `run_provenance.py` — records which code produced each run (`provenance.json` + diffs). See [Which code produced a run](#which-code-produced-a-run).
- `pipeline_overrides.py` — applies pipeline parameter overrides (`--pipeline-overrides`) and records the values in effect. See [Running from a spec](#running-from-a-spec-run_specpy).
- `run_spec.py` — runs a run spec (which benchmarks, settings, overrides) on this checkout; `launch/` holds the manifest reader, the spec format and the runner. See [Running from a spec](#running-from-a-spec-run_specpy).
- `specs/` — preset run specs for `run_spec.py`.
- `run_mission_benchmark.py` — the pipeline drives the missions in the simulator, scored by the referee; defaults in `missions.yaml`. See [Mission benchmarks](#mission-benchmarks).
- `run_perception_benchmark.py` — offline perception replay + sim GT comparison (latched `/testing_only/track` layout + odom at LiDAR stamp, FOV-gated matching). Also scores the perception stressors from `docs/ENVIRONMENT_ROADMAP.md`: big-orange classification, an offline replay of the control node's stop latch, and per-scan structure; `--reference <run>` reports deltas against a baseline run. Clouds are decoded with `cone_detection_node`'s own reader, so real-car `/lidar_points` bags (`--lidar-topic /lidar_points`) decode as they do on the car.
- `perception_metrics.py` / `perception_report.py` — matching, error stats, detailed HTML (BEV plots, histograms).
- `perception_sanity.py` — records what each cone-detection stage did to one scan (ground removal, DBSCAN clusters with each cluster's gate verdict, cone fits with both templates). `run_perception_benchmark.py` writes it as `perception_sanity.json` for the first scan (`--sanity-scan N` for another, `-1` for none), and the `perception-sanity` report draws it.
- `perception_cones.json` — written by `run_perception_benchmark.py` when the bag has ground truth: every true cone in view of every scan, detected or not. The `cones-gained-lost` report reads it.
- `timing_metrics.py` — the time per stage and from LiDAR scan to steering command, from a mission run's recording (and, from the scan's arrival at the pipeline, `latency_probe.py`): `timing.json` in the run's folder, `latency/*` in its `results.json`. The bag benchmarks write a `timing.json` with the stage they run. The `timing` report reads it.
- `slam_drift.py` — SLAM's error against the true path, its map against the true cones, and the odometry's drift, speed error and slip, from a mission run's recording or the SLAM bag benchmark: `map_drift.json` in the run's folder, `slam/*@driving*` and `odom/*` in a mission run's `results.json`, `drift` in a bag's (there SLAM's position error is `slam/pos_err_*@scans_m`, at each scan, and `slam/pos_err_aligned_mean@scans_m` is the same once SLAM's whole path is shifted and turned onto the true one: use it to judge noise on the cones, because the plain error is mostly where the map was put). The `map-drift` report reads it. The bag benchmark compiles the pipeline's own odometry filter each time; when that fails (`odometry_backend: python`) the odometry says "not measured".
- `driving_metrics.py` — the car and the planned path against the track's centre line, the car against its planned path, speed against the target, steering and sideways acceleration, from a mission run's recording: `driving.json` in the run's folder, `planning/*` and `control/*` in its `results.json`. Where the car stops after the finish isn't measured: the run ends at the line. The `driving` report reads it.
- `run_reports.py` — makes the reports of finished runs (charts and numbers to look at, listed in `bench.yaml`). See [Reports](#reports).
- `reports/` — the report scripts and the format they write (`format.py`).
- `perception_sanity_plots.py` — the same capture as a standalone HTML page, for any bag including real ones: `python tools/sim_benchmark/perception_sanity_plots.py --bag <sim_bag> --bag <real_bag>`
- `run_slam_benchmark.py` — offline SLAM replay vs sim GT (gated track cones, pose error vs `/testing_only/odom`).
- `run_onboard_replay.py` — live pipeline replay of an **onboard** bag (no sim GT) + HTML report of pipeline outputs.
- `slam_metrics.py` / `slam_report.py` — GT cone injection, trajectory and error plots.
- `control_benchmark_node.py` — online GT control error harness.
- `../track_driver.py` — GT pure-pursuit driver (uses `pipeline/control` Pure Pursuit).
- `generate_report.py` — aggregates JSON/CSV outputs, optional HTML report.

## Reports

A report turns a finished run into charts and a few numbers. The benchweb's runner makes them at the
end of every benchmark job and shows them on the job's page and in comparisons. The same command
makes them here:

```bash
python3 tools/sim_benchmark/run_reports.py tools/sim_benchmark/results/sim_bag/<run>
python3 tools/sim_benchmark/run_reports.py <run A> <run B> --out compared    # side by side
python3 tools/sim_benchmark/run_reports.py <yours> --compare <other> --out compared  # both in one chart
python3 tools/sim_benchmark/run_reports.py bundle.tar.gz --out from-a-job    # a benchweb bundle
python3 tools/sim_benchmark/run_reports.py --list
```

Then open `reports/index.html` in the run's folder. With the `plotly` Python package installed the
chart library is written into the page and it opens with no internet; without it the page loads it
from Plotly's CDN. It runs with the PC's own Python and PyYAML: no Docker, no ROS.

A queued run also has a page of its own, laps, maps, main numbers and reports in one file:
`python3 tools/sim_benchmark/run_page.py <queue id>` writes `results/.bench/queue/<id>/results.html`.
The sim's *Results* page does the same on *Open results*.

To add one:

1. Write a script that takes one or more run folders and `--out <dir>`, and writes `report.json` and
   its figures there. `reports/format.py` describes the format and has a `Report` class that writes
   it; `reports/perception_sanity.py` is an example. Use only the standard library, and colour names
   (`$s1`, `$fg`, ...) rather than colours, so it follows light and dark. Make the title the finding.
2. Add it to `reports:` in `bench.yaml` (and take it out of `page_reports:`): its title, the benchmarks that produce it, and `input`, the
   file that says a run has what it needs. A script in the pipeline's repository works too
   (`script: pipeline/...`). With `compares: true` the script also gets `--other <run folder>...`, the
   runs of the side it is compared with, and picks its match; without one it reports the one run.
3. Refresh the benchweb's copy of the list (`deploy/benchweb/update-schema.sh` in IFS-DV-BENCHWEB), for
   its Reports page.

A report that fails is named in `reports.json` and in the job's log; it never fails the job.

## Typical flow

1. Launch normal sim stack (`sim_pipeline.launch.py`) and simulator.
2. Record a reproducible bag (includes sim GT track for perception eval):
   - `python tools/sim_benchmark/capture_benchmark_bag.py --duration-s 90`
   - Pipeline must be running for `/testing_only/track`; `/odom` is optional (rebuilt offline from IMU/RPM)
3. Run offline module benchmarks (auto re-exec in `ifssim-dv_pipeline_stack` when host has no ROS).
   From the **repo root** (no `cd`):

   ```bash
   python run_perception_benchmark.py results/capture/<bag_name> --profile --profile-frames 80 --bev-samples 8
   ```

   Or from `tools/sim_benchmark/`:

   - `python run_perception_benchmark.py results/capture/<bag_name>`
   - `python tools/sim_benchmark/run_slam_benchmark.py <bag_path>` → `results/slam/<strategy>_<ts>/report.html`
     (needs `/testing_only/track`, `/odom`, `/imu`; see capture notes below)
   - Onboard / car bags (no `/testing_only/*`):
     `python tools/sim_benchmark/run_onboard_replay.py results/capture/<bag_name>`
     Plays `/imu` `/lidar_points` `/motor_rpm` `/steering_angle` into the live
     autonomy nodes. Add `--report` to record pipeline outputs and write
     `results/onboard/<mission>_<ts>/report.html` (detection counts, odom/SLAM
     trajectories, map, autonomy vs pilot steering). Without `--report` there
     is no second bag. There is no precision/recall — there is no GT.
     `--duration-s 30` clips a long bag; `--rate 1.0` keeps control timing.

     Add `--latency` to time every scan from its arrival at the pipeline to the first command
     that uses it (`latency.json`, `latency_probe.py`): the worst, how many went over 50 ms and over
     100 ms (`--limits-ms` for others), scans that never got a command included, the time of each stage,
     and the wait for control's 40 Hz timer, which is part of the total. It is for information:
     nothing passes or fails. The first replay into a results folder also compiles the planner's code
     while driving (`replay.compiled_before: false`), so don't judge the times of that one. It is not
     the car's whole reaction time: the LiDAR's sweep, the CAN bus and the actuators are outside it.
     `--pipeline-overrides` changes the detector's and SLAM's parameters, as in the other benchmarks.

     To watch in Lichtblick / Foxglove while it plays:

     ```bash
     python tools/sim_benchmark/run_onboard_replay.py results/capture/<bag_name> --live
     ```

     The replay container publishes `foxglove_bridge` on **ws://localhost:8766**
     (8766 so it does not collide with the sim stack on 8765). Open
     http://localhost:8080 → Open connection → Foxglove WebSocket → that URL.
     Layout `lichtblick/onboard_live.json` (Perception / Filter / Map / Path /
     Control / Odom / IMU / Mission / Performance tabs). Perception BEV shows
     `/lidar_points/above_ground` (RANSAC outliers, what clustering sees);
     perspective shows `/lidar_points/ground` (full rotated crop, including
     ground inliers). Both share the `base_link` plane with `/Conos_raw`.
     Diagnostic clouds/Float32s are subscription-gated so unused viz does not
     burn rotate/pack/bridge CPU.
     The bag starts as soon as Lichtblick connects (or after `--live-wait-s`,
     default 20 s, if nobody connects). `--loop` repeats until Ctrl-C.
   - Bag and results paths must live under `tools/sim_benchmark/`. Use `--no-docker` inside a sourced ROS shell to run locally.

   **Perception GT alignment.** GT odom is looked up at the LiDAR `header.stamp`, which is
   now the **absolute UE sim capture time** of the scan (bridge Option 2 — the plugin tags
   each scan with `SimCaptureNs`). That stamp is immune to GPU readback / DDS buffering /
   chunk-reassembly latency, so GT lines up with the cloud by construction — no manual
   offset. (Previously the LiDAR cloud was ~300 ms stale and *drifting*, which needed a
   per-run `--gt-scan-center-frac` + `--max-frames 500` workaround; both are gone. The
   `diagnose_perception_timing.py` sweep stays — run it on a fresh bag to confirm the best
   offset sits near 0.) Canonical run with profiling:

   ```bash
   python run_perception_benchmark.py results/capture/<bag_name> \
     --profile --profile-frames 80 --bev-samples 8
   ```
4. Run online control benchmark (CSV centerline or topic source):
   - `python tools/sim_benchmark/control_benchmark_node.py --centerline-csv <track.csv>`
   - Mission Control (Docker): results land in `tools/sim_benchmark/results/` via
     `IFSSIM_BENCHMARK_RESULTS_ROOT=/benchmark_results` (writable mount; `/ifssim_tools` is read-only).
5. Open `results/perception/<run>/report.html` in a browser. Each perception run includes:
   - **Detection vs sim GT**: precision, recall, position error (mean/median/p95)
   - **BEV plots**: GT (blue) vs prediction (red), match lines, ego marker (sample frames)
   - **Histograms / time series**: error distribution, recall and error over time
   - **Performance**: latency and cone counts per frame
   - **Perception stress**:
     - big-orange precision/recall, false big oranges per frame, and frames with two or more of them (one such frame can stop the car);
     - the replayed stop latch: whether it fired, where, and whether that was at a real gate. It mirrors `control_node._on_orange`: two or more big oranges after `stop_latch_min_travel` (read from `params.yaml`), gated on `/slam/final_lap` when the bag has it;
     - scan structure: clusters per scan, ground fraction and above-ground points inside the detector's 25 m crop;
     - with `--reference`, a delta table against the reference run.
   - **Pipeline profile** (optional): stage table, stacked bar chart, `profile.json` /
     `profile_stages.csv` via
     `python tools/sim_benchmark/run_perception_benchmark.py <bag> --profile --profile-frames 80`
     (add `--ransac-ablation` for RANSAC subsample A/B). Older `report.html` files
     without a profile section can be refreshed:
     `python tools/sim_benchmark/generate_report.py`

   Bags recorded before `/testing_only/track` was added only get latency charts; re-capture to enable GT plots.

## Real car bags

Update the runner's agent to 0.1.18 or newer before putting a bag on a benchweb runner: an older one deletes
the `car_bags` folder when it cleans its checkout.

A bag recorded on the car goes in `results/car_bags/<name>/`, apart from the simulator's `results/capture/`:
the `.mcap` named `<name>_0.mcap` and its `metadata.yaml`. Without one, make it in any ROS 2 shell with
`ros2 bag reindex -s mcap results/car_bags/<name>` (it needs that file name). The `car_bag` benchmark
(`run_sim_bag_benchmark.py <bag> --car`, check `car-bag`) runs perception alone on it. There is no ground truth,
so it reports cones per scan and time per scan and stage, never recall or precision. It holds every LiDAR scan
in memory (about 8 GB for a 200 s bag of the Hesai).

```bash
python3 tools/sim_benchmark/run_sim_bag_benchmark.py results/car_bags/<name> --car --profile
```

The `car_timing` benchmark (check `timing`, `--car --only timing`) replays the bag through the whole pipeline
instead and times each scan from its arrival to the steering command, against 50 ms. It plays the first 75 s
untimed first, to compile the planner's code, and takes about 6 minutes for a 200 s bag. It fails, "not checked
end to end", when a node dies or control stops during the replay. The time is for information: it passes or
fails nothing, and it isn't checked on the car's computer.

## Simulator bag benchmarks in one command

`run_sim_bag_benchmark.py` runs the perception and SLAM benchmarks on one simulator
bag and keeps both results together as one session:

```bash
python tools/sim_benchmark/run_sim_bag_benchmark.py results/capture/<bag>            # everything
python tools/sim_benchmark/run_sim_bag_benchmark.py <bag> --only perception --profile
python tools/sim_benchmark/run_sim_bag_benchmark.py <bag> --skip perception --motion-model imu
python tools/sim_benchmark/run_sim_bag_benchmark.py <bag> --dry-run                   # print the commands
```

```text
results/sim_bag/<bag>_<ts>/
  session.json              which benchmarks ran, with which options, exit codes, durations
  provenance.json, *.diff   the code state (next section)
  perception/base_<ts>/     the perception benchmark's usual output, report.html included
  slam/trackdrive_<ts>/     the SLAM benchmark's usual output
```

- The ground-truth gating options (`--gt-range-m`, `--gt-hfov-deg`, `--gt-min-range-m`,
  `--gt-scan-period-ms`) go to both benchmarks, so they score against the same cones.
- Common options have their own flags (`--profile`, `--max-frames`, `--strategy`,
  `--motion-model`, `--resynth-odom`, `--cone-noise-m`). Anything else goes through `--perception-args "..."` or
  `--slam-args "..."`.
- A benchmark that fails does not stop the others (`--stop-on-error` to change that). The
  session is then marked `partial`.
- It refuses a bag with no `/testing_only/track` and `/testing_only/odom`: that is a bag from
  the car, which has no ground truth.
- When a tracking server is configured, the session is uploaded once, at the end (the two
  benchmarks do not upload on their own). `bench-view` shows it as one report under
  **Simulator bag benchmarks** ([IFS-DV-BENCHWEB](https://github.com/isc-fs/IFS-DV-BENCHWEB)).

## Which code produced a run

Every run folder made by `common.make_run_dir` gets a `provenance.json`: the IFSSIM and
`pipeline` commits and branches, whether either tree had uncommitted changes, the Docker image,
and the command. When there are uncommitted changes (untracked files included, up to 512 KB
each) they are saved next to it as `ifssim.diff` / `pipeline.diff`, so the run can be rebuilt
from its commit plus the diff.

- `label` is what people read: `a64350a` for a clean commit, `a64350a-dirty.3f2c1a9e` when
  something was uncommitted. The suffix is the `code_id`, a hash of both commits and both
  diffs, so the same code always gets the same id. Two runs with the same id are reruns; a
  fix, committed or not, gives a new id.
- The container has no `.git`, so `maybe_reexec_in_docker` records it on the host and hands it
  over through `IFSSIM_PROVENANCE_DIR` (a staging folder under `results/.provenance/`, removed
  after the run).
- Recording never fails a benchmark: what it cannot read is recorded as unknown, and any
  error is printed as a warning.
- Commits that no remote has (as of the last `git fetch`) are saved as
  `<repo>.unpushed.bundle`, and the run warns you to push them. `git fetch <bundle> HEAD`
  gets them back on any machine.
- The Docker image is recorded with its registry digest when it was pulled. A pulled image's
  digest is part of the `code_id`. A locally built image can't be matched across machines,
  so the run warns about it.
- `python tools/sim_benchmark/run_provenance.py` prints what a run started now would record.

## Mission benchmarks

`run_mission_benchmark.py` runs acceleration (on the real Montmeló straight, docs/worlds.md),
skidpad, autocross and trackdrive with the pipeline driving, scored by the sim's referee: per mission, each track, each repeat (seed). It drives each run
the way the Mission Control panel does (load the track, `resetScenario <seed>`, start the event,
follow the referee, stop), over Mission Control's HTTP API and the sim's RPC, so it needs no ROS.

**Which pipeline** (`--stack`): by default (`own`) the benchmark starts its own pipeline container,
`bench-dv-stack`, with a copy of this checkout's `pipeline/` mounted in and rebuilt at start-up
(`DV_REBUILD_ON_STARTUP`), so the runs use this checkout's pipeline commit, whatever the image was
built from. The image is `$IFSSIM_DV_IMAGE` (the launcher's worker sets it), else `--image`, else the
one `docker compose build` makes. The first start takes a few minutes (colcon build, Numba warm-up);
the container is removed at the end and its log kept as `results/mission/stack_*.log`.
The colcon build is kept between runs in two volumes per image (`bench_ws_<image id>_build` and
`_install`), so later starts only rebuild what changed; a new image gets new ones and the old ones
are removed. To force a clean build: `docker volume rm $(docker volume ls -q -f name=bench_ws_)`.
`--stack running` uses the `dv_pipeline_stack` already running instead (quick tries; the recorded
commit is then only this checkout's, which may not be what that container runs).

Only one pipeline may drive the sim: with `--stack own` the benchmark refuses while a compose
`dv_pipeline_stack` runs, or stops it for the benchmark and starts it again after with
`--replace-stack`. A queued local spec (the sim's Benchmarks page, Mission Control) does that by
default, as a runner's job does, unless it says `replace_stack: false`.

The benchmark's container reaches the sim as `host.docker.internal`, as compose's
`dv_pipeline_stack` does: on Docker Desktop for Windows, `127.0.0.1` in a host-network container is
Docker's Linux VM, not this computer. Before it stops or starts anything, the benchmark checks that
a container can reach the sim there.

**Where the pipeline runs** (`--pipeline-on`):

- `bench_pc` (default): on this computer. To try it on any computer, without the latte panda:
  start the sim and Mission Control, then
  ```bash
  python3 tools/sim_benchmark/run_mission_benchmark.py --missions acceleration
  python3 tools/sim_benchmark/run_mission_benchmark.py --missions trackdrive --laps 3 --repeats 3 --start-noise
  ```
- `latte_panda`: the benchmark's container runs only the sim bridge here, and the latte panda runs
  the autonomy against it (`ros2 launch bringup sim_pipeline.launch.py`). Give the commands that
  start and stop it there, e.g. over ssh: `--panda-start`, `--panda-stop`, and `--panda-sha` to
  record which commit it runs. Without them it refuses to start.

Each run is a folder under `results/mission/<mission>_<track>/<commit>/seed<k>/` (`manifest.json`
with the referee state, `results.json`, `laps.csv`, `events.csv` (a `dnf` row, and one `doo` row per cone hit: `key=value` detail, `t` in sim seconds), a coarse `telemetry.csv`), the
layout the tracker's simulator pages read.

Each run is also recorded: `bag/` in its folder has every topic the metrics of a driving check need (time per stage,
SLAM, odometry, planning, control and the sim's truth; `BAG_TOPICS` in `run_mission_benchmark.py`) and no point
clouds, about 7 MB for a 2-minute autocross lap. It stays on the computer that ran it, not in the job's bundle. `manifest.json`'s
`recording.topics` says how many messages each had: 0 means that pipeline commit doesn't publish it ("not measured",
never zero). `--no-record` turns it off.

Settings: `missions.yaml` (tracks, repeats, start pose
noise, laps, timeouts), changed per run with the flags or `--mission-overrides <file.json>`.

**Timeouts count sim time.** A run's `timeout_s` is measured on the sim's game clock (`getSimStatus`
`sim_time`), so a sim running slower than real time (an editor build at 15 fps runs at a quarter of
real time) still gets its full budget. Six times `timeout_s` of real time ends the run anyway, in
case the sim stalls. A sim build that doesn't report `sim_time` falls back to real time and the
log says so. `results.json` carries `race/run_sim_time_s` next to the real-time `race/run_time_s`,
and their ratio, `race/real_time_factor` (sim seconds per real second). Below 0.95,
`race/real_time_ok` is 0: the sim ran slower than real time, so the pipeline had more time per sim
second than on the car, and the run's timing results (lap times, latency) don't hold. Its driving
results (cones, path) still do.

**Slow motion** (`--speed-factor 0.25`, or 0.5, 0.1): the sim runs the pipeline's sessions at that
fraction of real time, so the pipeline gets four (two, ten) times its real time per sim second. Use
it to compare algorithms without the PC's speed in the result; its timing results are not the
car's. The benchmark sets it before the first run and puts back the sim's own speed at the end;
`race/speed_factor` records it, and `race/real_time_ok` is judged against it. See
`docs/sim_timing.md`.

**Pipeline parameter overrides** (`--pipeline-overrides <file.json>`, `{node: {param: value}}`; the
`pipeline:` section of a run spec): checked against the pipeline's `bringup/config/params.yaml`
(an unknown node or parameter, or a wrong type, stops the benchmark before anything runs), merged
into the copy mounted into the stack, and recorded in each run's `manifest.json` (`params`).
`cone_detection` is `cone_detection_node`; a dotted name is a nested parameter. They need
`--stack own` on the bench PC, and a pipeline commit with `params.yaml` (IFS09-DV-PIPELINE #8).

**Which code ran:** each run records where the pipeline ran and how its commit is known: this
checkout's (`--stack own`), the latte panda's (`--panda-sha`), or unsure (`--stack running`).

## Running from a spec (`run_spec.py`)

A **run spec** is a YAML file that says which benchmarks to run, on which bags, with which
settings and pipeline parameter overrides. `run_spec.py` runs one on this checkout, one job
at a time. It is the same command on a laptop, on the bench PC's runner and from Mission
Control. What it can run is listed in `bench.yaml` at the repository root. Presets are in
`specs/`.

```bash
python3 tools/sim_benchmark/run_spec.py --list            # benchmarks, settings, bags, presets
python3 tools/sim_benchmark/run_spec.py planning-control # a check from bench.yaml, as on the benchweb's Launch page
python3 tools/sim_benchmark/run_spec.py sim-bag --dry-run  # the merged spec and the commands
python3 tools/sim_benchmark/run_spec.py sim-bag-quick --set benchmarks.sim_bag.bags=<bag>
python3 tools/sim_benchmark/run_spec.py sim-bag --set pipeline.cone_detection.residual_gate_mse=0.05 \
                                               --set pipeline.slam_node.motion_model=imu
python3 tools/sim_benchmark/run_spec.py missions-basic     # every mission once (sim and Mission Control up)
```

```yaml
benchmarks:
  sim_bag:
    bags: all                 # or a list of folder names under results/capture/
    only: [perception, slam]
    repeats: 1
    settings: {gt_range_m: 20.0, max_frames: 200}
pipeline:                     # parameter overrides, checked against the pipeline's own names
  cone_detection: {residual_gate_mse: 0.05}   # ConeDetectionConfig fields
  slam_node: {motion_model: imu}              # ConeGraphSlamNode ROS parameters
sweep:                        # one job per value
  pipeline.cone_detection.residual_gate_mse: [0.02, 0.05, 0.1]
```

A swept `benchmarks.<name>.…` setting repeats only that benchmark. Each point keeps its own
results: a mission run's scenario ends in `@<setting>=<value>`, and a repeat of the whole
benchmark (`repeats`) goes to a folder ending in `@rep2`, so none writes over another.

`benchmarks.sim_bag.settings.cone_noise_m: [0, 0.05, 0.1, 0.2]` adds seeded noise to the true
cones the SLAM check feeds SLAM, to see how its error grows.

The benchmarks take the overrides as `--pipeline-overrides <file.json>`
(`pipeline_overrides.py`). A misspelled parameter stops the run before it starts. Each run
folder gets `params/<component>.json` (every value in effect, and which were overridden), and
`spec.json` when `run_spec.py` started it. That records who and where: `trigger` (`local`,
or what the launcher sets in `$BENCH_TRIGGER`), `requested_by` (`$BENCH_REQUESTED_BY`, the
GitHub user who launched it, else `user@host`), `host`, and inside GitHub Actions a `github`
block with the run, the runner and a link to the logs. Runs with the same code but other settings get another
**spec id**, so the viewer doesn't show them as reruns. The format:
`launch/spec.py`. It came from IFS-DV-BENCHWEB's launcher, whose queue and worker are frozen.

### Code: what runs

`code:` picks, per repository in `bench.yaml` (`ifssim`, `pipeline`), a branch (`dev`), a
PR (`#88`), a commit (`4f1c2ab`) or a snapshot of someone's working copy that
`ifsbench snapshot` pushed (`refs/bench/<user>/<id>`); `<any of them>@<commit>` pins a commit
that must be on it. Unset: this checkout's. `run_spec.py` checks `code.pipeline` out for the
run; `code.ifssim` is checked out by whoever launches it (the benchweb's runner agent).

### The form's schema (`--print-schema`)

```bash
python3 tools/sim_benchmark/run_spec.py --print-schema    # JSON Schema + UI hints
```

prints the run spec as a JSON Schema for this checkout's `bench.yaml`, with the hints a
form needs: the sim's Benchmarks page's tabs, groups and order, the labels, the presets,
the lists the backend fills (missions, tracks, bags, override files, branches), which
fields need a rig part (`latte_panda`, `hil`, `vhil`, as `--rig` names them) and which are
not on the form. The benchweb generates its launch form from it, so both offer the same
options (`launch/schema.py` documents the hints and when `x-schema-version` goes up).
The page registers the fields it sets in
`Plugins/FSDSPlugin/Source/FSDSPlugin/Private/UI/SFSDSBenchPageFields.inl`, and
`tests/test_schema.py` fails when the page and the schema disagree: a field on one side
only, or other words for it. A new field goes into `spec.py` (or `bench.yaml`), its hints
into `schema.py`, and onto the page with its entry in that file.

`boards.bench` (which HIL bench) and `lattepanda.deploy` (deploy the pipeline on the
LattePanda with IFS09's scripts) are in the format for the LattePanda and HIL work
(task T12) but not on the form yet; a spec that asks for `lattepanda.deploy` is refused by
the rig check until then.

### The local queue and the rig

Mission Control's Benchmarks tab (target *Local*) doesn't run benchmarks itself: its
backend is in a container, and a benchmark needs the host's Docker and paths. It queues
the spec in `results/.bench/queue/`, which the container and the host share, and one
worker on the host runs the queue, one spec at a time:

```bash
python3 tools/sim_benchmark/run_spec.py --work            # run queued specs until stopped
python3 tools/sim_benchmark/run_spec.py missions-basic --queue   # queue one from a shell
python3 tools/sim_benchmark/run_spec.py --status          # the worker and the queue (--json)
python3 tools/sim_benchmark/run_spec.py --cancel <id>
python3 tools/sim_benchmark/run_spec.py --rig             # what this machine can run now
```

`--rig` checks the parts a spec may need: the GPU (sim), Docker (the pipeline on this
machine), the LattePanda (over SSH) and the HIL bench. Each is *ready*, *unavailable*
(the rig has it, not now: a queued spec waits) or *absent* (this rig never can: the
spec fails at once). The rig's descriptor is `$IFSSIM_RIG` or
`~/.config/ifssim/rig.yaml` (`launch/rig.py`); without one, it is this machine with no
LattePanda and no HIL. The worker refreshes the checks every minute in
`results/.bench/rig.json`, which Mission Control reads (`GET /api/bench/rig`).

## Uploading to the team server

Benchmarks don't upload anything themselves. Upload finished runs by hand with
`bench-track sync` (in [IFS-DV-BENCHWEB](https://github.com/isc-fs/IFS-DV-BENCHWEB)), which sends every finished run the server does not
have yet, once. The server and login come from `~/.config/ifssim-bench/tracking.env`.
Setting up the server and a machine: IFS-DV-BENCHWEB's `DEPLOY.md`.

Long benchmarks are meant to run on the bench PC's runner: a workflow there runs the same
`run_spec.py` on a spec, launched from Mission Control or GitHub's Run workflow form (not
built yet). Running them on your own machine works the same way.

### SLAM benchmark bag topics

| Topic | Purpose |
|-------|---------|
| `/imu`, `/motor_rpm`, `/testing_only/odom` | Required; `/odom` recorded or **synthesized** from sensors (same `OdometryFilter` as sim_supervisor) |
| `/steering_angle`, `/brake_pressure` | Used when synthesizing `/odom` (default capture topics) |
| `/testing_only/track` | Latched full-track layout → body-frame GT cones (FOV/range gated) |
| `/lidar/Lidar1` | Cone update cadence (~10 Hz); without it, updates fall back to sparse `/testing_only/track` |

Perception (`/Conos_raw`) is **not** used by the SLAM benchmark; use `run_perception_benchmark.py` for that.

**SLAM report outputs** (under `results/slam/<strategy>_<timestamp>/`):

| File | Content |
|------|---------|
| `pose_steps.csv` | Per-event log: EKF filter, IMU-only predict (incl. `imu_only_vx`), wheel DR (`wheel_vx`), SLAM vs GT on each IMU/RPM, supervisor `/odom`, GT odom, and cone commits |
| `samples.csv` | SLAM pose at each cone injection |
| `trajectory.csv` | GT vs SLAM at `/testing_only/odom` rate |
| `map_cones.csv` | GT track layout + final SLAM landmarks (aligned frame) |
| `report.html` | Charts: EKF filter (full), IMU-only predict (minimal), SLAM, separate GT vs IMU-only trajectory, filter+SLAM trajectory, map match, worst moments |

Re-run `run_slam_benchmark.py` on an existing bag to regenerate reports with `pose_steps.csv` (no re-capture needed).

6. Optional: `python tools/sim_benchmark/generate_report.py` refreshes all `report.html` files and writes a top-level index.

## Running on the benchweb (the Benchmarks page's Target)

The sim's page offers what the benchweb's launch does: `bench.yaml`'s checks as the things to test (not the
release ones, which are several jobs, or Season) and, signed in, the one-test presets saved on the benchweb.
It shows the picked test's own settings (the rest under More settings), names the job by the benchweb's rule
and, on a runner with past runs, says how long it will take. The preset files in `specs/` are for
`run_spec.py`.

The page's Target is *This machine* or any runner the benchweb lists, each with its checks, so the
component boxes grey out for a runner as they do for this PC. **Sign in to the benchweb** (its
address, then GitHub's device code) once; the token stays in `results/.bench/benchweb-session.json`
on this machine (mode 600, git-ignored). Backend: `tools/mission_control/backend/benchweb_link.py`.

- **Code:** what the spec doesn't pin is *your working copy*: on QUEUE the host runs
  `run_spec.py --snapshot --user <login>` (uncommitted and untracked files too, pushed as
  `refs/bench/<login>/<id>`, the pipeline submodule included), and the job carries that code.
- **Queue:** your benchweb jobs are listed with the local ones; *Open in benchweb* opens the job.
- **Results:** the sim's *Results* page lists this PC's runs and yours on runners. *Open results* opens
  a runner's run in the benchweb, and a local run's `results.html`, which needs no internet.
- **Uploads:** signed in, a local run's results (missions and bag benchmarks, with their reports)
  are uploaded when it finishes, as a job of your `local-<login>` runner; *Keep this one on my PC*,
  next to *This machine*, leaves that run here. Offline, Mission Control tries again every minute; other
  failures are retried less and less often, eight times at most.
  *Upload to benchweb* on a finished local run uploads it by hand. Needs a benchweb with
  `POST /api/imports`.
- **Foxglove** on a *running* job: the button makes the backend serve `ws://localhost:8767`
  (`IFSSIM_FOXGLOVE_RELAY_PORT`) through the benchweb's relay to the runner's `foxglove_bridge`;
  *Copy address*, then Foxglove/Lichtblick → Open connection → Foxglove WebSocket. One job at a
  time; it stops with *Stop Foxglove* or when the job ends. Needs a benchweb v0.3.0 and a runner on
  ifs-runner 0.1.6 or newer. `/lidar_points/ground` is hidden by default (1.8 MB/s on its own).

`tools/ifsbench/` is the benchweb's client library, vendored (see its `VENDORED.md`).
