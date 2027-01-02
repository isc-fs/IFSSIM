# Changelog

All notable changes to IFSSIM that affect operators (sim users) or
contributors (the people working on the codebase) are documented here.
The format follows [Keep a Changelog](https://keepachangelog.com); the
project follows [Semantic Versioning](https://semver.org).

The autonomy pipeline (cone detection, SLAM, planning, control) lives
in the **autonomy submodule** and has its own changelog. Items below
are sim-side: Unreal Engine plugin, ROS 2 bridge, Mission Control,
shipping pipeline, documentation.

## [Unreleased]

### Removed

- **The Tab panel** (Mission Control inside the sim): drive from the menu. With it go `"MissionControl": {"Panel",
  "Key"}` in `settings.json` and the unused `POST /api/track/generate` (random tracks: **Draw a track**).
- **Settings, RUNNER**: this PC's runner is on the **Runners** page. **Add a runner** has *Make this PC a runner*, and
  **My runners** changes and removes it (removing this PC's also uninstalls its agent).
- **`MissionControl.ComposeDir`** in `settings.json`, which silently won over the folder chosen in the menu. The team's
  code is the menu's choice (Settings, PIPELINE CODE), then `IFSSIM_ROOT` for a PC with no screen, then the search.
- Mission Control's web page on port 3000 (`tools/mission_control/frontend`, the
  `mission_control_frontend` service and its CI job). Use the sim's menu; the
  backend on :8000 stays, and the mission benchmark now talks to it by default.
  Run `docker compose up -d --remove-orphans` once to stop the old container.
- **Unused Mission Control endpoints** `POST /api/event/set`, `/api/pipeline/start`
  and `/api/vehicle/capture_home`. Start a session with `POST /api/event/start`.
- **Files that did something another way already does:** `start_session.sh` and `ros2/launch_bridge.sh` (use the sim's
  menu), `package_windows.ps1` (use `package_windows.sh`), the two Lichtblick rebuild scripts
  (`docker compose build --no-cache lichtblick && docker compose up -d --force-recreate lichtblick`), the old Flask
  track manager, the root `run_perception_benchmark.py` wrapper (run the one in `tools/sim_benchmark/`),
  `generate_report.py`, `tools/measure_gpu_lidar.sh` and `tools/archive/`.
- **One engine variable, `UE_ROOT`:** every build and CI script reads it; `UE5_ROOT` is still accepted.
- **`tools/list-bags.sh`:** run `tools/pull-bag.sh` with no name to list the bags.
- **`tools/compose-up-and-watch.{sh,ps1}`:** START and Rebuild pipeline pick up edits (`docker compose watch` still
  works by hand).
- **Terminal keyboard teleop** (`teleop.sh`, `teleop_keyboard.py` in the stack image): drive with Manual (keyboard)
  in the sim's menu.

### Changed

- **From the panel to the menu:** with Autonomous, Drive also offers the **Scruti** and **Benchmark control**
  missions; the box over a run shows the sim link, the pipeline and the recording; a session the menu didn't start
  gets **RES** and **Stop the session**.
- **Docs describe one way to do each thing:** use the sim with TEAM_SETUP, develop it with SETUP; build with
  `tools/build_sim.sh`; drive from the sim's menu; pick up pipeline edits with START or Rebuild pipeline; UE 5.8
  throughout.
- **Foxglove on a team job opens by itself:** on the Jobs page, *Foxglove* (web) or *Foxglove app* (desktop) opens it
  already connected to the running job, read-only. The local relay on `ws://localhost:8767`, its *Stop Foxglove*
  button and typing the address are gone. Needs the benchweb with one-click Foxglove.

### Fixed

- **The track editor's "Start the Docker stack"** did nothing with the Tab panel off, as shipped.
- **Job names for car timing runs** say so: the sim's copy of the benchweb's `naming.py` was behind.
- **The results' track map no longer shows the path over cones it cleared:** a mission benchmark reads the car's
  position every 0.1 s (was 1 s after the first minute), the map keeps a point every 0.5 m or so (was 600 per run),
  and draws cones at their real size with a thin path.
- **Local benchmarks after a drive or a bag replay** no longer fail with "another pipeline stack is running": as a
  runner's job, a queued local benchmark stops the sim's own stack and starts it again after, also when it fails or is
  cancelled. A spec with `replace_stack: false` still refuses.
- **Sim menu on Linux:** no dead "Change..." button, no failing PowerShell comparison of the team's code in Settings, no
  "Starting the backend..." when the team's code isn't on the PC (the menu says how to clone it instead), and no texts
  pointing at Windows-only controls.
- **Sim menu:** Sign out shows at once; the Launch page fills in once the backend it was waiting for is up; a release
  build is said to be followed in Jobs on the benchweb, where it is listed.
- **No pause while the pipeline drives:** a paused sim made the pipeline see `/dv/status` stale and latch EBS. "Pause
  the sim" (the box over a run), the Tab panel's Pause and the backend's `/api/sim/pause` now refuse it, and Esc no
  longer pauses a run whose car a session started elsewhere is driving. Resume is always allowed.
- **Benchmark runs have their track's world:** the copy of the track a benchmark drives looks for its world in the
  tracks folder. Acceleration benchmarks now run on the Montmeló straight instead of the open floor, so their lidar,
  perception and timing numbers are not comparable with earlier ones. Needs a new sim build.
- **Autonomous Start with the pipeline's container stopped** starts it (or says at once why it can't), instead of
  failing after 5 minutes.
- **Deleting a recorded bag on Linux** works: Mission Control's backend, which writes the bags as root, deletes them.
  Needs the backend rebuilt (Settings, Rebuild pipeline).

### Added

- **More of the benchweb in the sim's menu:** **Runners**, **Reports**, **Presets**, **Season**, **Compare** and
  **Who can do what**. **Launch** can save the cart as a preset, and shows how long a runner will take, as do your
  runner jobs on **Jobs**. **Drive** and **Launch** say whether results are kept.
- **One queue on a PC that is also a benchweb runner:** Jobs lists the team's jobs for this PC beside the local ones,
  with who sent each, their answer, runs and log. While one runs you can browse, read results, draw tracks and queue
  more, but not drive. Team jobs wait while you drive (a drive with the car standing 5 minutes and a job waiting is
  ended), and **Pause team jobs** holds them until you turn it off or close the sim. No sign-in needed; it works when
  the PC's runner agent is 0.1.19 or newer.

- **Sim menu, as the benchweb:** Launch searches the pipeline's parameters, shows each value now and changes or
  compares it per test (the same spec a benchweb job gets); test cards and bundles come from
  `tools/sim_benchmark/cards.json`, which the benchweb reads too; signed in to the benchweb, a job's full results are
  the benchweb's plots and maps in one offline page (the run's results are sent to it to draw them, not stored).

### Changed

- **Sim menu, redesigned as the benchweb:** a top bar with Launch, Jobs, Releases and Settings, in near black; the
  3D view shows only while driving. Launch is a cart of test cards (Launch starts the local worker); Jobs lists what
  waits, runs and finished, with each local job's answer, runs and log; Releases shows this build, the newest one, what
  changed and each release's zips. "Track editor" is now "Draw a track"; "Results" and "Bags" are one page, "Drives
  and bags". After a job launched from the menu, the menu comes back on Jobs.

### Fixed

- **Sim updater:** a Latest build no longer offers itself as an update (the zip's name carries 8 characters of the
  commit, `build.json` up to 12).
- **Local benchmark worker:** waits while another job holds the sim's session lock.
- **Mission benchmark:** a second job on the same pipeline commit keeps its results in `<commit>-<batch>` instead of
  overwriting the first one's.

### Added

- **A benchmark records which sim build it drove:** `manifest.json` `code.sim_build` has the source commit and dirty
  flag from the build's `build.json` (`tools/build_info.sh`), asked of the running sim (`getBuildInfo`). A build made
  before this, or without the file, is `"not recorded"`. Needs a new sim build made with the file written.

### Fixed

- **Sim menu:** Benchmarks shows why a run can't be queued, not "Couldn't check it: the backend said no"; Settings
  scrolls, so PIPELINE CODE is reachable in a small window; the Track editor's description sits under its title.
- **Sim menu:** Benchmarks opens on Planning and control, which can be queued without a recorded bag; START and QUEUE
  are gold, so they no longer look disabled.

### Changed

- **The sim's menu is clearer and in the team's style.** Benchmarks comes first, then Drive, Track editor and
  Results; pages say what they are for, and Drive says its runs aren't kept as benchmarks. Benchmarks starts from
  what you are testing (the benchweb's checks, and your saved presets when signed in), shows that test's settings,
  names the job as the benchweb does and estimates the time on a runner. The pages share the team's fonts, green and
  gold (`UI/FSDSTheme.h`). Needs a new sim build and `docker compose up -d --build mission_control_backend`.

### Added

- **Benchmark runs on the sim's Results page**, this PC's and yours on runners, each finished one with *Open results*.
- **A page for every local benchmark run**, uploaded or not: the verdict, laps, maps, main numbers and reports in one
  HTML file that opens with no internet. Needs Mission Control rebuilt
  (`docker compose up -d --build mission_control_backend`). `run_reports.py`'s page also works offline when the
  `plotly` package is installed.

### Changed

- **Signed in to the benchweb, local benchmark runs are uploaded** when they finish, unless *Keep this one on my PC* is
  on; a run finished offline uploads once the benchweb can be reached. Uploads carry the reports.

### Fixed

- **Local bag benchmarks can be uploaded to the benchweb** (only mission runs could).

### Fixed

- **The pinned pipeline moves to IFS09-DV-PIPELINE `08e55da`** (#53): trackdrive no longer stops after the first lap.
  It is the only change since the previous pin.
- **Mission benchmark when the sim crashes or the job is cancelled**: the laps and cones seen before the crash are kept,
  the run is an error ("sim crashed") instead of an emergency, and a SIGTERM to `run_spec.py` now stops the benchmark too.
- **A sim crash no longer ends a mission benchmark**: when `headless_run` started the sim, it starts a new one, the run is
  retried once and the remaining runs carry on. The crashed attempt, bag and all, is kept in `results/sim_crashes/`.
- **Recall beyond 20 m no longer decides any check** (sim bags only score cones up to 20 m), and "What got worse" and
  the season's trend count as reports the benchweb already makes.

### Added

- **A timing check on a real car recording** (`car_timing` benchmark, `timing` check): the whole pipeline replays the
  bag and each scan is timed from its arrival to the steering command, against 50 ms: the worst, the scans over (with
  and without the wait for control's timer), the slowest stage and the clustering backend that ran. For information:
  it passes or fails nothing. A scan with no map or no path counts as over, and a node that dies during the replay
  fails the run.
- **Time from a LiDAR scan's arrival to the steering command, on a replayed car recording**
  (`run_onboard_replay.py --latency`): the worst, the scans over 50 and 100 ms (`--limits-ms`), each stage and the
  wait for control's timer. For information only. The replay also publishes its clock at 200 Hz instead of 40
  (`--clock-hz`), takes `--pipeline-overrides`, runs the nodes with the stack's settings, and keeps the compiled code
  between replays.
- **Cone noise in the sim bag's SLAM check** (`sim_bag.settings.cone_noise_m`, `--cone-noise-m`): seeded random
  error on the true cones SLAM gets, the same on every run and on both sides of a comparison. Sweep it to see how
  SLAM's error grows, in `slam/pos_err_aligned_mean@scans_m`: SLAM's error once its whole path is shifted and
  turned onto the true one. The plain `slam/pos_err_mean@scans_m` is mostly where the map was put, so it barely
  moves with the noise, or even falls.
- **"True cones" for the mission benchmark** (`missions.settings.true_cones`, `--true-cones`): SLAM gets the track's
  real cones instead of perception's (`DV_SLAM_GT_CONES=1` on the benchmark's own stack), to test planning and control
  apart from perception. This PC only: refused on the LattePanda, with the running stack, and with a pipeline that
  doesn't read the switch.
- **"Before a release" checks** (`release-sim`, `release-boards`, `release-car`, marked `part_of: release`): every mission
  3 times plus the sim bag, every mission with virtual boards, and the real car recording. The benchweb queues the three
  from one click.
- **Bags recorded on the real car can be benchmarked**: a `car_bag` benchmark and a "Perception on the real car"
  check run cone detection on a bag in `tools/sim_benchmark/results/car_bags/`. There is no ground truth, so they
  report cones per scan and time, not accuracy. Needs a runner with agent 0.1.18.
- **The mission benchmark says how a run is going in its log**: `@progress` lines for the run's place (k of N), each
  completed lap and its time, and the cones-hit and off-track counts (at most one every 2 s). The benchweb's job page
  shows them.
- **The mission benchmark's log lists every planned run at the start and each run's outcome at the end** (`@progress`
  `plan` and `end` lines), so the benchweb's job page can show one row per run.
- **The track editor saves to the team library and opens from it** (the benchweb's, signed in on the Benchmarks page).
  Opening copies the track into `Content/tracks`, asking before it replaces a different one of that name. A benchweb job
  can then name the track. Needs the backend rebuilt and a benchweb with the library.

### Fixed

- **The sim bag's SLAM check counted the car's first metres as SLAM's error.** It took the true pose where the IMU
  calibration ended, but SLAM's map starts at the first scan after it; a bag that begins with the car moving drives
  on in between, and every sample carried that shift and turn (on a skidpad bag: 0.46 m mean error and 27 of 64
  cones "in the map", really 0.18 m and 61). SLAM's and the odometry's error and the map numbers of such bags are
  not comparable with runs from before.
- **A sweep, and a repeat of the mission benchmark, no longer write over their own results**: every point and
  repeat keeps its own run folder. A swept setting of one benchmark no longer runs the others again.
- **A spec with `boards: {mode: hil}` is refused.** Nothing drives the real boards yet: the run used the sim's fake uDV
  and said HIL.
- **The offline perception benchmark reads a real car bag that holds message types the image doesn't have** (the
  Hesai driver's packet loss): it loads only the types of the topics it reads.
- **A run that follows a finished one counts its first lap again.** The referee kept the "finished" state across
  `resetScenario` and `loadTrack`, so it ignored the car appearing on the finish line: a trackdrive then counted 9 of
  its 10 laps and timed out.
- **The sim's `/steering_angle` is positive = left, as on the car.** It was positive = right, so the odometry filter
  read every turn as wheel slip (98 % of a skidpad bag, about 70 % of an autocross run). `/lws/steering_wheel_angle_rad`
  turns round with it. Bags recorded before keep the old sign: the offline benchmarks detect it from the gyro and flip
  it; a bag played straight into the running pipeline is still flagged as slipping.

### Changed

- **The "Before a merge" check says what it is**: for any part, a complete basic check of every mission once plus the bag
  (it said "Anything").
- **The SLAM bag benchmark's position error is measured at each scan**, as the "Map and drift" report does. Before, SLAM's
  last position was held between scans while the car drove on, which added about 0.2 m on a skidpad (0.69 m, now 0.46 m).
  It has new names (`slam/pos_err_mean@scans_m`, p95 and max), so a job from before says "not measured".
- **The pinned pipeline moves to IFS09-DV-PIPELINE `1a22b94`.** Cone detection is split into stages and removes the
  ground with `mrf` by default, and mission runs now measure the time from scan to steering command. The perception
  benchmark counts the points above ground again with the new detector.

### Added

- **Planning and control metrics, and the "Driving" report.** Each recorded mission run has the car's and the planned
  path's distance to the track's centre line, the car's distance to its planned path, updates with no path, how much
  the path moves between updates and how long it is, the closest either gets to a cone, speed against the target,
  how fast the steering command changes and the highest sideways acceleration. The report draws the car's line and the
  path on the track, and speed and steering against distance driven, one run or two. Where the car stops after the
  finish says "not measured": the run ends at the line.
- **SLAM and odometry error, and the "Map and drift" report.** Each recorded mission run has SLAM's position and
  heading error while it drives on its own detections, its largest sudden jump, how much of the track is in its map,
  and the odometry's drift per 100 m, speed error, heading drift per lap and time flagged as slipping. The SLAM bag
  benchmark adds the jump and the odometry's. The report draws the map over the true cones and the error along the
  track, one run or two: `run_reports.py <yours> --compare <other>`.
- **The SLAM bag benchmark runs the pipeline's own odometry filter**, compiled from its sources each time (about 5 s),
  where it used a Python copy unless someone had built it by hand. A change in the filter now shows in its numbers;
  for today's filter they are the same. `build_native_filter.sh` is gone.
- **Time per stage, from scan to steering command, and the "Timing" report.** Each recorded mission run has the mean,
  p99 and maximum time of every stage, of the odometry filter and of the whole way from LiDAR scan to steering
  command, and how many scans took over 100 ms. The report shows the slowest scans and what they had in common. The
  total and the filter need a pipeline with isc-fs/IFS09-DV-PIPELINE#52; with an older one they say "not
  measured". The bag benchmarks also time SLAM per scan, and record how busy the PC was, as the mission runs do.
- **Driving runs are recorded.** Each mission benchmark run keeps a bag of the topics the driving metrics need (no
  point clouds) in its folder, on the computer that ran it; `manifest.json` counts the messages per topic.
  `--no-record` turns it off. Existing numbers don't change.
- **More perception metrics, and "Cones gained and lost".** The simulator bag benchmark also gives recall at 0-10 m,
  10-20 m and beyond, the distance at which cones are first seen, how often a cone is lost right after being seen,
  and the p99 time per scan. The new report shows on the track which cones each side saw:
  `run_reports.py <yours> --compare <other>`. It works with one run too. Existing numbers don't change.
- **Checks by name, and job names.** `run_spec.py planning-control` runs a check from `bench.yaml`. Mission Control's
  backend lists the checks with the presets (`/api/bench/presets`) and names a job by the benchweb's rule
  (`POST /api/bench/name`), for its Benchmarks page to use. `tools/ifsbench` is 0.1.4.
- **Benchmark checks.** `bench.yaml` defines the checks (perception, SLAM and odometry, planning and control,
  before a merge, season): for each, what runs, the metrics that decide it and its reports.
  `run_spec.py --print-schema` exports them as `x-checks`. Some metrics and reports are not made yet.
- **Old benchmark snapshots are listed.** Every Monday `bench-snapshots.yml` lists the `refs/bench/*` refs
  (`ifsbench snapshot`) over 30 days old; it deletes them only when started by hand with "delete" ticked.
- **Benchmark reports.** `tools/sim_benchmark/run_reports.py <results folder>` turns finished runs into
  charts and numbers to look at, as a page here and on the benchweb's job page, where the runner makes them
  at the end of each benchmark job. The first one, `perception-sanity`, draws the perception sanity scan:
  ground removal, clustering and the cone fits. Reports are listed in `bench.yaml`; a new one is one script.

### Changed

- **The Linux build to download is less than half the size**: about 600 MB instead of 1.3 GB. The zip leaves out the
  debugger's symbols (`.debug`), which running the sim doesn't need.
- **`tools/ifsbench` is ifsbench 0.1.3.** Signing out of the benchweb on the Benchmarks page now ends the session
  there too. A "my working copy" snapshot is refused when it holds files that look like keys or passwords, since
  the repositories are public, and its name starts with the day (`refs/bench/<you>/20261221-1a2b3c4d5e`).
- **`ProjectVersion` — 1.0.0 → 1.1.0.** `dev` still said 1.0.0, although v1.0.1 is out (tagged on v1.0.0's
  commit), so dev builds were named older than the newest release. They are now
  `IFSSIM-v1.1.0-<commit>-<os>.zip`, and the next release is v1.1.0.
- **A merge to `dev` no longer builds and publishes Latest.** `package.yml` builds on `v*` tags (Stable)
  and when started by hand. Latest is asked for on the benchweb's Releases page (Dev build, a button per
  OS) or published by hand. Each build took the bench PC about an hour and downloaded the assets from Git
  LFS, whose monthly allowance the org shares, on every merge, including ones that only changed docs. (#988)

### Fixed

- **Simulator bags recorded today can be benchmarked.** The sim's LiDAR topic has been `/lidar_points` since
  July, but `capture_benchmark_bag.py` still recorded `/lidar/Lidar1`, so new bags had no LiDAR, and the
  perception benchmark read only that name. New bags record `/lidar_points`; the benchmark reads whichever
  the bag has, `/lidar/Lidar1` first, so older bags score as before. So does the SLAM benchmark, which times
  its ground-truth cones by the LiDAR: on new bags it got a handful of them and its errors were meaningless.

- **A sim on Latest sees every new dev build.** `latest-dev` kept its first publish date, and the updater
  takes a build only if it was published after its own commit, so a sim built from a later commit said "Up
  to date" for good. `tools/publish_build.sh latest` now makes the release anew for each commit.
- **The sim opens on its main menu again.** The shipped `settings.json` had it off, so in a published build
  nobody could reach Settings, UPDATES or see that a newer build was out.
- **`package_linux.sh` no longer hangs on PCs where RunUAT's dependency scan never exits.** When UE's
  AutomationTool is already built it passes `-NoCompileUAT` (`UAT_COMPILE=always` runs the scan). Found
  building a release on the bench PC, where `dotnet msbuild -t:Scan` finished and then waited forever.
- **`tools/publish_build.sh` checks everything before it builds, and runs from PowerShell.** A missing or
  wrong UE (it needs 5.8: `UE_ROOT`, else the launcher's folder), `gh` not installed, not logged in or
  without write access, assets left as Git LFS pointers, and under 25 GB free (`PUBLISH_MIN_FREE_GB`) are
  all listed at once, each with what to do, before the hour-long build. `--check` stops after the checks.
  On Windows `tools\publish_build.cmd` runs it from PowerShell or cmd with Git Bash (plain `bash` there is
  WSL's), whatever the script execution policy.
- **The perception benchmark runs on the pipeline's current `dev`.** Since cone detection was split into
  stage packages, the benchmark could not import it. It now runs on that layout and the earlier one, with the
  same numbers on the earlier one, and the report names the ground removal method the scan used (`mrf` is the
  new default). `--ransac-ablation` no longer hangs: it warmed up RANSAC with a single point.

### Added
- **Foxglove on a running benchweb job from the Benchmarks page.** The Foxglove button on a running runner job makes the Mission Control backend serve `ws://localhost:8767` through the benchweb's relay (IFS-DV-BENCHWEB v0.3.0, runner agent 0.1.6 or newer); *Copy address* puts it on the clipboard for Foxglove or Lichtblick. `tools/ifsbench/` is re-vendored from v0.3.0 (ifsbench 0.1.2, adds `foxglove.py`).
- **The car's parameters come from its CAD, and its aero from CFD.** `settings.json` VehiclePhysics is generated by the IFS08_KIN vehicle model pipeline: mass 220 kg, 48.1 % front, CoG 254 mm, wheelbase 1.6244 m, the EMRAX map, roll centres and per-axle springs from the kinematic sweep (15.2 / 21.2 kN/m wheel rate, no anti-roll bar; droop travel follows the rate so the ride height does not move), Hoosier R20 Pacejka estimate. Aero from OpenFOAM on the CAD (coarse, 2 M cells): ClA 1.8 → 2.8 m², CdA 0.9 → 1.2 m², balance 45 → 50 % front. Expect more cornering grip and a lower top speed; CdA still wants a coast-down test on the real car.
- **`tools/body_motion` compares the body's motion between bags.** `python3 -m body_motion car=<car bag> sim=<sim bag> [--matched]` prints the rms of vertical acceleration, pitch rate and roll rate in 0.5–15 Hz bands by speed, or with `--matched` split by lateral acceleration too (car and sim only compare at the same |a_y|). Speed comes from `/motor_rpm` with `WheelRadius` and `GearRatio` from `settings.json`; the car's accelerometer freezes are bridged. It is the analysis behind #959 and #963, kept so #963 can be re-run when the constant-speed manual run exists. Needs numpy, scipy, mcap and mcap-ros2-support.
- **The sim drives the IFS-08.** The Technion car is replaced by a game-ready IFS-08 built from its CAD (`/Game/Vehicle/IFS08/`: a skeletal body with baked livery and part atlases, code-posed wheels and corners levelled to the axle so they roll true), placed around the same centre of mass as the physics wheels. `VehiclePhysics.Inertia` (roll, pitch, yaw in kg·m²) sets the body inertia from `settings.json`; it now holds 37.5 / 129.4 / 148.6, estimated from the CAD with `tools/assetgen/blender/estimate_ifs08_inertia.py`. On four autocross tracks the controller laps within 2 s and one cone of the Technion inertia. The GPU LiDAR no longer sees its own car (about 1,500 self-hits a scan before).
- **The repo's `settings.json` turns the Mission Control panel off.** `"MissionControl": {"Panel": false}` is now in the shipped settings, with a comment; set it to `true` to get it back. `"Menu": {"Enabled": true}` is there too: `false` opens the sim straight onto the car. Without the keys both are on.
- **`IFSSIM_VHIL_CPUSET` pins the emulated boards to chosen cores, and the server dumps a stuck run's state.** On this PC's hybrid CPU the boards ran at 0.94-0.98x beside a full benchmark; pinned to the fast cores (`0-15`) they hold 1.00x. When the uDV drives and the ECU never takes its ready-to-drive request, the server logs the last frames of the contract and the uDV's variables (`vhil-boards: STUCK`).
- **The emulated uDV's IMU follows the sim's.** With emulated boards the node hands the sim's `/imu` (averaged over 40 ms, in milli-g and degrees per second) to the uDV's BMI088 model, so the ECU receives the uDV's `0x512` frames of the car's motion instead of a board lying flat. The server's link also survives a client that disconnects abruptly.
- **A mission benchmark records whether the emulated boards kept up with real time.** `box/boards_rtf` (their real-time factor over the run), `box/boards_max_lag_s` (the furthest they were behind the wall clock) and `race/boards_real_time_ok` (1 at 0.97x or more and under 2 s behind) are in the run's results when the run used emulated boards, so a runner too slow for them (the Windows PC is) cannot hand in a slow-boards run that looks valid.
- **Any commit, branch or pull request for each emulated board's firmware.** A spec's `boards.firmware` (and the page's per-board box) takes a branch, a tag, `#123` or a commit id; each is resolved to a full commit and the firmware built at it (vHIL's own builder takes only branches and tags), and `boards.json` in the job's folder records the commit each board ran.
- **`race/set_off_s` and `race/drive_time_s` in a mission benchmark's results.** The referee starts acceleration's clock when the event is set, not when the car crosses a line, so its time includes the start sequence (arming, the EKF's calibration, an ECU's ready-to-drive delay) and two modes of the same car compare unfairly. `set_off_s` is when the car first moved (polled every 0.2 s until it does and for a minute after) and `drive_time_s` runs from there to the finish. The referee's lap times are unchanged.
- **Emulated boards in a sim run (IFS-vHIL).** A run spec's `boards: {mode: vhil, system: ecu-ams-udv}` runs the car's real ECU, AMS and uDV firmware on IFS-vHIL's emulated MainLites in place of the sim's fake uDV: `launch/boards.py` builds the firmware at the spec's refs, starts a container that paces them to the wall clock and wires them to the stack; the AS state, the mission gate and the ECU's torque are the firmware's. The Benchmarks page's vHIL box works on Local when Docker, the IFS-vHIL checkout and its image are there, and says what is missing otherwise. See `docs/VHIL_BOARDS.md`.

- **Road roughness on the level floor.** The floor every generated track sits on was perfectly flat, so below 15 Hz the sim car's body only moved from steering and throttle: vertical acceleration at 3–15 Hz was 0.13–0.19 m/s² against the car's 0.33–0.67 m/s² (2026-09-20 manual bag, 3–6 m/s). Each wheel track now drives over a random ISO 8608 road profile (class B/C boundary, calibrated on the sim against the bag), through a per-corner tyre spring and wheel, and the strut passes the wheel's motion to the body. On the flat floor at 3–6 m/s it now gives 0.50/0.43/0.24 m/s² at 3–6/6–10/10–15 Hz against the car's 0.67/0.45/0.33, and pitch rate within 25 %. Configured in `settings.json` (`RoadRoughness*`), drawn from the scenario seed, off on a track world such as Montmeló.
- **The sim's IMU vibrates like the car's.** The car's /imu carries 15–50 Hz vibration (a resonance near 23 Hz: a_z ~1.3 m/s² rms, roll rate ~3.4 °/s) that the sim's ~60 Hz physics cannot produce; the sim had a quarter of it above 15 Hz. Nine `Vibration*` IMU settings add it per axis as band-passed noise that grows with speed and is off when parked, fitted to the car's manual bag. Rms 0 turns an axis off.
- **`/lidar_points` in the LiDAR's own frame, like the car's.** The car's Hesai driver publishes points relative to the sensor, tilted with its 8.6° nose-down mount; the sim levelled them and moved them to `base_link`, with an identity `base_link → hesai_lidar` TF. `PointFrame: "sensor"` (the new `settings.json` value) keeps them in the sensor frame, `getSensorOffset` now returns the mount rotation (`qw, qx, qy, qz`) and which frame the points are in, and the bridge publishes the real mount pose as the TF. The pipeline levels the cloud by its own ground fit, so it needs no change. `PointFrame: "vehicle"` (or an older plugin) keeps the old frame and identity TF.
- **`/lidar_points` in the car's Hesai layout.** The bridge publishes the sim's LiDAR the way the car's driver does: every ray (1500 slots × 116 rings in firing order, ring 0 = top), 26-byte points with `ring` (uint16) and a per-point `timestamp` (float64, when the slot fired), no-returns as zeros. The plugin sends it on a new `streamLidar2` stream with a 48-byte header; older bridges keep `streamLidar` and the compact cloud, and a new bridge falls back to compact against an older plugin. `LIDAR_CLOUD_FORMAT=compact` keeps the old 16-byte valid-hits cloud. A scan grows from ~2.6 MB to ~4.5 MB.
- **LiDAR dropout follows return strength and comes in bursts, like the car's.** The sim dropped 1% of rays at random. The car's Hesai loses weak returns (about 20% at intensity 0–2, 1% above 32) and a missing beam usually stays missing for several scans. `DropoutWeakRate` (0.2), `DropoutWeakExp` (0.77), `DropoutWeakMax` (0.3), `DropoutBurstScans` (64) and `DropoutBurstIidShare` (0.15) model that on the GPU path, and `DropoutRate` drops to 0.

- **LiDAR depth edges behave like the car's.** `EdgeOutlierRate` placed a few returns at cone silhouettes uniformly between the cone and the background. The car does something else: at an edge, about 15% of returns come from the other surface and edge beams drop out more often, so objects grow into the beams beside them and flicker. `EdgeSwapRate` (0.15) and `EdgeDropRate` (0.18) replace it, tested against the neighbouring beams rather than adjacent texels. **`EdgeOutlierRate` is no longer read.**

- **LiDAR scans smear with the car's motion, like the car's.** The car's Hesai measures a scan over 90 ms, alternating direction, and doesn't correct for motion, so at speed its cones jump about 30 cm from scan to scan. The sim captured each scan in one instant. `SweepDurationMs` (89.8) and `SweepAlternate` now move each point by the car's motion over its delay.

- **LiDAR intensity on the car's scale.** The sim reported intensity as 0–1 falling with the square of the range and with the angle of incidence. The car's Hesai reports whole numbers 0–255 that fall as r^−1.29 and ignore the angle. Five new LiDAR settings (`IntensityScale`, `IntensityRangeExp`, `IntensityIncidenceExp`, `IntensityMax`, `IntensityRound`) set the law, and `settings.json` ships the car's fit, scaled so the cones match. `LuminanceReflectanceGain` (3.2) brightens surfaces that take their reflectance from their rendered colour, so the asphalt matches the car's ground too; that also lowers the range noise on the ground, which the dark asphalt had pushed to its cap. Remove `IntensityScale` to get the old law.

- **LiDAR beams at the car's elevations.** The sim's 116 LiDAR channels were spread evenly over −12.4…+5.9° (0.16° apart). The car's Hesai spaces them unevenly: about 0.1° around the horizon and 0.2–0.4° at the top and bottom. With the −8.6° mount, cones beyond about 10 m fall in the sparse top beams, so the sim put 1.6–1.8× the car's beams on them. `settings.json` now has `ChannelElevationsDeg`, the 116 elevations measured from the 2026-09-20 car bag, and both LiDAR back-ends use it. Remove the array to get the old even grid.

- **A Benchmarks page in the sim's menu.** Run: pick what to test (drive the missions, or
  replay recorded bags), the missions, tracks (each mission's own are listed), runs per
  track, parameter override files from `tools/sim_benchmark/specs/overrides/`, and the
  rest of `bench.yaml`'s settings under More settings (drawn from the manifest, so new
  settings show without a sim change). The backend runs the worker's own validation as
  you edit (`POST /api/bench/check`) and refuses a spec that fails it; the bar next to
  Queue says how many runs it makes, or what's wrong. Setup: the Sim, Pipeline and
  boards boxes, with the code a run uses, where the pipeline runs, and what this machine
  can run now (the page checks it itself with `run_spec.py --rig`, no worker needed).
  Start worker / Stop worker run the local queue's worker; the queue shows each spec's
  progress, with Cancel and its folder.

- **A benchmark spec on a GPU box, and `headless_run exec`.** `tools/ci/bench_run.sh`
  runs a spec as a runner does: the same `run_spec.py` you run locally, under the sim-session
  lock, with a fresh headless sim and Mission Control around it when the spec drives the
  sim (the new `python3 -m headless_run exec -- <command>`). `run_spec.py` gains
  `--results DIR` and `--print-spec`. The new `missions-extensive` preset (acceleration,
  skidpad and autocross, 5 noisy starts per track) is the suite for the weekly season run.

- **A run spec's `code.pipeline` now runs locally.** `run_spec.py` (queued or direct)
  checks the branch, PR (`#88`) or commit out as a worktree of the pipeline submodule
  for the run (`$BENCH_PIPELINE_DIR`), and the benchmarks build, mount and record that
  pipeline instead of this checkout's `pipeline/`; `branch@commit` pins a commit and checks
  it's on the branch. Your own `pipeline/` (its branch, uncommitted changes) is never
  touched. The Benchmarks page's Setup tab picks it with two fields that suggest as you
  type: the branch or PR, then one of its latest commits (`GET /api/bench/refs`, from
  GitHub).
- **Boards in a run spec (`boards:`)**: real (HIL, bench-01) or emulated (vHIL, with an
  IFS-vHIL system), with a firmware branch, PR or commit per board; `bench.yaml` lists the
  boards, their firmware repos and the vHIL systems. The Setup tab picks them. Runs with
  boards wait for car-in-the-loop: until then the rig refuses them.

- **A local benchmark queue for Mission Control's Benchmarks tab.** `POST /api/bench/launch`
  (target `local`) queues a run spec in `tools/sim_benchmark/results/.bench/queue/`;
  `run_spec.py --work` runs the queue on the host, one spec at a time. `GET /api/bench/queue`,
  `POST /api/bench/cancel/{id}` and `run_spec.py --status / --cancel` show and stop it.
  `run_spec.py --rig` and `GET /api/bench/rig` say what this machine can run now (GPU,
  Docker, LattePanda, HIL), for the tab's component boxes.

- **`tools/sim_benchmark/run_spec.py`: run a benchmark spec from IFSSIM itself.**
  The spec format and runner from IFS-DV-BENCHWEB's `bench-run` now live in
  `tools/sim_benchmark/launch/`, so the same command runs a spec on a laptop,
  on the bench PC's runner and, later, from Mission Control. New preset
  `missions-basic` (every mission once). Each run's `spec.json` records who
  and where: `$BENCH_TRIGGER` (local, runner, ...), `$BENCH_REQUESTED_BY` (the
  GitHub user who launched it), the host, and in GitHub Actions the run, the
  runner and a link to its logs.

- **A host script for the GPU runner's box.** `tools/ci/setup_bench_host.sh` sets up a
  clean Ubuntu 24.04 for the runner: the held NVIDIA driver, Docker CE with the NVIDIA
  Container Toolkit, Vulkan, `gh`, Tailscale, a `runner` user without sudo, `CI_HOME`,
  and the Actions runner (checksum-checked, org-registered with only its own labels, as
  a service). Steps run on their own or again; `--dry-run` prints them. The bench PC's
  rig descriptor is `rigs/bench-pc.yaml`.

### Fixed
- **Signing in to the benchweb from the Benchmarks page finishes.** The page polls every few seconds, faster than GitHub's 5 s device-flow interval, and GitHub answers `slow_down` to such a client even after the code is approved, so the sign-in stayed pending for ever. The backend now asks GitHub no faster than the interval (longer after a `slow_down`) and answers the page's polls in between itself.
- **On Windows, "my working copy" for a runner job is snapshotted with Windows' own Python and git, not WSL's.** WSL's git sees neither the checkout's `core.autocrlf` nor Git LFS, so a Windows working copy looked like ~800 changed text files (taken with CRLF) and ~280 changed maps and assets (taken whole). `python -m launch.snapshot` (from `tools/sim_benchmark`) is a standard-library entry for the same snapshot.
- **A mission benchmark drives its own checkout's track.** It loaded tracks by name from Mission Control's tracks folder, which on a runner is the PC's main checkout: a benchweb job on dev drove a locally edited `acceleration.csv` (cones shifted 42.5 m), hit a cone and timed out. The benchmark now sends the track's CSV and `.env.json` with the load; Mission Control keeps that copy in `Content/tracks/.bench/` (named after its sha256, the newest 50 kept) and loads it, leaving its own files alone. A run's manifest records `scenario.track.source` (`job`, or `mission_control` for a track the checkout lacks) and `sha256`. A load without a body works as before. The backend needs a rebuild for it.
- **Tyres get their real load.** Chaos built every tyre's grip on its suspension spring force, which is not the wheel's load: the car is held up by the suspension constraint, and at rest the spring forces summed to 69 % of the weight at 275 kg and 40 % at 220 kg, so every tyre had too little grip and the 220 kg IFS-08 spun its rear wheels from half throttle. The wheel classes now give the solver the static resting load (`WheelLoadRatio` 0) and `ApplyTyreLoads` scales grip each tick to the load-transfer model plus aero downforce. Grip goes up for every car (×1.45 at rest for the 275 kg dev car), so lap times, the characterisation and the body-motion baselines move. `getTireLoads truth` and `/tire_loads` now report that load; `getTireLoads springs` gives the old spring forces.
- **The centre of mass sits at `CoGHeight` above the ground.** Chaos put it at the body's origin height, which depends on the car mesh: 0.99 m up on the Technion car and 0.03 m on the IFS-08 (origin on the ground), so the IFS-08 had almost no load transfer (30 m launch 3.66 s against dev's 3.12 s; 3.38 s at 0.30 m). Once the car has settled the pawn measures the ground under Chaos's wheels and moves the centre of mass to the declared 0.30 m; the sim log reports it (`centre of mass … above the ground`). Only the height moves, so static wheel loads stay the same. Against dev (0.99 m) load transfer drops by about a third, and the body-motion fits (damping, road roughness) were made with the high centre of mass, so they need redoing.
- **`VehiclePhysics.Inertia` no longer distorts a car whose physics asset is tilted.** Chaos scales the asset's principal moments; on the Technion car they are not along roll/pitch/yaw, so the per-axis scale gave 31 / 75 / 130 for a target of 33 / 154 / 130 and the car failed the turning checks. The scale is now applied only when the principal axes line up with the car's (in any order), with an error in the log otherwise, and the result is checked against the target.
- **`SuspensionDamping` in `settings.json` reaches the car.** It was parsed and read by nothing: the wheel classes hard-coded a damping ratio of 1.5. It now goes into the wheel class defaults before Chaos builds the car, as the tyre model does, and the sim log prints each strut's spring rate and damping as the solver has them. The value is unchanged (1.5, still an assumption).
- **A mission benchmark with its own pipeline stack leaves nothing behind.** The stack's container runs as root and writes `__pycache__` into both the copy of the pipeline and the copy of the sim bridge (`bench-dv-stack-*`, next to the results); only the pipeline's was deleted, so the `ros2/` one stayed, owned by root, and the folder couldn't be removed without `sudo`. The whole copy is now wiped from a container as root, also when the benchmark fails before the container starts; a Docker error there is a warning, never the run's result, and a copy that can't be removed is named with the command that removes it.
- **Loading the committed autocross tracks no longer modifies them.** `track_20260404_013723`, `…013725` and `…013726` were committed with the generator's start gate at the origin, so the backend recentred them on their first load and left them changed in the working tree. They are now committed centred, exactly as that load wrote them, so the sim and every run see the same cones as before. A test fails if a committed track other than the built-in ones is off-centre.
- **`/imu` no longer loses samples on a busy machine.** The bridge handed sensor frames from its receive thread to its publish thread through a single slot that a newer frame overwrote. Since every frame carries its own 400 Hz IMU sample, a capture on the GPU box was missing about 6 % of them, with gaps up to 12.5 ms (the car's /imu has none). The handoff is now a FIFO holding 1 s of frames; if the publisher falls further behind, the oldest are dropped and the bridge logs how many.

- **LiDAR intensity on Montmeló.** The 3.2 luminance gain from #912 matched the level's floor to the car but put Montmeló's photo-matched asphalt at about 3× the car's ground. While a track's world is built the sensor now uses `WorldLuminanceReflectanceGain` (1), and both grounds land near the car's.

- **Mission benchmarks build the sim bridge from the checkout, not the image.** The
  benchmark's stack rebuilt `pipeline/` from the checkout but kept the bridge baked into
  `ifssim-dv_pipeline_stack`, however old. After #875 grew the sensor frame, a stack image
  from before it read the sim's stream out of step: the pipeline got IMU, wheel speeds and
  steering at a few Hz, and acceleration runs drifted onto the cones (6 of 12 on this
  Windows PC). `ros2/src` is now copied into the stack like `pipeline/` and rebuilt when it
  changes (about a minute the first time).
- **The bridge refuses a sim whose sensor frame isn't its own.** The sensor stream has no
  length prefix, so a bridge and a sim plugin from commits with different frame sizes (as
  across #875) read every frame after the first out of step, dropped them on the bad magic
  and published about 1 in 47: the car drove badly and nothing said why. The bridge now
  measures the sim's frame size from the stream when it connects and when a frame is out of
  step. On a mismatch it logs both sizes and how to fix it, every 10 s, and publishes
  nothing from that sim; on a glitch it finds the next frame instead of staying out of step.
- **On Windows, the Benchmarks page starts the worker itself.** Start worker and the
  machine check (Setup) now run `run_spec.py` in WSL through `wsl.exe`, instead of asking
  you to start the worker from a WSL terminal.
- **Benchmark runs queued on Windows now reach the sim.** The worker runs in WSL, where
  127.0.0.1 isn't Windows in WSL's default NAT mode. Without `--sim`, a mission benchmark
  run from WSL now uses WSL's gateway (Windows) when only it answers on port 41451.
- **LiDAR range noise is applied in centimetres.** settings.json gives `RangeNoiseStd` in metres and the
  sensor works in cm, but the ×100 was missing, so the 3 cm σ ran as 0.3 mm: sim clouds were
  effectively noise-free.
- **The rig check called Docker ready when it couldn't reach the daemon**: `docker info
  --format` exits 0 then, with no server version. Only a version counts as ready now.

- **On Windows, tracks load from the repository after START.** START runs `docker compose`
  through cmd.exe, which doesn't set `PWD`, so the backend's `UE5_TRACKS_DIR` came out as
  `/Content/tracks`: the sim fell back to its own copy of a track, and couldn't load one that
  only the repository has. START now sets `PWD` to the compose folder.

- **The local benchmark queue works with Docker Desktop.** What Mission Control queued was root's
  with no write access for others, as Docker Desktop shows every folder of the mount as root's,
  so a worker started in WSL failed writing the job's state (`Permission denied`). With no
  owner to give them to, the queue's folders and files now get the permissions of the folder above.

- **The sim builds on Windows again.** MSVC refused `FSDSDaylight.cpp` (#810): it put the
  sun's `uint32` bitfield `bAtmosphereSunLight` into a `bool` in a brace initialiser, a
  narrowing conversion (C2397) the Linux build accepts.

- **Loading a built-in track no longer rewrites it.** Mission Control centred every
  track on the origin as it loaded it, rewriting the file in place, so loading
  `characterisation`, `acceleration` (and its world sidecar) or `skidpad` changed files
  under version control. Built-in tracks now load as they are: they fit the floor, and
  acceleration's start line stays on the Montmeló world's origin.

- **START brings up the stack on Linux.** The menu's commands ran in the engine's
  folder instead of the repository, so `docker compose` found no compose file
  ("docker compose failed: exit status 14"); and Mission Control's backend couldn't
  resolve `host.docker.internal`, so it never saw the sim and START waited until it
  timed out.

- **Trackdrive's mission timeout is 1300 s instead of 2400 s** (`tools/sim_benchmark/missions.yaml`): the slowest measured 10-lap finish was 1054.7 s, so a run that never finishes no longer holds the GPU box for 40 minutes.
- **The mission benchmark ends a run as soon as the car goes to AS Emergency** instead of waiting out `timeout_s` (2400 s for trackdrive). The run's outcome is `emergency`, with `emergency_at_s` in the manifest, `race/emergency` and `race/emergency_at_s` in the results, and the usual laps, telemetry and events. Mission Control's `/api/event/state` now reports `as_state` (`/assi/state`) and `dv_status` (`/dv/status`). An AS Emergency only ends the run after the car was seen driving in it, so a state latched from the previous run does not.
- **`run_mission_benchmark --pipeline-on latte_panda` starts the bridge again.** The bridge-only
  container skips the image's entrypoint, so `ros2 launch` couldn't find `ifssim_bridge`. The launch
  now adds `fs_msgs`, `ifssim_bridge` and `dv_msgs` to `AMENT_PREFIX_PATH`, as the entrypoint does.
- **LiDAR clouds no longer carry points from two scans earlier.** On 40–50 % of scans the GPU LiDAR
  read its readback slot before the render thread had queued the new copy, so it returned that slot's
  previous scan (200 ms old) stamped with the new capture time. At 12 m/s SLAM placed those cones 2.4 m
  ahead and spawned a ghost row, which bent the acceleration path. Readiness is now checked on the
  render thread, after the copy is queued.
- **The pipeline stack image clusters cones the way the car does.** It was
  missing the `dbscan` package, so cone detection's default cluster backend
  (`pypi`) fell back to grid/sklearn in every sim run, sim check and
  benchmark. The image now installs it, as the pipeline's own CI does.

- **Mission benchmarks on a snap-installed Docker.** The benchmark copied the
  pipeline into `/tmp` and mounted the copy into its stack, but snap's Docker
  has a `/tmp` of its own and mounts such a folder as an empty one: the stack
  built nothing and stopped with "package 'bringup' not found". The copy now
  sits next to the run's results.

### Changed
- **Strut damping 0.7 and road level 4.5e-4, fitted together to the car.** Chaos caps the damping ratio at 1.0, so the 1.5 in `settings.json` was critical damping, and the body moved 1.3-2x the car at 9-12.5 m/s (2026-09-20 manual bag). A sweep of damping 1.0/0.7/0.5/0.35 and road level 1/2/3x gave 0.7 with twice the road: at 3-6 m/s within 10 % of the car on average, at 9-12.5 m/s 20-30 % above it (the sim's motion grows faster with speed than the car's, still open). Three times the road drove the car off the acceleration straight.
- **Montmeló's asphalt is a smooth surface, and the road model runs on it.** The terrain carried the LiDAR's 1 m cell means, which scatter about 1 cm around the real road (scanner noise) and were stored in whole centimetres: the car crossed a bump every metre, which shook it at 5-12 Hz at 5-12 m/s (vertical acceleration 1.30 m/s² at 5-15 Hz against the car's 0.66), and it parked rolled 1.76° against the road's 1.35°. The generator now writes the asphalt as a surface fitted to the survey, with heights in mm; its cross-fall matches the raw points to 0.03 % (2.2-2.5 % towards the pits). The car's road model (`RoadRoughness*`) now also runs on track worlds and gives the asphalt its roughness, and its two wheel tracks now share their waves longer than 3 m (`RoadRoughnessCrossWavelength`): drawn independently, they rolled the car at 0.5–3 Hz at 11 m/s about twice as much as the real one, which threw the pipeline off the straight on one acceleration seed.

- **Sim suspension softened to the car's.** The wheels now run 20.2 kN/m per corner, the plant spec's rate from the recorded 2.9–3.0 Hz ride frequency, with no anti-roll bar. Before, they ran 61.3 / 52.5 kN/m front/rear, the workbook's spring rates taken as wheel rates (a 5 Hz ride), plus Chaos's default anti-roll bar that nobody chose. The sim car pitched 0.30° and rolled 0.36° per g. The real car's LiDAR ground plane in the 2026-09-20 manual bag shows about 0.6–0.8° of pitch and 1.5–1.8° of roll per g; the new suspension gives 0.86° and 1.6°. Droop travel is lengthened so the static ride height, and the LiDAR's height above the ground, stay where they were. The shadow load-transfer stiffnesses in `settings.json` follow the same rate.
- **LiDAR mount pitch 8.77° (was 8.6°).** A 60-scan ground fit of the 2026-09-20 car bag puts the Hesai at 8.77° nose-down.

- **The sim check runs on any Linux GPU box, not only `gpu-1080`.**
  `tools/ci/sim_build.sh` and `sim_pr_check.sh` take one folder, `CI_HOME`
  (default `/build/ifssim-ci`, so `gpu-1080` is unchanged), for the shared
  build, the baseline and the owner marker. Without the box's container
  wrapper the check starts the packaged build itself. `tools/ci/README.md`
  says how to run the check on your own machine.

- **The GPU box's sim check keeps its CPU, and its report says when the box was busy.**
  - The box has 8 cores, and the sim (~4 threads) plus the pipeline (~5) already fill them.
  - Every other service there (other CI runners, renders) had the same CPU weight as the sim, so a compile job took CPU from it. The sim fell to 0.6–0.8× real time on the same commit that ran at 0.99× on a quiet box.
  - The check now gives the sim's and the pipeline's containers 8× Docker's default CPU shares (`IFSSIM_SIM_CPU_SHARES`, `BENCH_CPU_SHARES`), about 3× the weight of the other services.
  - It skips viz_relay (`DV_VIZ_RELAY=false`), which only draws in the sim's window.
  - Each mission run records `box/cpu_wait` (Linux CPU pressure) and `box/load1`, and the report shows the CPU wait next to the sim speed.
  - Off the GPU box nothing changes.
- **LiDAR noise follows the car's Hesai.** Range σ now grows with range and on dark surfaces
  (1.2 cm + 0.0056 cm/m²·r², ×(0.2/ρ)^0.8), returns at depth edges sometimes land between the two
  surfaces, and intensity jitters by 14 %, all fitted to a parked manual car bag. New settings:
  `RangeNoiseRangeCoeff`, `RangeNoiseRefReflectance`, `RangeNoiseReflectanceExp`, `EdgeOutlierRate`,
  `IntensityNoise` (0 = the old flat Gaussian).
- **The sim IMU now publishes like the car's.** `/imu` carries 400 distinct samples per sim second, each stamped with its own sim time, instead of one sample per ~60 Hz tick repeated about 7 times with +1 ns stamps. The accelerometer refreshes at 100 Hz and holds in between (uDV's ACC_CONF), readings are quantised and clamped to uDV's ±6 g / ±2000 °/s settings, white noise is per axis from raw BMI088 logs, and each session draws a turn-on gyro/accel offset that is not removed, as on the car. The sensor frame gains `imu_timestamp` (188 bytes): the plugin and the bridge must be updated together. `tools/scenario_runner/verify_determinism.py` pairs `/imu` with ground truth on the ticks where the two grids meet.

- **The LiDAR is mounted like the car's: 8.6° down, ~1.03 m above the ground.** Measured from a manual
  car bag. The sim mounted it level, so a third of its beams saw sky and the ground started at ~5.3 m
  (car: ~3 m). The LiDAR now reads `Roll`/`Pitch`/`Yaw` from settings.json (CPU and GPU paths); points
  stay in the vehicle frame.
- **Regen power cap raised from 6 kW to 11 kW** (`MaxRegenPower`). Regen is
  the car's only service brake, and above ~2 m/s this cap sets how hard it can
  brake. 11 kW is the IFS-08 pack's charge limit: 95s6p Sony VTC6 cells at
  their 5 A maximum continuous charge, 30 A at ~370 V. The old 6 kW was about
  their 3 A standard charge. Braking at 10 m/s goes from ~2.5 to ~4.4 m/s².
  The car overshot corners at 8–12 m/s in the speed sweep because of it.
  `settings.json`, the C++ defaults, `matlab/plant/ifssim_params.m` and
  `docs/REFERENCE.md` all carry the new value.

- **Longitudinal plant uses the settings it already had.** Rolling resistance
  (`RollingResistance`, Crr 0.020) is now applied to the Chaos car; Chaos has
  none of its own, so a coasting car only slowed from drag. Drive and regen
  use `DrivetrainEfficiency` from settings instead of a hardcoded 0.92, and
  regen divides by it (losses make the wheel give up more torque, not less).
  The EMRAX drive power cap is `MotorMaxPower` (80 kW) instead of the 100 kW
  datasheet figure. EBS torque is sized like the MATLAB plant,
  `EbsGripMultiple × TireMu × Fz_static × r` ≈ 286 N·m/wheel, instead of the
  Chaos default 3000 N·m, with an optional `EbsFillTime` ramp (default 0).

- **The car copy of a bag is made on demand.** Every recorded run used to
  also get a `<name>_carparity` bag (LiDAR+IMU only, what the real car
  replays on its test stand, `tools/lift_to_car.sh`): ~0.8 GB more written
  per lap and most of the ~2 minutes saving took. `IFSSIM_BAG_CAR_PARITY`
  now defaults to 0. The sim's Bags page has a **Car copy** button for a bag
  without one (about a minute a lap), backed by `POST
  /api/bags/<name>/car_parity` (GET for its state), which converts the bag
  from the bags folder inside the stack. Set `IFSSIM_BAG_CAR_PARITY=1` to
  make it after every recording as before.
- **Recording a bag no longer freezes the stack (Docker Desktop).** A new
  one-shot compose service, `docker_vm_tuning`, runs before
  `dv_pipeline_stack` and makes Docker Desktop's VM write data out in small,
  frequent steps (`vm.dirty_background_bytes` 32 MB, expire 2 s). With the
  Linux defaults, a recording's ~16 MB/s came out as a 250-290 MB burst every
  ~15 s, and a burst could freeze the whole stack for 0.5-1.7 s, so the
  pipeline watchdog stopped 2 of 3 recorded laps. With it, 0 of 3. It only
  acts in Docker Desktop's VM (WSL2 or LinuxKit kernel); on a Linux host it
  does nothing, as these settings would be the machine's own.
- **The HUD shows the car's speed during a bag replay.** The replayed car
  moves with its physics off, so its speed read 0 km/h. The HUD now shows
  the recorded car's speed, measured from how far it moves over half a
  second, with "replay" beside it.
- **`/lidar_points/viz` is off by default** (`LIDAR_VIZ_DECIMATION=0` in
  docker-compose.yml, was 4). The quarter-density LiDAR copy for browser
  visualisers was 18 % of a recorded bag, and with it on, recording made
  SLAM pause past the pipeline watchdog's 0.6 s budget (829 ms measured on
  stress_brake_hairpin_75m; 200 ms with it off), so recorded runs got
  stopped. The sim's pipeline view doesn't use it. The four `lichtblick/`
  layouts that showed it (pipeline, racing_dashboard, slam_debug,
  clean_bag_replay) now show `/lidar_points/ground`, the pipeline's cropped
  cloud (~15k points a scan, in `base_link`, the same colouring), as
  onboard_live already did: foxglove_bridge's whitelist doesn't pass the full
  `/lidar_points`, and the ground cloud is in recorded bags too.
  `LIDAR_VIZ_DECIMATION=4 docker compose up -d dv_pipeline_stack` brings the
  whole-scene copy back.
- **Autonomous runs drive again after a watchdog stop.** When the pipeline's
  watchdog (or anything else through `/force_ebs`) braked the car, the bridge
  latched EBS and dropped every control command until `/signal/ebs_reset`,
  which the sim supervisor published only when it activated, at stack start.
  Every later run sat at the start line, armed but never moving, until the
  stack was restarted. The supervisor now also releases the latch when a new
  mission is armed (AS off → ready), as the car's uDV does.
- **A recorded bag is saved in the background.** After a run with Record a
  bag, Mission Control copied the bag out of the pipeline's container while
  holding its state lock, so every other request (the run's state, the next
  START) waited until it was done: about 3 minutes for a 60 s autocross lap
  (a 1.1 GB bag and its 0.8 GB car-parity copy). The copy now runs in its own
  thread; `bag_state` reads `saving` until it's done. The archive is also
  extracted as it streams, into a hidden `.<bag>.partial` folder renamed when
  complete: on Windows each byte crosses the slow `./bags` bind mount once
  (it was written there as a tar, read back and written again), an interrupted copy no longer leaves a multi-GB
  `bag_pull_*.tar` behind, and the sim's Bags page never lists a half-copied
  bag.
- **Clearer Track editor settings.** The random track's fields are named by
  what they do to the loop, measured over many seeds: SIZE (M) (was max
  size; the loop fills the square, so it sets the lap length, about 2.8 m
  per metre; default now 140, ~390 m, inside FS's 200-500 m), BENDS (was
  points; more is twistier) and COMPLEXITY (was regions; only matters below
  ~30). The TRACK fields are WIDTH, CONE GAP and IN CORNERS, with a hint
  line, and SEED moved to TEST SECTIONS, the only thing it affects.
- **Bags in the menu, and replaying one in the sim.** A Bags page lists the
  runs recorded with Record a bag (the repo's bags folder, as the backend
  copies them out of the stack): event, track, date and size, with Delete
  (and its _carparity copy), Open the folder and Replay in the sim. Replay
  loads the bag's track and moves the car along the recorded ground truth
  (physics off) while the pipeline view draws what the pipeline saw at each
  moment; Esc stops it, and the menu comes back to Bags when it ends. The
  bag plays inside the stack (`ros2 bag play /host_bags/<name>`): the stack
  now mounts ./bags read-only at /host_bags (recording still writes to its
  volume), and START's `docker compose up -d` recreates an older stack once
  to get it. A second container on the host network can't be used: it
  doesn't share the stack's /dev/shm, so Fast DDS discovers it but never
  delivers. viz_relay forwards the bag's /testing_only/odom (renamed
  /replay/odom so the live bridge's doesn't mix in) 30 times a second, and
  now subscribes best-effort (it matches reliable and best-effort
  publishers; /Conos_full stays reliable).

- **Logs in the menu.** A Logs page shows what the stack prints, the
  pipeline's nodes or Mission Control's backend (the last 1500 lines of
  `docker compose logs`), newest at the bottom, with a filter, Problems only
  (errors, warnings, tracebacks, EBS), Live (every 3 s while the page is up)
  and Save to a file (Documents\IFSSIM\Logs). The text can be selected and
  copied. No terminal needed to see why the pipeline stopped.

- **The pipeline view: what the pipeline sees, drawn over the track.** During
  an autonomous run the sim draws, on the real track, this scan's detected
  cones (magenta), the SLAM cone map (white rings), where SLAM puts the car
  (pink arrow), the planned path (green) and the planner's cone chains (blue,
  yellow). The map frame is anchored on where the car really stood when SLAM
  started, so drift shows as the map sliding off the real cones. On or off
  from the box over the run (Esc), saved. A new node in the stack,
  `viz_relay` (ros2/src/sim_supervisor), subscribes to `/Conos_raw`,
  `/Conos_full`, `/slam/pose`, `/Path` and `/path_planning/debug` and sends
  a summary ten times a second on a `streamViz` connection to the sim's RPC
  port. Lines only: no collision and hidden from scene captures, so neither
  the LiDAR nor the cameras see them. Replaces Lichtblick for watching a run.

- **The sim shows how close to real time it runs.** Every frame is a fixed
  1/60 s of simulation, so a PC that can't draw 60 frames a second slows the
  simulation down, and the pipeline, which computes in real time, gets more
  time per simulated second than on the car. The HUD has a "Real time" line:
  simulated seconds per real second over the last two seconds, and the frame
  rate, orange below 0.95 and red below 0.8. `getSimStatus` reports it
  (`real_time_factor`, `real_fps`), and each mission benchmark run records
  `race/real_time_factor` with `race/real_time_ok` (0 below 0.95: its timing
  results don't hold).
- **What only the Tab panel did is in the menu.** Track editor: OR START
  FROM A RANDOM TRACK (points, regions, max size): the random generator's
  loop lands on the canvas as an unsaved drawing, to edit, check and save
  like any drawn track (new backend `POST /api/track/random_spec`, nothing
  written). Drive: Delete this track
  (a second click confirms; official event tracks and the stress library
  say why they can't be deleted instead) under the track list, RECORDING (No bag / Record a
  bag) and SCORING (the reference time T_best, saved per event and track)
  for an autonomous run. Settings, HUD: Basic or Detailed, which adds the
  motor's regen and the car's position and heading. The box over an
  autonomous run: RES (stop the car / release) and Pause the sim. The end of
  an autonomous run and the Results page: Mission Control's FS score (the
  time with the cone and off-course penalties, and the points against a
  reference time). Results: the session log, and Save it to a file
  (Documents/IFSSIM/SessionLogs). When the car is stopped during an
  autonomous run (RES, or the pipeline's own watchdog or a failure), the
  menu ends the run with a RUN STOPPED box, instead of still saying the
  pipeline drives. START waits up to 7 minutes for the previous session to
  stop: the backend copies a recorded bag out first (four minutes for an
  870 MB one here).
- **The sim updates itself from GitHub Releases (Windows).** Settings,
  UPDATES: Builds Stable (tagged releases, the default) or Latest (the
  rolling `latest-dev` pre-release), this build, Check now, Update and
  restart, Back to the previous build; the main menu says when a newer build
  is out. No sign-in (the repo is public; if GitHub refuses a check it
  uses git's GitHub login, or `IFSSIM_GITHUB_TOKEN`), downloads the zip, and a
  PowerShell helper checks its `.sha256`, unzips it, keeps the old folder as
  `<folder>-previous` and restarts the sim. `package_windows.sh` writes
  `build.json` (version, commit, commit time) next to the exe, and
  `tools/publish_build.sh stable|latest` publishes this OS's build: the
  bench PC's Linux build creates each release, and whoever has the sim on
  Windows or macOS adds theirs, by hand or from a runner. The sim
  also compares the team's code with its own commit (Settings, PIPELINE
  CODE): when the copy is older, clean and on `dev`, Bring the stack in step
  fast-forwards it and rebuilds; the pipeline submodule moves with it only
  when untouched (no branch, no changes), so pipeline work is never moved.
  Otherwise it only warns.
- **Pipeline edits run on the next START; Rebuild pipeline in Settings.**
  START copies the pipeline's source from the team's code into the running
  container before every run (the folders `compose watch` syncs, as
  `docker compose config` resolves them), so a Python edit runs without
  `tools/compose-up-and-watch.sh`, and the container's copy can't go stale
  after a rebuild. Settings, PIPELINE CODE, Rebuild pipeline builds the
  pipeline and backend images and recreates their containers (as
  `tools/refresh-bridge.sh`), for C++, messages, launch files and setup.py,
  or after a git pull, with its progress shown there.
- **A sim from the build zip sets up the pipeline itself (Windows).** When
  START with Autonomous can't find the team's code, it asks: Get it (into
  Documents\IFSSIM-repo, asked of Windows so a Spanish or moved Documents is
  found (Documents\IFSSIM holds the sim's session logs),
  or the home folder when Documents is in OneDrive), Somewhere else, or I have
  it. It installs git with winget if needed, clones the repo with its
  pipeline submodule (Git Credential Manager opens the browser for the GitHub
  login; Git LFS assets skipped), builds the pipeline and backend images the
  first time, and says when Docker Desktop's host networking is off. The
  folder is remembered, and Settings, PIPELINE CODE changes it. See
  docs/TEAM_SETUP.md. docker-compose.yml now names its project `ifssim`, so
  the containers keep their names (which the backend uses to find the
  pipeline's) in a folder called anything else. Two fixes found on the way:
  the menu's calls to the backend no longer fail after 30 s of waiting (the
  engine's default activity timeout; a fresh pipeline's first start took 2
  min 22 s here), and Docker Desktop is started from the user's home, not the
  sim's folder, which it kept open and so blocked the next build or update.
- **START brings up the Docker stack when it isn't running.** START with
  Autonomous used to stop at "the backend isn't reachable". Now, when nothing
  answers, it runs `docker compose up -d dv_pipeline_stack
  mission_control_backend` from the repo (only the services START needs, each
  built only when its image is missing), opening Docker Desktop first, hidden, if its engine is down
  (Windows, macOS; on Linux it says to start the service). It waits until the
  backend sees the sim and starts the run, showing each step under START.
  From Docker closed to the car driving took about a minute here.
- **Graphics settings in the menu.** Settings, Graphics: Quality (Low, the
  sim's settings so far, Medium or High), Resolution (25% to 100%), the 3D
  view Shown or Hidden while the pipeline drives (the HUD stays), and Find
  the best for this PC, which tries each from the best looking down and keeps
  the first that leaves the GPU a quarter of each 1/60 s frame. They only
  change the view you watch: the LiDAR's scans were checked to stay the same
  at every setting. The view and the LiDAR each cost about half of the sim's
  GPU work, and the view most of its CPU. See docs/sim_timing.md.
- **An autonomous run starts and stops from the menu.** START with Autonomous
  now does what the Mission Control panel did: it stops any session, loads the
  track picked on the Drive page through the backend (cones, the car on the
  start gate, the referee cleared) and starts the event's mission (Trackdrive
  with its laps), showing each step under START. Before, it only opened the
  panel, so the car and cones stayed where the last run left them. Esc during
  the run opens a box over it (the pipeline keeps driving) with Restart run
  and Main menu, which stop the session; when the referee ends the run, the
  results box shows it and the Results page keeps it, marked autonomous. The
  Tab panel stays for engineers.
- **Slow motion for the pipeline's sessions.** A TIMING choice on the Drive
  page (with Autonomous): Real time, for testing the car's computer, or
  0.5x, 0.25x, 0.1x, for comparing algorithms. In slow motion the sim spaces
  its frames out so the pipeline gets 2, 4 or 10 times its real time per
  simulated second; every frame is the same physics step and the sensors run
  on simulation time, so nothing else changes. It applies only while the
  pipeline drives. Also `"Timing": {"SpeedFactor"}` in settings.json, the
  `setSpeedFactor` RPC, and the mission benchmark's `--speed-factor`. The
  bridge holds its two wall-timer topics (the LWS steering sensor,
  `/tire_loads`) to their rate in simulation time, so they don't repeat in
  slow motion, and the sim's RPC sensor stream now sends 400 frames per
  simulated second rather than per real second (the same frames at real
  time; in slow motion it had sent the pipeline four times its IMU, GPS and
  odometry per simulated second). An autocross lap the pipeline drove in
  173.3 s at real time took 173.4 s at 0.25x, both with no cones down. See
  docs/sim_timing.md.
- **The menu costs less in the background.** While the menu is up and nothing
  drives, the sim draws 30 frames a second (Settings, Performance: 60, 30 or
  15, kept between launches), and 5 while its window is minimised. On the main
  menu the sim took about 16% of a 12-thread CPU and half a GTX 1660 SUPER,
  minimised or not. Runs always go at full rate, and so does an autonomous
  session with the menu up over it.

- **Parking lot A is fenced in, and its tracks get clutter of their own.** Tyre
  walls line the long edges of the lot (bins and bollards in their gaps) and a
  new `fence` class, a steel crowd barrier, the short ones. The south sidewalk,
  now 20 cm tall and still LiDAR-only, runs right along the lot in plain view
  of the LiDAR (a second flat plane for the ground fit), with the barriers
  behind it, so the car still meets something solid. Each venue track's sidecar also gets tyre walls, bollards, bins,
  spare cones and timing tripods 0.5–3 m from its cones, on the lot, from the
  track's seed (profile `venue_clutter`); the Drive map draws them. See
  docs/venues.md.
- **A venue's track always loads its surroundings,** even with
  `"Environment": {"Enabled": false}` in settings.json (the default): the
  plugin recognises a venue's sidecar by its profile, `venue_<venue>`. Every
  other sidecar still waits for `Enabled`, and tracks without one are
  unchanged.

- **The menu's Location is a dropdown, and the track list groups by venue.**
  Drive and the Track editor pick the venue from one dropdown (with each
  venue's track count on Drive), so more venues don't push the page down. On
  Anywhere, Drive lists the open floor's tracks first, then each venue's under
  its name; a search box filters the list once it is long.
- **Autocross lists open tracks.** One timed run from the start gate to the
  finish gate, as the referee already timed them; Trackdrive still needs a loop.
- **Practice is manual only.** The Autonomous button is hidden while Practice
  is picked: Mission Control has no practice mission.

- **`dv_pipeline_stack` now compiles C++ packages as Release.** The
  image's `colcon build` had no `CMAKE_BUILD_TYPE`, so CMake left
  optimization off for any package that didn't hardcode its own.
  Matches CI and `mission_control_backend`'s Dockerfile.

### Added

- **Realistic world assets.** Worlds are drawn with CC0 scanned materials
  (asphalt, concrete, grass, steel, plastic) and props modelled in Blender to
  real dimensions: grandstand seats, handrails, roof columns, catch-fence
  posts, generic advertising boards, pit-garage fronts, a start gantry and
  marshal posts. Props are instanced with LODs and have no collision.
  `tools/assetgen` regenerates everything (docs/world_assets.md). A world can
  place props by name with a new `props` list.

- **Start lights.** A world's start gantry lights red at `AS_READY` and goes
  out at GO. The ROS bridge forwards `/assi/state` to a new `setStartLights`
  RPC; `getEnvironment` reports `world.start_lights`.

- **`showcase` rendering preset.** Full resolution, epic scalability and Lumen
  for demos and renders: `-showcase` on the command line or
  `FSDS.Quality showcase`. It brings physically based daylight: the sun
  where it stands during the event, a real-time sky light and fixed
  exposure (`fsds.Daylight.Exposure`). `FSDS.Shot` takes a high-resolution
  screenshot once lighting has settled. `getSimStatus` reports `quality`;
  the default `sim` preset is unchanged (docs/rendering_presets.md).

- **Montmeló main straight world.** The acceleration event runs on the real
  Circuit de Barcelona-Catalunya straight: measured terrain (it falls 7 m towards turn 1), the 20 m track with
  its cross-fall, start and finish lines, pit lane, pit wall and fences, pit
  building and main grandstand, all LiDAR-visible. Built at runtime from
  ICGC LiDAR (CC BY 4.0) and OpenStreetMap (ODbL) data by `tools/worldgen`.
  Worlds are a new sidecar key (`"world"`) and format (`ifssim-world/1`);
  they load whatever `Environment.Enabled` says, and replace the level's flat
  floor while loaded. See `docs/worlds.md`.
- **Trees and buildings around the Montmeló straight.** From the same LiDAR:
  775 trees (pine and broadleaf models, scaled to each tree), 43 more
  buildings, footbridges included, and the four open grandstands opposite
  the pits. The ground carries on to the horizon. World format: optional
  `trees`, and building `yaw_deg`, `base_z` and `garages`; a grandstand's
  roof is optional. `FSDS.View` places a free camera for renders. The
  showcase preset drops its height fog, which drew a dark band at the
  horizon. Needs a UE recompile.
- **Acceleration always runs on the Montmeló straight.** `acceleration.csv`
  now has the sidecar that loads the `montmelo_straight` world, so Mission
  Control, the benchmark and the sim check's deciding acceleration runs all
  drive the real straight; there is no separate Montmeló track or mission. The
  car characterisation drives the same cones on flat ground
  (`characterisation.csv`), since its turns need open space beside the
  start.
- **Frame-time log.** Every 5 s the sim logs `FSDS Frame:` with the mean
  and worst game-thread, render-thread, RHI and GPU time per frame (the
  `stat unit` numbers), so a run below real time shows which one is the
  limit (docs/rendering_presets.md). Needs a UE recompile.
- **Montmeló surfaces and markings from the aerial photo.** Measured on the
  ICGC orthophoto (CC BY 4.0): the track is 13.35 m of asphalt with dry-grass
  verges (it was 20 m of asphalt), the finish line is at −127 m, and the grid,
  the two extra transverse lines, the pit-lane lines, red band and green
  verges, and the pit exit are painted where they are. Road paint is worn
  into the asphalt grain (white, yellow, red, green). A wear map (`wear.u8`)
  darkens the rubbered line left of centre by the measured 14 %. The pit
  building has its canopy and every third garage open (`GarageBayOpen`);
  both roofs carry their panels; the grandstand roof has galvanised sheet,
  rafters and purlins underneath. World format: optional `wear`, line
  `end_width_m` and colours `red`/`green`, building `canopy_m` and
  `roof_panels`, grandstand `roof_panels`. From a ground-level photo at the
  start line: the start gantry is rebuilt to the real one's shape (deeper
  truss at 5 m, five columns of four lamps, camera mast, pit-side board) and
  the catch fences are raised to 2.8 m (pit wall) and 2.1 m (grandstand
  side). Needs a UE recompile.
- **Car characterisation in the sim check.** `tools/characterise` drives the car
  with scripted inputs (no pipeline) before the missions and checks it against
  `settings.json`: full-lock radius both ways, steering linearity and low-speed
  yaw gain and the solver's wheelbase (from the sim log) fail the check; launch, coast-down and EBS stop are reported. Switch
  it in `tools/ci/sim_check.json` (`characterisation`).
- **Cone hits are diagnostic in the sim check.** The referee records each cone it counts (time, cone, colour, place, displacement or tip, car position and speed) in `getRefereeState` `doo_events`; the benchmark writes them to `events.csv` as `doo` rows, and the report adds a tightest-corner column and a cone-hit table. Cones tipped over 45 degrees now count even if they did not move 15 cm. `gen_tracks.py` rejects random tracks with a centreline corner under 5 m (`--min-radius`, `GEN_MIN_RADIUS_M`), tighter than the car can turn. Needs a UE recompile.
- **Constants guard test (`tools/tests/test_constants_guard.py`).** Fails when a vehicle constant hardcoded in a tool, test or `docs/REFERENCE.md` drifts from `settings.json`. Also fixes the stale values it found: `circle_test.py` and `track_driver.py` now read wheelbase and steer lock from `settings.json` (were 1.60 m / 22.4°), the benchmark's normalized-steering scale is 18.2° (0.31765 rad, was 0.5), and `REFERENCE.md` / `test_vehicle_physics.py` use the current wheel radius, mass and aero values.

- **Venues in the menu.** The Drive page has a Location row (Anywhere, or a
  venue) that lists only that venue's tracks, and its map draws the lot and
  everything around the cones. In the Track editor, pick a venue to draw on
  it: the lot and its props sit behind the drawing, cones off the lot are an
  error while you draw, and the track is saved as `<venue>__<name>` with its
  environment sidecar written by the backend at the same time (and deleted
  with it). See docs/venues.md.
- **A front-end menu: the sim opens on it.** Pick the event (Acceleration,
  Skidpad, Autocross, Trackdrive with laps, or Practice), then a track that
  suits it (a gridded top-down map of its cones, in metres), and who drives,
  then START. Practice takes any track, open test tracks included, and has no
  lap target. A manual run needs only the sim, no Docker:
  the menu loads the track with `loadTrack`'s own code and hands the car to the
  keyboard. Esc pauses (Resume, Restart run, Main menu); when the referee ends
  the run, a results box shows its laps and cones, and the Results page keeps
  every manual run since the sim started. Autonomous opens Mission Control,
  where the pipeline's session starts as before. The menu stays out of the way
  of RPC sessions: it is off with `-NoMenu`, `-RenderOffscreen` or
  `"Menu": {"Enabled": false}`, and closes when a client loads a track or resets
  the scenario. The Mission Control panel (Tab) stays, for engineers.
- **A Track editor in the menu.** Draws tracks in the sim, as the web UI's Draw
  Track does and through the same track creator (tools/envgen, via Mission
  Control's backend): click points or draw freehand, see the cones, both cone
  lines, the start pose and every FS rule issue live, add test sections, save,
  and Test drive the track in Practice. Drawn tracks reopen for editing.
- **Telemetry in the in-sim Mission Control panel.** A Telemetry tab with the
  car's live state read straight from the sim: speed, motor rpm, pedals,
  steering, who is driving, position and heading, and the motor's regen (torque
  and power absorbed, torque available, and whether the power or the torque cap
  binds). The web UI's regen gauges have always read 0: the sim never sent them.
- **Tracks in the in-sim Mission Control panel.** A Tracks tab with the web UI's
  track manager: the list with cone counts, the selected track's preview, Load,
  Delete (confirmed with a second click; not for built-in tracks), and Generate a
  random track with the web UI's fields and defaults.
- **Scoring in the in-sim Mission Control panel.** A Scoring tab with the web
  UI's view: score, elapsed, penalties, corrected time, the reference time
  (T_best) and the lap times. Both UIs now show no score until a reference
  time is set: without one the backend compares the run with itself and
  every run got full points (#719). A run faster than the reference now
  scores the maximum instead of more (271/200 before), and a run with no
  completed lap, a total time of 0 or a skidpad with fewer than the four
  timed laps has no score. A reference time of 0 or less is rejected (422 from
  the API, a message in the web UI) instead of being shown next to full points.
- **Tabs and the session log in the in-sim Mission Control panel.** The panel
  (Tab) gets a tab bar: Session, as before, and Log, the web UI's session log
  (newest first, coloured per event type) with Export JSON, which saves to
  `Documents/IFSSIM/SessionLogs` and says where.
- **HUD.** A small overlay in the corner of the sim window shows speed,
  throttle, brake and steering, who is driving (manual or autonomous), an EBS
  badge, and the mission: event, laps, last and best lap, cones down and
  off-course. H hides and shows it; `"HUD": {"Enabled", "Key"}` in
  settings.json; off in headless runs and with `-NoHUD`. See
  `docs/OPERATING.md`.

- **Venues, starting with a parking lot.** A venue is a fixed place several
  tracks share: `Content/tracks/venues/<venue>.venue.json` lists its lot (where
  tracks are drawn) and what stands around it, and `python -m envgen venue`
  checks it and writes each `<venue>__<track>`'s environment sidecar, so the
  plugin builds it like any environment. New prop classes for it: `tree`,
  `lamp_post`, `parked_car`, `bench`, `sidewalk` (LiDAR-only, under the 0.30 m
  rule) and `berm` (an earth bank, until terrain). First venue: `parking_a`,
  80 x 54 m with 144 props and one track. See docs/venues.md.
- **Headless runs.** `python3 -m headless_run` (in `tools/`) starts the sim
  with no window, runs the mission benchmark around it and stops it, once
  (`run`) or on repeat (`loop`), noticing a sim that crashed or never came up.
  `check` tells whether a machine can run the sim offscreen, LiDAR included.
  See `docs/HEADLESS.md`.
- **Mission Control inside the sim.** Press Tab in the sim window for a panel
  that loads a track, starts and stops a session, resets the car and works
  RES, through the same backend as the web UI. When the backend is down it
  can run `docker compose up -d` for you. Configured by a `MissionControl`
  block in `settings.json`; off in headless runs. See
  `docs/OPERATING.md`, "From inside the sim".
- **Trackside props**, the first slice of P2a in `docs/ENVIRONMENT_ROADMAP.md`
  ([#683](https://github.com/isc-fs/IFSSIM/issues/683)): the perception
  stressors the roadmap ranks worst, around any track.
  - `tools/envgen` writes a track's environment sidecar from a seed and a
    profile (`python3 -m envgen env <track>.csv --seed 7 --profile stress`):
    bollards and bins at cone scale, timekeeping tripods beside the timing
    lines, low tyre walls behind the cone line and stacks of spare cones.
    Every prop stays out of the cone corridor and clear of the cones; the
    same seed gives the same file on every platform.
  - The sim builds the sidecar's props when it loads the track, before the
    cones, with the `FSDSProp` collision profile. Each class uses its
    photoreal mesh when one is installed under the git-ignored
    `Content/ThirdParty/Props/` (licensed marketplace assets can't be
    committed to this public repo), and otherwise plain shapes; the tyre
    wall uses the repo's textured tyre stack (`docs/environment_props.md`).
    `getEnvironment` reports what was built, from which mesh, and a hash of
    the transforms.
  - The LiDAR sees each prop's material: rubber, dark plastic, aluminium,
    and a retroreflective band on the bollards, in the reflectance LUT
    (on by default since #702).
  - Mission Control's track recentring moves a track's sidecar with its cones.
  - Only with `"Environment": { "Enabled": true }`; off, the default, builds
    nothing.

- **Track environment sidecars**, the first plumbing step of
  `docs/ENVIRONMENT_ROADMAP.md` ([#660](https://github.com/isc-fs/IFSSIM/issues/660)).
  A track can carry a `<track>.env.json` next to its CSV: the ground extent
  and the trackside props, generated in Python from a seed and a profile
  (`docs/environment_sidecar.md`). The cone spawner loads it before the
  cones, for the boot track and for `loadTrack`; the `loadTrack` reply
  reports `environment` (`off`, `none`, `loaded` or `invalid`), and the new
  `getEnvironment` RPC returns what was loaded. The loader is strict:
  unknown keys and wrongly typed values are errors, and an invalid sidecar
  is not loaded while the track still is. Nothing is spawned yet; that
  comes with the builder in P2a.
  - Off unless `settings.json` sets `"Environment": { "Enabled": true }`.
    With it off, every shipped track's start pose is unchanged to 0.000 mm.
  - `tools/validate_tracks.py` applies the same rules to every sidecar
    under `Content/tracks/` in CI, with unit tests (`tools/tests/`).
  - Packaging copies `*.env.json` next to the track CSVs.
  - Covered by the automation tests `FSDS.Environment.*` and
    `tools/smoke/test_environment.py`.
- **Collision channels for trackside props**, step 1 of
  `docs/ENVIRONMENT_ROADMAP.md` ([#660](https://github.com/isc-fs/IFSSIM/issues/660)),
  with the matrix in `docs/collision_matrix.md`.
  - Two object channels: `FSDSProp`, a solid prop that stops the car and
    the cones, and `FSDSPropLidarOnly`, which has no physics and answers
    only Visibility traces. Both default to Block, so the car, the cones
    and the CPU LiDAR meet them without any profile edits.
  - The car's wheel trace ignores both, so a prop is never ground. Neither
    is `WorldStatic`, so the road probe and the cone snap never take one
    for ground either.
  - A documented `FSDSTerrain` profile for ground.

  Nothing spawns props yet; that comes in P2a. The new
  `validateCollisionMatrix` RPC (`tools/smoke/test_collision_matrix.py`)
  checks every row with the queries the sim itself makes, on flat ground
  and on the 8° ramp. `tools/smoke/lidar_sees_test_props.py` checks the
  default GPU LiDAR: about 1,000-1,200 returns per scan on each prop, and 0
  once they are removed. Driving over the 15 cm LiDAR-only strip at 10 m/s
  leaves height (0.09 cm) and pitch (0.15°) the same as a drive without it.

- **Track creator.** Draw a path, get a real track. `tools/envgen` turns a
  track spec (the drawn control points, width, cone spacing and a seed) into
  the cone CSV the sim loads: a smooth centreline, blue on the left and yellow
  on the right, cones closer together in corners, and a start gate.
  - **Test sections** change one stretch of track, by control point: width,
    spacing, missing cones, wrong colours, misplaced cones. They are seeded,
    so a spec always builds the same cones.
  - **Checked before it reaches the sim:** the FS layout rules (width,
    spacing, longest straight, hairpin diameter, lap length) are warnings,
    because a test track may break them on purpose. A corridor that folds or
    crosses itself is an error, and so is a start gate the sim would read the
    wrong way. `envgen/startpose.py` ports `ComputeStartGatePose` to check
    the second.
  - **Mission Control:** `POST /api/track/preview_spec` builds without
    saving, for an editor to redraw as you draw. `POST /api/track/create`
    saves `<name>.csv` next to the spec it came from (`<name>.track.json`).
    `GET /api/track/{name}/spec` reopens it, and `/api/track/list` marks
    drawn tracks `editable`.
  - **Command line:** `cd tools && python3 -m envgen create my.track.json -o
    ../Content/tracks/my.csv`. `python3 -m envgen startpose <csv>...`
    reports where the sim will spawn the car on any track.
  - **Stress tracks:** shapes too exact to draw by hand, built from geometry
    by `envgen/primitives.py` and committed as `Content/tracks/stress_*.csv`
    (each with its spec, so it reopens in the editor). Constant-radius
    circles (5, 9 both ways, 15, 25 m), a corner that tightens 20 → 6 m and
    the same loop opening, a wide and a tight slalom, five back-to-back
    hairpins, a 75 m straight into a hairpin, plus that hairpin with missing
    cones and the 15 m circle with misplaced ones.
    `python3 -m envgen stress --list` says what each tests; `python3 -m
    envgen stress -o ../Content/tracks` regenerates them, and CI checks the
    committed CSVs still match.
- **Onboard bag replay.** `python tools/sim_benchmark/run_onboard_replay.py results/capture/<bag>` plays a car `manual_` bag through the live pipeline (no sim GT). `--report` records pipeline outputs and writes the HTML summary (detections, odom/SLAM trajectories, cone map, autonomy vs recorded pilot steering). `--live` without `--report` only plays into the nodes — no second bag. `--live` starts `foxglove_bridge` on `ws://localhost:8766` and plays as soon as a WebSocket client is ESTABLISHED on that port (falls back after `--live-wait-s`). Layout `lichtblick/onboard_live.json`: Perception BEV is `/lidar_points/above_ground` (RANSAC outliers only); perspective is `/lidar_points/ground` (full rotated crop). Both sit in the same `base_link` plane as `/Conos_raw`. Clouds and diagnostic Float32s publish only while subscribed, so the 15 k-point rotate is skipped when Lichtblick is not connected.
- **Perception stress metrics** in the offline perception benchmark
  (`tools/sim_benchmark/run_perception_benchmark.py`), the first step of
  `docs/ENVIRONMENT_ROADMAP.md`. It now scores:
  - big-orange classification, using the same height rule that routes cones
    to `/Conos_Orange`;
  - false big oranges per frame, and frames with two or more of them;
  - an offline replay of `control_node`'s permanent stop latch, including
    the trackdrive `/slam/final_lap` gate, reporting whether the car would
    have stopped somewhere that is not a gate;
  - clusters, ground fraction and above-ground points per scan.

  `--reference <run>` reports deltas against a baseline run. The previous
  benchmark discarded the detector's height, so big orange could not be
  scored at all.

- **Mission benchmarks** (`tools/sim_benchmark/run_mission_benchmark.py`,
  defaults in `missions.yaml`). The pipeline drives acceleration, skidpad,
  autocross and trackdrive in the sim, scored by the referee, per track and
  seed, optionally from a seeded random start offset. It starts its own
  pipeline container from the checkout's `pipeline/` (so a job runs its own
  pipeline commit), with parameter overrides merged into the pipeline's
  `params.yaml`. The pipeline runs on this computer (`--pipeline-on
  bench_pc`, so it can be tried without the latte panda) or on the latte
  panda (with the commands that start and stop it there; the container then
  runs only the bridge). In `bench.yaml` as `missions`, so the launcher can
  queue it.
- **Simulator bag benchmarks in one command**
  (`tools/sim_benchmark/run_sim_bag_benchmark.py`). Runs the perception and
  SLAM ground-truth benchmarks on one simulator bag and keeps both results in
  one session folder; `--only` / `--skip` pick benchmarks.
- **Every benchmark run records its code** (`tools/sim_benchmark/run_provenance.py`).
  `make_run_dir` writes `provenance.json` with the IFSSIM and `pipeline`
  commits, the uncommitted changes as `.diff` files, and a label such as
  `a64350a-dirty.3f2c1a9e`, so two runs of the same commit can be told apart.
  Commits no remote has are saved as a git bundle, and the benchmark image is
  recorded with its registry digest.
- **Pipeline parameter overrides** (`tools/sim_benchmark/pipeline_overrides.py`).
  The perception, SLAM and simulator-bag benchmarks take
  `--pipeline-overrides <file.json>` (`cone_detection` config fields,
  `slam_node` ROS parameters), reject misspelled names, and record the values
  in effect in `params/`. A run started from a spec also records the spec
  (`spec.json`, with its `spec_id`).
- **`bench.yaml`**: what the benchmark launcher can run in this repository
  (commands, settings, bag folders, image), with preset run specs in
  `tools/sim_benchmark/specs/`. The launcher itself (`bench-run`, the job
  worker and the web pages) lives in
  [IFS-DV-BENCHWEB](https://github.com/isc-fs/IFS-DV-BENCHWEB) and reads only
  this file.
- The benchmarks accept bags and results outside `tools/sim_benchmark/`
  (`common.DockerPaths`), as the central machine keeps them elsewhere.
- **Perception sanity plots.** The perception benchmark now puts one LiDAR
  scan (`--sanity-scan`, the first by default) through the production cone
  detector with every stage recorded (`tools/sim_benchmark/perception_sanity.py`)
  and writes it as `perception_sanity.json`. IFS-DV-BENCHWEB shows it as three
  charts in a simulator bag's perception section: ground removal, DBSCAN
  clusters with each cluster's gate verdict, and the cone fit against both
  templates. They are for checking by eye what the numeric benchmarks can't
  show. `perception_sanity_plots.py` makes the same plots as a standalone page
  for any bag, including real ones, and `diagnose_cone_shape.py` measures the
  simulator's real cone shape per type. All of them need the ground-at-z=0
  pipeline from
  [IFS09-DV-PIPELINE#14](https://github.com/isc-fs/IFS09-DV-PIPELINE/pull/14).

### Changed

- **Unreal Engine 5.8.** The project, build and packaging scripts and setup
  docs move from 5.7 to 5.8.4. UE 5.7 can't build with Xcode 27 on macOS.
  On a Mac, also run `xcodebuild -downloadComponent MetalToolchain` once.
- **LiDAR per-material reflectance is on by default**
  (`fsds.LidarGPU.StencilEncoder` now defaults to 1). Intensity follows the
  reflectance LUT instead of carrying no material information. No measurable
  frame-rate cost (27 fps, real-time factor 0.45, either way; Mac, UE 5.8).
  Turn it off at startup with
  `-ini:Engine:[ConsoleVariables]:fsds.LidarGPU.StencilEncoder=0` if the
  faint viewport stippling of #488 shows in a packaged build.

- **The sim LiDAR is back on the GPU path at the Hesai ATX's 1.74 M
  points/s**, reverting the 1.0.0 default (`cpu` at 300 k points/s). That
  change assumed the GPU→CPU readback would stall on a discrete GPU over
  PCIe, and that 300 k points/s was still fine for cone detection. Neither
  was measured, and both were wrong. Measured on the Windows dev computer
  (RTX 3080 10 GB) with the same track, the ground-truth driver at 3 m/s
  for 90 s, and the offline perception benchmark:

  | | CPU, 300 k | CPU, 1.74 M | GPU, 1.74 M |
  |---|---|---|---|
  | LiDAR rate | 10.0 Hz | 7.7–8.9 Hz | 10.0 Hz |
  | Cone recall | 87.3% | 97.4% | 97.6% |
  | Precision | 99.98% | 99.64% | 99.98% |
  | Mean / p95 position error | 4.7 / 8.6 cm | 19.5 / 28.4 cm | 4.3 / 6.9 cm |
  | False big oranges (frames with ≥2) | 517 (109) | 0 | 0 |
  | Stop latch fires away from a gate | yes, 30 m in | no | no |

  At 300 k the cones are sparse enough at range that the detector picks the
  big-cone template: 1.7% of small cones at 5–10 m read as big orange,
  rising to 11% at 15–20 m. That is enough to trip `control_node`'s
  permanent stop latch. The CPU path at 1.74 M cannot hold 10 Hz, and
  because each scan is traced while the car moves it places cones 14 cm too
  far forward. On the GPU path the readback took 17 ms median and 34 ms p95,
  and the sim held 60 fps in all three runs. `LidarPath: cpu` stays
  available for comparing the two paths but not for judging perception
  (`docs/ENVIRONMENT_ROADMAP.md`, design rule 11). Not yet measured on a
  weaker GPU.
- **The `pipeline/` submodule now tracks
  [`isc-fs/IFS09-DV-PIPELINE`](https://github.com/isc-fs/IFS09-DV-PIPELINE)**
  instead of the frozen `IFS08-DV-PIPELINE`. 09 was imported with 08's
  full history, so existing pins stay valid. The new pin also brings in
  08's last two PRs: the DBSCAN OOM guard and SLAM fixes
  ([IFS08#112](https://github.com/isc-fs/IFS08-DV-PIPELINE/pull/112)),
  and the ground-aligned `/lidar_points/*` clouds
  ([IFS08#114](https://github.com/isc-fs/IFS08-DV-PIPELINE/pull/114)).
  After pulling, run `git submodule sync --recursive && git submodule
  update --init --recursive`. Otherwise your checkout keeps fetching
  from the old URL.
- **The start pose follows the ground.** `ComputeStartGatePose` used to
  set the car at `HeightOffset + 50` cm, level, whatever was underneath. On
  the 8° test ramp that put the car 15 cm inside the ramp. It now takes Z
  from the ground under the spawn point and pitch/roll from a plane fitted
  to a 4-ray cross ±0.8 m around it, keeping the heading. On the flat floor
  the pose is bit-identical on every shipped track. The cone ground snap
  shares the same trace, which now asks for WorldStatic *objects* (the
  ground) rather than the WorldStatic *channel* (which a cone or the car
  also blocks), over a ±200 m window (`GroundSearchHalfHeightCm`). Cones
  cache where they landed after the snap. Checked by
  `tools/smoke/test_start_pose.py` against a running sim. First C++ step
  of `docs/ENVIRONMENT_ROADMAP.md`.

### Fixed

- **`package_windows.sh` stops when the build fails.** `RunUAT.bat` runs
  under `cmd.exe`, whose exit code doesn't reach bash, so a compile error
  printed `BUILD FAILED` and the script went on to stage and zip the previous
  build's binary as if it were the new one. It now reads UAT's own verdict
  (`AutomationTool exiting with ExitCode=0`) and exits 1 otherwise.
- **`package_windows.sh` keeps the user's `GameUserSettings.ini`.** It copied
  the project's default over it on every package, throwing away what was
  chosen in the sim (the window, the menu's frame rate, the graphics
  settings). It now seeds the file only when there is none.
- **Hidden engine-braking drag removed.** Chaos's engine was set to brake the rear wheels with EngineRPM x 0.05 N.m whenever its own throttle was zero, and the pawn always passes it zero (the EMRAX drives the wheels directly). That was a speed-proportional drag of about 0.085·v m/s², present while driving as well as coasting, and most of the coast-down excess the car characterisation found (1.02 vs 0.31 m/s² at 10 m/s). `EngineBrakeEffect` is now 0, and the startup log warns if it isn't.
- **The sim car kept driving after leaving AS Driving.** The uDV emulator only stopped relaying `/ctrl/cmd`, and the bridge and pawn hold the last command, so an emergency, an e-stop or the end of a run left the car on its last throttle and steering. It now does what the car's firmware does: zeroes the command on leaving Driving or when `/ctrl/cmd` is older than 0.5 s, fires the EBS on AS Emergency, and treats a `/dv/status` heartbeat older than 0.4 s mid-run as an emergency (it was read as idle, with a 1.5 s window). Arming from AS Off releases an EBS latched by the previous run.
- Downforce is applied at the axles where the physics wheels now sit, so the front axle carries the configured 45% of it. Since the wheel placement in #757 it was applied at ±half the wheelbase around the centre of mass, which put 38.8% on the front.
- Full steering lock in the sim is now 18.2° at the road wheel, the measured value and the one the controller assumes (#462). It was 22.4°, so every steering command turned the wheels 1.23x further than the controller intended and the car cut the inside of corners. The bridge's reported `/fsds/steering_angle` uses the same scale.
- The physics wheelbase is now the IFS-08's 1.627 m from `settings.json`, not the 1.18 m between the car mesh's wheel bones. The controller, odometry and SLAM all assume the real car, so the simulated car turned about 1.38x tighter than they predicted and cut the inside of corners. The front/rear weight split is now the configured 43.8% front (it was about 57%), and the track widths come from `settings.json` too. The visible wheels stay at the mesh bones until the mesh is re-rigged.
- **RPC replies with an apostrophe or a control character in a string were
  not valid JSON.** The replies are built by hand, and strings were escaped
  with UE's `ReplaceCharWithEscapedChar`, which writes `'` as `\'` (no JSON
  parser accepts it), or not escaped at all: track and plant names, FMU
  metadata, error text, and request words echoed back in errors. A
  `JsonEscape` helper now escapes every string that goes into a reply.

- **The car could not turn tighter than ~11 m.** Chaos reads a wheel's
  lateral slip graph as a force (it scales the curve by 10000), but the
  Pacejka bake writes a friction coefficient, so every tyre topped out at
  about 140 N sideways whatever its load (a front tyre carries ~520 N). The
  sim now scales each wheel's graph by its load every tick, so lateral force
  is mu(slip) x Fz. Full lock at ~3.3 m/s went from a 12 m to a 3.2 m radius,
  and the stress circles (r5, r9), hairpins, tight slalom and tightening snail
  drive to the end with no cones down (#697).
- **On UE 5.8 the car spun at a quarter of steering lock.** The car's physics
  asset carries a centre-of-mass nudge of 37 cm back and 17 cm down that UE 5.7
  ignored and UE 5.8 applies, which put about 26% of the weight on the front
  wheels instead of about 60%. The sim now clears it, so the centre of mass is
  the one `settings.json` sets, as on 5.7: wheel loads, cornering and turning
  radius measure the same on both engines (#712). New RPC
  `getMassProperties` reports the chassis mass, centre of mass and wheel
  positions in the car's frame.
- **`loadTrack` and `getSettingsPaths` replied with invalid JSON on Windows.**
  The file paths in them went out with bare backslashes; they are escaped
  now, as the error replies already were.

- **A run on an open track now ends at its finish gate, whatever the event.**
  A track with two orange gates, start at one end and finish at the other
  (acceleration, the open stress tracks: slaloms, hairpins), only finished
  under the Acceleration event: under Autocross or Trackdrive the referee waited
  for a second crossing that never came, so an autonomous or benchmark run there
  could only end by timeout. The referee now starts the clock when the car sets
  off and finishes on one pass of the far gate. Loops are unchanged.

- **After a sim restart the car never moved.** When the sim stopped, the
  bridge reconnected its sensor streams at once, but its command connection
  only failed a moment later, on its next send, and nothing reconnected it:
  every control command after that was dropped without a log line, while
  perception, planning and control ran normally. It hit every run after the
  first against a running `dv_pipeline_stack` (restarting the game, or the
  headless runner's fresh sim per run). The bridge now checks its command
  connection once a second and replaces it when it is down or when the
  sensor stream shows a new sim session.
- **Shipped tracks had blue on the car's right, or a start heading decided by centimetres.**
  The CSV frame is right-handed (+y is left of +x), and the CSV → UE → ROS
  chain is a pure rotation, so a cone's side in the CSV is its side in the sim
  and in ROS.
  - `acceleration.csv` and `skidpad.csv` were mirrored (blue on the right).
    Colours are swapped.
  - On the four `track_20260404_*` loops, the sim picks forward from the four
    cones nearest the gate. Two of them sat behind the gate and two ahead, so
    the heading came down to a few centimetres. 25 and 26 spawned facing −x,
    with blue on the right. Each loop now has the `tools/envgen` start zone:
    pairs at +2.0 m and +3.5 m, nothing within 5 m behind. All four face +x,
    the direction they were drawn in, with blue on the left. sim_benchmark
    baselines on these tracks will shift.
  - `tools/validate_tracks.py` (the CI `tracks` job) now runs the
    `ComputeStartGatePose` port (`tools/envgen/startpose.py`, from #671).
    It fails a track if the nearest blue cones ahead of the gate are not left
    of the nearest yellow ones, or if the four cones that pick a loop's
    heading average less than 0.5 m ahead of the gate, also when a slightly
    farther cone could swap in. Comparing blue with yellow, not with the
    heading, keeps starts on tight curves (the `stress_circle_*` tracks)
    passing.
- **Skidpad spawned the car 90° off (needs a UE recompile).** On a one-gate
  track `ComputeStartGatePose` took PCA's smaller-variance axis as forward.
  Skidpad's gate is 4 m along the lane and 3 m across it, so that axis was
  cross-track. It now uses the FS rule on every one-gate track: forward is
  the gate axis more perpendicular to the offset from the 2 nearest yellow
  cones to the 2 nearest blue cones (within 8 m), signed so blue is on the
  car's left. The 4-nearest-cones sign test is kept only for tracks without
  both colours near the gate. Skidpad now spawns at (12, 0) facing +x. Loops
  keep their gate axis, and no longer depend on how the cones are spaced
  around the gate. `tools/envgen/startpose.py` carries the same change. The
  validator no longer exempts skidpad, and also fails a one-gate track whose
  yellow-to-blue offset is more than 35° off square to the gate.
- **The sim's EBS reset reaches the bridge.** `sim_supervisor` published
  `/signal/ebs_reset` before its lifecycle activated, and a lifecycle
  publisher drops messages until then, so the reset never went out. An EBS
  latched in a previous run could keep blocking every control command. It is
  now published right after activation. Fix by @sjrom47 from #614.
- **Bag recordings include the LiDAR again.** `tools/record_bag.sh` still
  recorded `/lidar/Lidar1`, which the sim stopped publishing when it moved to
  `/lidar_points`, so both its dev and `--car-parity` bags had no LiDAR.
  `tools/lift_to_car.sh` now replays `/lidar_points` and still remaps
  `/lidar/Lidar1` from bags recorded before the rename.
- **Mission benchmark timed out runs the car finished.** `timeout_s` counted real time, so a sim running slower than real time ran out of budget: an acceleration run that finished in 29.9 s of sim time took 60.8 s of real time and was scored a timeout. The timeout now counts sim time, read from a new `sim_time` field in `getSimStatus`, with six times `timeout_s` of real time as a backstop for a stalled sim. Older sim builds fall back to real time. `results.json` adds `race/run_sim_time_s` (#692).
- **Acceleration finished at the start line.** The referee put the finish line on the big-orange gate farthest from the map origin. Since Mission Control started recentring tracks on load, both acceleration gates sit the same distance from the origin, and the tie picked the start gate: runs "finished" about 3 m after launch. The finish is now the gate farthest from the start gate, chosen by the same rule that spawns the car (#689).
- **Autonomy no longer flaps when the sim runs slower than real time**
  ([#684](https://github.com/isc-fs/IFSSIM/issues/684)). The emulated uDV
  published its `/assi/state` heartbeat on sim time, and mission_control
  judges it stale after 0.4 s of wall time: at 15 fps (sim time at 0.25x)
  the heartbeat fell to 2.5 Hz of wall time and the pipeline prepared and tore
  down the mission dozens of times a minute, never driving. The heartbeat now
  runs on the wall clock, as the real uDV's does.
- **The LiDAR's per-material reflectance never applied**
  ([#698](https://github.com/isc-fs/IFSSIM/issues/698)). With
  `fsds.LidarGPU.StencilEncoder 1` the log said the reflectance LUT was
  active, but intensity still followed the rendered colour: UE applies a
  post-process material only to a view with a view state, and the LiDAR's
  colour capture had none, so the stencil encoder never ran. The colour
  capture now keeps its rendering state when the encoder is on. Measured
  on the 25 m circle: blue cones read 0.14 and yellow 0.47 (range-corrected,
  LUT 0.15 / 0.50), and the ground shows no speckle (#488). New
  `fsds.LidarGPU.DebugColorChannel 1|2` reports the encoder's raw R (stencil
  ID) or G (luminance) as the intensity. The encoder is still off by
  default and must be set at startup.

- **`/imu` and `/lidar_points` stamps stayed stuck after the sim restarted.**
  The bridge keeps each topic's stamps strictly increasing for GLIM, bumping
  a repeated or slightly earlier stamp 1 ns past the last one. Like the
  `/clock` mark fixed in #611, that last stamp outlived the sim session. A
  restarted sim starts its clock near zero, so every `/imu` and LiDAR stamp
  after it stayed pinned to the previous session's last stamp (170.6 s, not
  advancing at all, while `/clock` read 13.5 s). Anything that reads those
  stamps (GLIM, the EKF, `verify_determinism.py`) got the wrong time until
  the container restarted. Both guards (`stamp_guard.h`, with unit tests)
  now follow a new session the way `/clock` does: when a stamp is more than
  1 s behind the last one, and for `/imu` also on a sensor-stream reconnect.
  After a restart, `/imu` and `/lidar_points` now track `/clock`.
- **Two runs reset with the same seed did not get the same IMU noise**
  ([#643](https://github.com/isc-fs/IFSSIM/issues/643)). The seeding itself
  worked; two things around it did not.
  - The TCP sensor stream built each 400 Hz frame on its own thread, reading
    the sim clock, the IMU, the pose and ground truth from the game thread's
    live objects while they were being updated. A frame could carry one
    tick's time with the previous tick's IMU sample. The frame is now packed
    once per tick on the game thread, after every actor has ticked, and the
    stream resends the latest one. Every field in a frame now comes from the
    same tick.
  - `resetScenario` ran as a game-thread task wherever it landed in a frame,
    sometimes before the IMU and physics had ticked and sometimes after. The
    first tick after a reset then got noise sample 0 in one run and sample 1
    in the next, and physics restarted a tick apart. It now runs at the start
    of the next tick, before anything ticks, or at once when the sim is
    paused. Its reply adds `sim_time`, the game time of the first tick with
    the new seed.

  `tools/scenario_runner/verify_determinism.py` now numbers ticks from the
  reset and compares the injected yaw-rate noise (`/imu` minus
  `/testing_only/odom`) tick by tick, instead of raw `/imu` samples. Raw
  samples also contain the physics, which is not bit-identical after a
  teleport. It passes 3 runs out of 3: every tick both same-seed runs
  captured matches exactly, and a different seed matches none.
- **`getImuData` and `simGetGroundTruthKinematics` reported the yaw rate with
  the wrong sign.** `FSDSCoord::UEAngularVelocityToENU` swapped the axes like
  a position, but angular velocity is an axial vector, so the swap between a
  left- and a right-handed frame also flips its sign. `getImuData` also put
  its body-frame readings through that world-frame swap, which reported the
  sideways acceleration as forward. In a steady 4.2 m/s right turn, both RPCs
  reported +0.325 rad/s where `/imu` reported −0.325, and `getImuData`
  reported `ay` ≈ 0 for a 1.39 m/s² turn. Both now agree with `/imu` to
  0.001 rad/s and 0.01 m/s². `getImuData` returns REP-103 body-frame values,
  the same as `/imu`. ROS topics were not affected: the bridge and the sensor
  stream already converted these correctly. Covered by the new automation
  tests `FSDS.Coordinates.AngularVelocity` and `FSDS.Coordinates.BodyVector`.
- **Pitch and roll were wrong in every orientation the sim sent to ROS**
  ([#638](https://github.com/isc-fs/IFSSIM/issues/638)).
  `FSDSCoord::UEQuatToENU` was correct only for yaw: it swapped the ENU x and
  y quaternion components, so a car 8° nose-up on a ramp was reported 8°
  nose-down. That covered the IMU orientation, the ground-truth pose
  (`/testing_only/odom`), `getStartGatePose`, `simGetVehiclePose` and the
  other pose RPCs. `ENUQuatToUE` (the `simSetVehiclePose` path) had the same
  bug. Both now use the conversion derived from the two frames. On flat
  ground nothing changes: for yaw-only rotations the output is identical, and
  every shipped track's start pose is unchanged to 0.000 mm and 0.0000°. On
  the 8° test ramp, `/imu` and `/testing_only/odom` now report pitch −8°
  (REP-103: positive pitch is nose-down) where they reported +8°. Covered by
  the new automation tests `FSDS.Coordinates.*` and by
  `tools/smoke/test_start_pose.py`, which now checks the ENU poses against
  the plant's pitch.
- **`/clock` stopped for good after the sim restarted**
  ([#611](https://github.com/isc-fs/IFSSIM/issues/611)). The bridge only
  publishes a sim stamp on `/clock` if it is later than the last one, and
  that mark survived a sim restart. A new session starts its clock near
  zero, so `/clock` went silent for the life of the container and every
  `use_sim_time` node in the pipeline froze. There was no error: sensors
  kept streaming and lifecycle nodes still reported `active`. Until now the
  only cure was restarting `dv_pipeline_stack`. The bridge now follows a new
  session when the first frame on a reconnected sensor stream is behind the
  mark, or when a stamp is more than 1 s behind it without a reconnect (that
  case logs a warning). Repeats and small steps back are still dropped, so
  `/clock` never goes backwards inside a session. The rules live in
  `ifssim_bridge/include/sim_clock_gate.h` with unit tests.
- **The perception benchmark could not decode real-car LiDAR bags.** It
  reshaped every cloud by `point_step // 4`, which raises on the Hesai ATX's
  packed 26-byte point. It now decodes with `cone_detection_node`'s own
  offset-based reader, so offline scoring reads clouds exactly as the car
  does.

## [1.0.0] — 2026-09-20

Live testing during 1.0.0 preparation surfaced that `Plant.Type:
shadow` (documented as behaviour-neutral) in fact leaks enough state
downstream to break `cone_slam` mid-drive
— [#606](https://github.com/isc-fs/IFSSIM/issues/606). Defaults on
this branch flip to pure Chaos plant + CPU LiDAR so a stock checkout
runs a full trackdrive without a codepath workaround. FMU / Simulink
plant integration continues on `dev-manual` and merges back to `dev`
once the shadow-neutrality contract is honoured.

### Changed

- **Default `Plant.Type` is now `chaos`.** `settings.json` shipped
  with `shadow` since 0.2.0; that flag makes Chaos still drive the
  pawn but steps the FMU alongside it, and until
  [#606](https://github.com/isc-fs/IFSSIM/issues/606) is resolved
  the shadow-step disturbs downstream odometry enough to stall
  cone_slam. `chaos` mode disables the shadow entirely and matches
  the pre-0.2.0 behaviour. `dev-manual` keeps `Plant.Type: shadow`
  (or `fmu`) as its default; merges to `dev` gate on the
  shadow-neutrality invariant being restored.
- **Default LiDAR path is now `cpu` at 300 k points/s** (was `gpu`
  at 1.74 M pts/s, the Hesai ATX_S01 datasheet rate). The GPU path
  was tuned against ARM Mac unified memory + async GPU→CPU readback;
  on Windows/x86 the discrete-GPU readback stall + PCIe transfer
  dominate and the CPU `ParallelFor` + Chaos
  `LineTraceSingleByChannel` loop is more predictable. 300 k pts/s
  is 116 ch × 10 Hz × ~258 H-steps → 0.47° H-resolution, still fine
  for cone detection at ≤30 m. Bump PPS back up on beefier x86
  boxes or benchmark against real-car captures; flip `LidarPath`
  back to `gpu` on ARM.
- **`ProjectVersion` — 0.2.0 → 1.0.0.** First release where a
  stock checkout runs a full trackdrive without a codepath
  workaround. 1.0 does not mean the FMU migration is done — that
  is the arc from `dev-manual` to a future 2.0.

### Added

- **One-command build from source** — `tools/build_sim.sh` (plus
  `tools/build_sim.ps1`, a PowerShell bootstrap for Windows machines
  with no Git yet). Detects the platform, checks disk space, verifies
  git / git-lfs / Xcode / Visual Studio / Unreal, installs what it
  safely can via brew / winget / apt, repairs unfetched LFS assets and
  uninitialised submodules, then runs the right `package_*.sh`. Reads
  the required engine version from `IFSSIM.uproject` rather than
  hardcoding it. `--check` runs the preflight and changes nothing.
  Written for contributors who have never used Unreal; the guide is
  `docs/BUILD_FROM_SOURCE.md`.

### Fixed

- **Setup docs told new contributors to clone into an empty branch.**
  The repository's default branch is `main` — an intentionally empty
  placeholder holding one README — so the documented `git clone` left
  people with no source tree, and the first build step failed with "no
  such file or directory" and no hint as to why. `docs/SETUP.md` and
  `docs/BUILD_FROM_SOURCE.md` now `git fetch origin dev && git checkout
  dev` after cloning, and both spell out the `ls` check that catches it.
- **`package_mac.sh` now honours `UE_ROOT`.** It hardcoded
  `/Users/Shared/Epic Games/UE_5.7`, so the override that
  `docs/SETUP.md` documented — and that `package_windows.sh` (`UE_ROOT`)
  and `package_linux.sh` (`UE5_ROOT`) both already supported — silently
  did nothing on macOS. A missing engine now fails with a clear message
  instead of a bare "No such file or directory".

## [0.2.0] — 2026-08-26

**The vehicle dynamics left Chaos.** This release is dominated by one
thread: the car's physics moved out of Unreal's arcade vehicle
simulator and behind an interface, and a team-authored Simulink model
now drives the car. Alongside that, the autonomy pipeline became a
submodule, every stochastic source became seedable, and a series of
long-standing physics defects were found — several of which had been
silently wrong since the project started.

Two changes are breaking for anyone tracking `settings.json` or the
repository layout: the autonomy pipeline is no longer in this repo, and
`MaxSteerAngle` has changed.

### Added

- **`IFSDSPlant` — the platform/plant seam.** The simulator now has an
  explicit boundary between *the world* (terrain, sensors, cones,
  referee — Unreal's job) and *the vehicle* (tyres, suspension,
  powertrain, aero — the dynamics engineers' job). SI units, ISO 8855
  body frame, ENU world. Two implementations: `FFSDSChaosPlant`
  (default, and still the only validated reference) and
  `FFSDSFmuPlant`.
- **A Simulink vehicle model, in `matlab/plant/`.** Six subsystems with
  named owners — chassis, tyre/suspension, steering, powertrain, aero,
  brakes — each generated from a `build_*.m` script so a regenerated
  model is reviewable in a diff rather than an opaque binary. Every
  parameter comes from `settings.json`, with per-field provenance
  (`measured` / `default` / `ASSUMPTION`). Runs in MATLAB alone; no
  Unreal, Docker or ROS needed to work on it.
- **An FMI 3.0 co-simulation importer.** Reads, extracts and gates an
  `.fmu` from inside the engine, including a ZIP reader written against
  zlib because the engine's own only links under `bBuildEditor`. State
  save/restore round-trips bitwise exact.
- **`Plant.Type` in `settings.json`** — `chaos`, `shadow` or `fmu`. In
  `shadow`, the FMU steps alongside Chaos on identical inputs and the
  divergence is logged; it drives nothing, so it cannot change
  behaviour. In **`fmu`** the FMU integrates the vehicle and the mesh
  becomes a kinematic target written from the plant's pose each tick —
  sensors already read `PlantState`, so they follow for free.
- **The FMU drives the car (Phase 6).** Measured: 0 → 21.8 m/s in 10 s
  with all four wheels in contact, and a 0.5 steering command giving an
  8.3 m radius against 8.22 m from `L/tan(δ)` — within 1% of an
  independent kinematic prediction rather than a number tuned to match
  anything.
- **A road probe.** The platform now answers *what is under each wheel*
  — five rays per wheel, least-squares plane fit, reporting height,
  normal and an RMS residual so the plant can detect a bad fit rather
  than trust it. Validated against a ramp/crown/step test level with
  analytic ground truth, because on flat terrain a working probe and a
  stub returning zero produce identical logs.
- **Seeded determinism.** `resetScenario` RPC, a seeded scenario
  runner, `-fsds.seed=` override, and a verifier that proves the RNG
  reproduces — which on first run *failed*, showing `resetScenario`
  alone was insufficient.
- **Benchmarking toolkit** (`tools/sim_benchmark/`) — offline
  perception/SLAM/control benchmarks, the real C++ EKF driven through
  pybind11, bag-based drift checks with frame alignment.
- **Real-car parity for bag lift** — a sim uDV emulator on the stock
  Mission Control surface, and auto-derived `<name>_carparity` bags
  (LiDAR + IMU only) for replaying onto the car on stands.

### Changed

- **Breaking — the autonomy pipeline is now a submodule.** Cone
  detection, SLAM, planning and control moved to
  [`isc-fs/IFS08-DV-PIPELINE`](https://github.com/isc-fs/IFS08-DV-PIPELINE)
  and are consumed at `pipeline/`. Pipeline changes go to that repo.
  After pulling, run `git submodule update --init --recursive`.
- **Breaking — `MaxSteerAngle` 28° → 22.4°.** Constant-steer sweeps
  show lateral acceleration peaks at 22.4° (1.336 g) and *falls* to
  1.268 g by 28°, while yaw/kinematic collapses 0.873 → 0.651. Past the
  peak, more lock buys less turn, which inverts the sign of a path
  controller's feedback — it runs wide, adds lock, turns less, adds
  more. Nothing is lost: every angle removed produced less curvature
  than 22.4° already does. The 28° it replaced was never measured.
- **The sim LiDAR publishes on `/lidar_points`**, matching the car.
  Bags recorded before this need
  `--remap /lidar/Lidar1:=/lidar_points` on replay.
- **UE sim time is the authoritative capture clock** end-to-end.

### Fixed

Most of these had been wrong since the project started, and were found
by building the plant seam rather than by anything failing loudly.

- **Chaos was squaring the steering command.** `SquaredFunction` was
  the engine default and never overridden, so a 0.5 command produced
  0.25 of full lock — the autonomy had been getting roughly half the
  steering it asked for in the mid-range, on top of a rate limit
  needing 0.4 s to reach full lock.
- **The Pacejka tyre model never reached the solver.** Chaos builds its
  physics wheels from the wheel class's *class default object* before
  `BeginPlay`, so everything written to the per-instance wheels — the
  tyre curve, friction, brake torque, radius, steer limit — landed on
  an object the solver never reads. Much of `settings.json`'s
  `VehiclePhysics` block had been decoration.
- **The tyre curve was far too peaky** once it did reach the solver:
  `LatC 1.9 → 1.4`, `LatE −1.5 → −0.3`. The old shape peaked at 4.9° of
  slip and returned 34% of grip at full lock.
- **Regen never reached the sim.** The brake/regen channel was dropped
  in the `/ctrl/cmd` relay, so the car could only coast, never brake —
  the root cause of corner overshoot at speed.
- **IMU accelerometer noise was 100× too small** — applied in cm/s²
  while configured in m/s². The EKF had been tuned against a far too
  clean IMU.
- **Spring rate was 2.3× too soft**, aero was applied twice, the aero
  moment arm was 10× too long, steering ran reverse Ackermann, and the
  speed-dependent steering curve was authored in km/h while Chaos
  evaluates it in MPH.
- **Multi-gate tracks spawned the car 90° off** (acceleration, skidpad).
- **A finished bag could be abandoned** when the recorder's stop
  service timed out while finalising a multi-GB mcap — the caller read
  the timeout as failure and skipped the copy to the host.
- **`resetScenario` left scoring permanently blind** — every repeat run
  scored 0/0/0.
- **Plants were initialised twice on the same object.** Invisible for
  years because the Chaos plant is idempotent; it only became a crash
  once something non-reentrant sat behind the same call — the FMU
  declares one instance per process, and a second `Instantiate`
  segfaults rather than failing. Teardown is now deterministic in
  `EndPlay`, since PIE restarts `BeginPlay` on a new pawn while the old
  one is still alive.

### Known limitations

- **Chaos remains the default and the reference.** The FMU drives the
  car under `Plant.Type="fmu"`, but `chaos` is still what a fresh
  checkout runs, and it is the implementation every prior lap was
  validated against. Same-state parity between the two is ~0.8 m/s²
  mean.
- **`Crr = 0.020` and the 22.4° steering clamp both rest on a
  shape-fitted Pacejka, not measured tyre data.** Every dynamics number
  in this release is internally consistent and none of it is anchored
  to the real Hoosier. This is the measurement that would turn a
  self-consistent simulator into a validated one.
- **Four sources still disagree on maximum steering lock** — 28°
  (invented), 22.4° (tyre peak), 18.2° (uDV firmware), 19.25° (the
  IFS-08 workbook). The workbook's figure may derive from the *IFS-07*
  wheelbase; see `docs/IFS_08_measured_parameters.md`. Tracked at #462.
- The controller normalises steering by 18.2° while the sim maps full
  lock to 22.4° — a 1.23× scale mismatch. The clamp makes it safe, not
  consistent.


## [0.1.2] — 2026-05-26

The biggest autonomy-pipeline release since v0.1.0. Three intersecting
threads: a clean **9-state EKF** with Coriolis-correct mechanics
(rewrite + post-rewrite hardening), a **two-phase mission lifecycle**
that separates `SetMission` (configure) from `RuntimeControl` (run),
and a stack of **SLAM hardening** changes that took mid-lap `/odom`
position drift from 56 m down to under 2 m on the autocross course
and eliminated the late-corner SLAM yaw-cascade pattern.

Sim-side: documentation overhaul, GPL-3.0-or-later relicense, auto-
pull bags onto the host on session-stop, and a `compose-watch`-based
inner-loop for Python edits without rebuilding the image.

### Changed

- **Breaking — odometry filter rewritten as a 9-state EKF.**
  The complementary filter that previously lived in
  `pipeline/odometry_filter/` is replaced by a hand-rolled EKF over
  state `[x, y, θ, vx, vy, ω, ba_x, ba_y, bg_z]`. The predict step
  now carries the Coriolis cross-terms (`v̇x = ax + ω·vy`,
  `v̇y = ay − ω·vx`), which the complementary filter could not.
  During steady-state cornering the IMU's body-y axis reads
  centripetal acceleration `ω·vx` — the old filter integrated this
  directly into `vy`, so `/odom.vy` drifted unbounded (4+ m/s after
  68 s of cornering) and the inflated `state.speed` inside
  PurePursuit was the trackdrive ceiling. The new EKF cancels the
  Coriolis term in `v̇y` exactly when the model is consistent; the
  gtest regression `CoriolisCornering.SteadyVyIsNearZero`
  synthesises a 60 s constant-radius turn and asserts
  `|vy| < 0.10 m/s` (pre-rewrite this fails by ~14×).

  Measurements: motor-RPM is now a Kalman update on `vx` with
  `sigma_rpm = 2 cm/s`, so RPM dominates over IMU accel integration
  for `vx` tracking. Steering kinematic-bicycle
  (`ω_pred = (vx/L)·tan δ`) is a **gated** update on `ω` — applied
  when `|residual| < threshold`, raises `slip_flag` and rejects the
  update otherwise (the kinematic-bicycle model is wrong under slip,
  so folding it in would corrupt yaw).

  **Breaking surface**:
  - `/brake_pressure` subscription dropped from
    `odometry_filter_node`. Brake authority pulled `α_vx` toward
    zero during heavy braking pre-rewrite; the EKF's Kalman gating
    handles wheel-lockup naturally via covariance. Bridge still
    publishes `/brake_pressure` for replay parity, but no autonomy
    consumer subscribes.
  - `/odom_diag/effective_alpha_vx` topic retired.
  - `OdometryFilter::push_brake()` method, `Params` struct (replaced
    by `EkfParams`), `kAlphaVx*`, `kBetaVyLeak`, `kBrakeLockup*`,
    `kRpmStaleS` all removed.

  **Preserved**: `/odom` (now with non-trivial covariance populated
  from the EKF P matrix), `odom→base_link` TF, lifecycle, QoS,
  frame names, and the `/odom_diag/yaw_residual_rad_s` +
  `/odom_diag/slip_flag` topics.

### Added

- **Auto-pull bag onto host filesystem on session stop** (#498,
  closes the manual `pull-bag.sh` step from #490). When **Record bag
  (mcap)** is ticked, clicking **Stop Session** now:
  1. Finalises the bag in the docker volume (`ifssim_bags`, on
     container ext4 — fast).
  2. Streams the bag tarball out of `dv_pipeline_stack` via the
     Python docker SDK (`container.get_archive`) and extracts it
     into the host's `./bags/<name>/` (bind-mounted to mc_backend
     as `/host_bags/`).
  3. Cleans the volume-side copy via `container.exec_run(rm -rf …)`.

  All inside the StopBag callback. No user action required to get
  the bag onto the host filesystem; `tools/pull-bag.sh` is now the
  manual-recovery path, not the default flow. Session log surfaces
  progress + the final host path. Failure semantics are best-effort:
  if the transfer fails (host disk full, etc.), the bag stays in
  the volume and the user gets a clear log line pointing at the
  manual recovery command.

  Env-gated via `IFSSIM_BAG_AUTO_PULL` (default `1`). Set to `0` to
  disable and keep the manual `pull-bag.sh` flow.

  Why the Python SDK and not the docker CLI: the Linux docker CLI
  inside mc_backend can't pass a Windows host path to `docker cp`
  (the first `:` in `C:/Users/...` gets parsed as a container name,
  and the daemon doesn't recognise `/c/Users/...` as a host mount).
  The SDK uses the daemon's HTTP API directly — no argv parsing.
  Tarball extraction uses Python 3.12+'s safe `filter="data"`
  policy, plus a member-path traversal check for defence in depth.

  **One security note**: the mc_backend container now mounts
  `/var/run/docker.sock` (for the SDK) and `./bags:/host_bags`
  (for the extraction target). docker.sock means anything that
  compromises mc_backend can root the host. The blast radius for
  mc_backend was already broad (it talks RPC to the sim, runs ROS
  actions, holds the API key), so this doesn't materially change
  the threat model for this dev/sim stack. For a hardened
  deployment, set `IFSSIM_BAG_AUTO_PULL=0` AND drop both mounts
  from `docker-compose.yml`.

  The `./bags:/host_bags` bind-mount partially reverses #490's
  retirement of host bind-mounts on the autonomy stack — but it
  only applies to mc_backend (low-traffic) and only at session-stop
  (write-only, not on any hot path), so the 30-90 s startup-time
  cost #490 was targeting doesn't apply here. Recording itself
  still lands in the named volume on container ext4 (fast); this
  bind-mount only takes the finalised tarball at the end.

- **Two-phase mission lifecycle: `SetMission` → `RuntimeControl`**
  (#499, #518). The single `StartMission` action that previously
  combined configure + activate is replaced by an explicit two-step
  protocol on `mission_control_node`:
  - **`SetMission(mission_id)`** — prepare phase. Resolves the
    mission via `MODE_REGISTRY` (single source of truth for
    `mission → ordered (node, behavior)` in
    `pipeline/mode_manager/mode_manager/mode_registry.py`),
    calls each autonomy node's new `~/setup` service with
    `(mode_name, behavior)`, then drives the `configure` lifecycle
    transition. Per-node progress streams back as `Feedback.stage`
    so the operator sees live bring-up state instead of a single
    "starting" wait. Numba JIT (~10-20 s on `cone_detection_node`)
    lands here, not in `RuntimeControl`.
  - **`RuntimeControl`** — activate + run. Once `SetMission` returns
    `success=true`, the client opens `RuntimeControl`;
    `mission_control_node` activates the prepared stack and streams
    throttle/steering/emergency/finished feedback at 40 Hz.
    `sim_supervisor_node` subscribes to the feedback topic and
    relays each frame onto `/fsds/control_command` for the bridge —
    a clean split from before, where the supervisor was the action
    server.

  New packages: `pipeline/node_base/` (Python) and
  `pipeline/node_base_cpp/` (C++) provide `BaseLifecycleNode` with
  the `~/setup` plumbing; every managed autonomy node now inherits
  from it. `pipeline/bringup/` consolidates the launch files
  (`sim_pipeline.launch.py`, `car_pipeline.launch.py`,
  `full_pipeline.launch.py`) — `docker/dv_pipeline_stack/
  pipeline.launch.py` is now a thin include of these.

- **`odometry_filter_node`** (#499 / #518). The IMU+RPM
  complementary filter that previously lived inside
  `sim_supervisor_node` was lifted into a standalone C++
  `BaseLifecycleNode` (`pipeline/odometry_filter_node/`, backed by
  `pipeline/odometry_filter/` for the algorithm library). Same
  `/odom` contract (100 Hz, IMU+RPM+steering+brake_pressure,
  `odom→base_link` TF, identical diagnostics on
  `/odom_diag/*`) — but now part of the standard managed bring-up
  via `activate_mode`, alongside the other four autonomy nodes.
  Matches the real-car split where the uDV's odometry firmware is
  a separate subsystem from the mission interface.

- **`supervisor_cli`** (#518). Terminal client that mirrors the web
  backend's two-phase flow without needing Mission Control:
  `ros2 run sim_supervisor supervisor_cli {set_mission, start_mission, run}`.
  Reproduces production lifecycle from a shell — useful for
  developing missions/behaviors and triaging session-start bugs.
  Mission IDs match the registry (1=trackdrive, 2=autocross,
  3=accel, 4=skidpad, 5=scruti, 0=tear down).

- **`tools/compose-up-and-watch.sh|ps1`** (#518). Wrapper that
  runs `docker compose up -d` then `docker compose watch` in the
  foreground, syncing host edits under `pipeline/*` into named
  src volumes for live Python iteration. Replaces the pre-#490
  bind-mount workflow; `tools/refresh-bridge.sh` is still the
  go-to for C++ / msg / launch / setup.py changes.

- **`DriveController` / `CompositeDriveController` / Stanley** in
  `pipeline/control/control/controllers/`. The control node now
  picks its lateral+longitudinal strategy from the `behavior`
  string passed via `~/setup` — `pure_pursuit` for trackdrive/accel,
  `stanley` for autocross/skidpad/scruti — instead of a runtime
  ROS parameter. Composite wraps both into a single
  `ActuationCommand`-returning interface.

### Changed

- **Project relicensed to GPL-3.0-or-later.** Top-level `LICENSE`
  added with the full GPL-3.0 text. All `package.xml` files under
  `pipeline/` and `ros2/src/` updated from their previous mix of
  MIT (7 packages), Apache-2.0 (4 packages), and GPLv2 (2 packages —
  fs_msgs + ifssim_bridge inherited from upstream FSDS-Sim) to a
  uniform `GPL-3.0-or-later`. Motivation: keep the stack on a single
  copyleft-compatible licence so prospective GPL-3-only SLAM /
  perception dependencies can be linked in without per-package
  licence-conflict audits. Apache-2.0 contributions remain
  attributable through git history; the relicense reflects forward
  distribution only.

- **Documentation overhaul** (#492). Consolidated the three setup
  entry points (`readme.md` → `QUICKSTART.md` → `GETTING_STARTED_DOCKER.md`)
  into one unified path:
  - **New** `docs/SETUP.md` — single first-time-user setup, parallel
    Windows + macOS sections. Covers prereqs, submodule init, sim
    build / download, Docker stack, first Mission Control session,
    troubleshooting. Replaces `QUICKSTART.md` (Mac-only, stale post-#482)
    and `GETTING_STARTED_DOCKER.md` (UE 5.4 + bind-mount workflow,
    both wrong post-v0.1.0 / #490).
  - **New** `docs/OPERATING.md` — daily ops: refresh-bridge cycle,
    recording and retrieving MCAP bags, switching tracks, common
    failures during a session.
  - `docs/autonomy_pipeline.md` → `docs/AUTONOMY.md` (renamed, links
    refreshed for the new doc names).
  - `docs/FUNCTIONALITIES.md` → `docs/REFERENCE.md` (renamed so
    first-time users don't mistake the 1000-line reference for setup).
  - **New** `docs/CONTRIBUTING.md` — branch flow + CI + release
    process. Extracted from `readme.md`'s "Hacking on IFSSIM" section.
  - `readme.md` slimmed to a thin front door (45 lines). All
    contributor flow moved to `CONTRIBUTING.md`.
  - `.github/ISSUE_TEMPLATE/*.yml` + `PULL_REQUEST_TEMPLATE.md`
    repointed at the new doc names. Code comments in
    `docker/`, `pipeline/sim_supervisor/`, `ros2/src/ifssim_bridge/`
    also updated.

### Added (SLAM + EKF hardening, post-v0.1.0 9-state EKF)

A second wave of autonomy-pipeline fixes landed after the initial EKF
rewrite. Each is a small change but they compose into the headline
"`/odom` position drift mid-lap dropped from 56 m to under 2 m on the
60 s autocross course, integrated yaw error from +19° mean down to
+1.3° mean, and the late-corner SLAM yaw-cascade pattern is gone."

- **`/odom` as a SLAM pose prior** (#545). `cone_graph_slam` adds a
  `BetweenFactorPose3` on consecutive poses driven by the latest
  `/odom` delta. Bridges cone-poor windows where the previous IMU-only
  prior gave the optimizer too much freedom and let it snap to
  bad cone factors. Anchors the inter-scan pose so cone DA is
  evaluated against a pose consistent with wheel odometry, not just
  IMU pre-integration.
- **Kinematic-bicycle steering BetweenFactor** (#543). A second pose
  prior derived from `ω = (vx/L)·tan δ`, silent during cornering by
  design (the slip-gate suppresses the factor when the kinematic
  bicycle is wrong) but informative on straights — modestly
  constrains yaw without contributing model error during transients.
- **Cascade-skip recovery with force-accept threshold** (#541). When
  the DA-failure cascade detector skips 5+ consecutive scans of cone
  factors, force-accept the next scan as new-territory exploration.
  Prevents permanent IMU-only drift when the car enters genuinely new
  cone geometry (the detector's "everything looks new" signature is
  ambiguous between cascade and exploration).
- **Under-observed landmark filter** (#536). `/Conos` (the
  map-frame cone publication consumed by `path_planning_node`) now
  excludes landmarks observed fewer than 3 times. Filters single-shot
  perception artifacts and phantom DA-spawn ghosts. Cone count on
  /Conos drops from ~130 to ~100 on a clean autocross run; planner
  sees a more stable map.
- **EKF stationary-calibration invariant restored** (#534). The
  3-second post-activate stationary-calibration window had been
  drifting due to a Phase-3↔4 ordering issue surfaced by the
  `SetMission`/`RuntimeControl` two-phase split. Restored the
  per-sample stationarity gate and added a low-`vx` gate on the
  steering correction (skip when `vx < 3 m/s`, where kinematic-
  bicycle equilibrium hasn't built up).
- **Gyro bias freeze + Joseph-form covariance update + slip-aware
  NHC** (#555). The 9-state EKF's `F[OMEGA, BG_Z] = −1` propagation
  produces non-zero `P[BG_Z, OMEGA]`, so the standard Kalman update
  for **any** non-gyro observation (RPM, kinematic-bicycle steering,
  NHC) leaks into the gyro bias state. Over a 15 s sustained corner
  `bg_z` walked ±1.8 °/s, integrating into 27° of mid-lap yaw error.
  Fix is per-correction Schmidt-Kalman partitioning — explicitly
  zero `K[i]` for every state not legitimately informed by the
  observation, then use Joseph form
  `P = (I-K·H)·P·(I-K·H)ᵀ + K·R·Kᵀ` for the covariance update so P
  stays symmetric and PSD under the modified gain. NHC is now
  always-on with a slip-aware sigma (tight 0.10 m/s when
  `!slip_flag`, loose 0.50 m/s when `slip_flag`) — previously it
  was gated off entirely during slip, letting `vy` run unbounded
  for half of every autocross lap. Net signal-side result:
  `/odom` yaw-rate offset on straights drops from +0.526 °/s to
  +0.046 °/s; peak `/odom`-vs-GT body-frame position drift drops
  from 56 m to 1.4 m; SLAM cone-DA cascade events are gone in the
  cascade-pulse scan.
- **`sigma_bg_walk` 1e-5 → 1e-4** (#539). One-line tune of the
  gyro-bias random-walk process noise. Loosened to let `bg_z` track
  in-run drift instead of frozen-bias semantics. Subsumed for
  practical purposes by #555's Schmidt-Kalman partitioning but
  kept for the case where bias really does drift physically.

### Added (tooling)

- **`tools/refresh-bridge.sh` stale-volume guard** (#548). The
  development workflow rebuilds the `dv_pipeline_stack` image and
  recreates the container — but compose-watch's named source
  volumes persist across both, leading to a silent failure where
  source edits were rebuilt but the running container still saw
  the previous content. Fixed in two parts: drop the named source
  volumes after `compose build`, and verify post-recreate that the
  container's source matches the host (sha256, three canary files
  in odometry_filter + cone_slam). Aborts non-zero if any canary
  doesn't match.
- **`tools/replay.sh` fix-up** (#547). Stale executable names
  (`ros2 run slam Cone_Detection` etc.) updated to the post-#530-
  revert names (`cone_detection cone_detection_node`,
  `cone_slam slam_node`, `path_planning path_planning_node`,
  `control control_node`). Added explicit lifecycle transitions
  since `mode_manager` doesn't run in replay. Topic rename
  `/cone_slam/state` → `/slam/pose` (per #382) applied to the
  comparator and recorder topic lists.
- **Lichtblick layouts: integrated yaw drift + per-axis SLAM-vs-GT
  plots** (#537). Two new userNodes / panels in `clean_bag_replay`
  and `slam_debug` for diagnosing the yaw-integration and per-axis
  drift modes addressed by #555.

### Reverted

- **`slam: two-phase rewrite (#530)` reverted in #531.** The
  architecture couldn't be validated end-to-end on bag `_211619`
  before the EKF-stack work landed (`/odom` drift made the
  rewrite's cone DA cascade indistinguishable from baseline). The
  legacy `cone_graph_slam_node` entry-point retained on dev as the
  shipping SLAM. The two-phase rewrite branch is preserved under
  `origin/feat/slam-two-phase-rewrite` for future revival once
  `/odom` is healthy enough to validate the architecture in
  isolation.

### Fixed

- **mc-backend: stream bag tarball to disk in auto-pull; fix UI
  badge** (#528). Large bags would OOM `mc_backend` when
  `container.get_archive` was buffered in-memory. Now streamed to
  a temp file with chunked extraction. UI badge for "Bag pulled
  to host" now reflects the actual extraction result instead of
  going stale on streaming failures.

### Planned for v0.1.3

- **Cone-floor clipping fix.** Spline-spawned cones currently sit a
  few cm into the asphalt on every track because the spline control
  points are at world Z=+100 but the ground mesh's local-bbox top
  sits a few cm higher. Diagnosis + per-probe evidence in
  `docs/cone_floor_clipping_fix.md`; fix is a line-trace ground-snap
  in the `spline_cones*` BP construction script (~1 h editor work).
  Visual + LiDAR-perf impact (bottom rings of close cones get
  occluded by the floor mesh). Deferred from v0.1.0 / v0.1.1 /
  v0.1.2 because the autonomy logic isn't affected. Tracking: #483.
- **Adaptive cone DA / cascade hardening.** PR #555's signal-side
  cleanup made `/odom` an honest pose source, but the late-corner
  cone-DA still cascades when the car re-enters a region with cones
  visible from a different angle (autocross is open-line, not a
  closed loop — there is no loop closure to lean on here). Pose
  drifts ~1 m past the 1.0 m Euclidean DA gate, all observations
  look new, cascade-skip-recovery dumps duplicate landmarks into
  the persistent map. Experimental branches were explored this
  release cycle (Mahalanobis DA, cascade percentage-gate
  tightening, per-scan new-landmark rate cap); none reliably
  helped on the validation bag. Real fix likely combines a tighter
  proximity-veto envelope that scales with recent pose uncertainty
  plus a cap on new-landmark commits per scan.

## [0.1.1] — 2026-05-14

Small follow-up to v0.1.0 covering one new operator-facing feature
(record MCAP bags from Mission Control), one autonomy observability
improvement (granular lifecycle progress for the StartMission action),
and a meaningful Docker performance win on Windows + macOS hosts.

### Added

- **Record bag on session start** (#486, closes #465). New "Record
  bag (mcap)" checkbox in Mission Control's EventSetup. When ticked,
  the autonomy bring-up triggers a `ros2 bag record -s mcap -a`
  process inside `dv_pipeline_stack` (so it shares the SHM-tuned DDS
  context with the publishers — recording mc_backend-side dropped
  ~96 % of `/lidar/Lidar1` scans because mc_backend forces
  `FASTDDS_BUILTIN_TRANSPORTS=UDPv4` for cross-container action calls).
  The recorder lives in a new `pipeline/bag_recorder_node/` colcon
  package and exposes `/bag_recorder/{start,stop}` services
  (`dv_msgs/srv/{StartBag,StopBag}`). Live state surfaces through
  `/api/referee/state` (`bag_name`, `bag_state`, `bag_path`,
  `bag_error`). Stops automatically on session end; the mcap is
  closed and renamed on the SIGINT path.

- **Granular lifecycle progress** (#489, closes #387). `mode_manager`
  now publishes a `/mode_manager/progress` topic emitting one message
  per change_state transition across the autonomy fan-out
  (cone_detection, slam_node, path_planning, control). Mission
  Control's session-start spinner can now show per-node progress
  ("activating cone_detection_node…") instead of the previous opaque
  "bringing up autonomy" wait. Pre-#489 the long
  cone_detection_node configure step (numba JIT, ~10-20 s) looked
  indistinguishable from a hang.

### Changed

- **Docker bag flow: bind mount → named volume** (#490 Part 1).
  `/bags` inside `dv_pipeline_stack` was a host bind mount to
  `./bags/`; on macOS Docker Desktop (virtiofs) and Windows + WSL2
  (9p), the cross-fs `shutil.move` from the in-container `/tmp`
  staging dir to the host-side `/bags` took 20-40 s for multi-GB
  bags, blocking the StopBag service callback and visibly stalling
  the session-stop click. Now a named docker volume `ifssim_bags`
  keeps the move on the container's local ext4; finalisation is
  <1 s. To pull a finalised bag onto the host:

      tools/list-bags.sh                # enumerate bags in the volume
      tools/pull-bag.sh <bag_name>      # docker cp it onto ./bags/<name>/

  `docker cp` uses Docker Desktop's vmcompute stdio pipe (not the
  bind-mount layer) so even the explicit pull beats the implicit
  move it replaced.

- **Source bind mounts removed + `.dockerignore`** (#490 Part 2).
  Pre-#490 every ROS package under `pipeline/` and `ros2/src/` was
  bind-mounted into `dv_pipeline_stack`'s workspace, plus
  `fastdds_profile.xml` and `tools/random-track-generator`. On
  Docker Desktop those traversed 9p / virtiofs on every Python
  import → 30-90 s container startup on Windows. Worse, `docker
  compose build` shipped the full 33 GB working tree (bags + UE5
  artifacts + .git) as build context every time.

  Fix: source is COPY'd into the image at build time (no runtime
  bind-mount); a new repo-wide `.dockerignore` cuts the build
  context to ~200 MB. To pick up a source edit:

      tools/refresh-bridge.sh   # = docker compose build + up -d --force-recreate

  Performance impact reported in PR #490 (smoke-tested macOS, cache-hot):

  - `docker compose build dv_pipeline_stack`: **24 s** (was minutes)
  - `docker compose build mission_control_backend`: **5 s**

  Bind mount **kept**: `./Content/tracks:/tracks` on `mc_backend`,
  because UE5 (the host process, not in a container) reads track
  CSVs from there via the loadTrack RPC — both sides need the same
  physical files.

  `DV_REBUILD_ON_STARTUP` env flag deprecated. It used to trigger
  a `colcon build` against the bind-mounted source on container
  start; not needed any more.

### Notes

- The `random-track-generator` submodule must be initialised
  (`git submodule update --init --recursive tools/random-track-generator`)
  on a clean clone. Pre-#490 the empty bind-mount silently hid the
  issue. Now `mission_control_backend`'s build fails-soft: the COPY
  succeeds with an empty dir and track-generation endpoints 500 at
  runtime.

- For maximum Windows perf, clone the repo inside WSL2's native ext4
  (`~/IFSSIM`) instead of `/mnt/c/Users/<user>/IFSSIM`. Every Docker
  filesystem operation then runs at native Linux speed. No code change
  required — just a `git clone` in a different place.

## [0.1.0] — 2026-05-14 (first release)

### Added

- **/odom Phase 3 — steering_angle + brake_pressure filter inputs**
  (#383). Bridge publishes two new sensor topics at 100 Hz:
  `/fsds/steering_angle` (radians, converted from the plugin's
  normalized [-1, 1] axis via `max_steering_angle_rad`) and
  `/fsds/brake_pressure` (normalized [0, 1] from the controls echo).
  `sim_supervisor_node.OdometryFilter` consumes both:
  kinematic-bicycle yaw cross-check (`ω_pred = (vx/L)·tan(δ)`) for
  slip detection; brake-event α_vx scaling (collapses RPM correction
  weight when brake authority > 30 %) for slip-aware longitudinal
  tracking. Three new diagnostic topics surface the cross-check
  state: `/odom_diag/yaw_residual_rad_s`, `/odom_diag/slip_flag`,
  `/odom_diag/effective_alpha_vx`. 6 new unit tests covering yaw
  residual / brake α-scaling / reset semantics.

### Changed

- **/odom Phase 2 — REP-105 TF restructure** (#382). `sim_supervisor_node`
  now owns `odom→base_link` (broadcast at the 100 Hz filter publish
  rate); `slam_node` stops broadcasting that edge and instead
  publishes `map→odom` as the dynamic drift-correction transform
  (computed at each scan tick as `slam_pose ⊖ latest /odom`, ~10 Hz).
  The chain `map → odom → base_link` resolves to SLAM's absolute
  pose at the leaf regardless of supervisor's dead-reckoning drift
  between SLAM ticks. `/Conos` and `/Path` migrate from `odom` to
  `map` frame; `path_planning_node`'s TF lookup becomes
  `map→base_link`; `/cone_slam/state` is renamed to `/slam/pose`
  (with frame_id `map`) so the topic name doesn't lock us into the
  current iSAM2 backend. Pure-Python math in
  `pipeline/cone_slam/cone_slam/tf_math.py` (`compute_map_to_odom`),
  11 unit tests covering identity, translation/rotation drift,
  yaw-wrap, and the round-trip identity `T_map_odom · T_odom_base ==
  T_map_base`. `/tf_static` is no longer used by the autonomy stack.


- **Mission Control session-start uses the action chain end-to-end**
  (#379, #381). `/api/event/start` now calls `StartMission` instead of
  writing `/pipeline_ctrl/enable` and sleeping 4.5 s; autonomy reaches
  `active` via the supervisor → mission_control → mode_manager chain
  before EBS releases. Single click in Mission Control →
  configure+activate+release in 3–4 s with no manual
  `/api/pipeline/start` needed. The legacy flag-file path
  (`/pipeline_ctrl/enable` + `entrypoint.sh` polling loop) is retired;
  the `pipeline_ctrl` volume mount is removed from `docker-compose.yml`.
- **`mode_manager.activate_mode` is now idempotent** (#379). The
  `_drive_transition` helper queries each node's current lifecycle
  state via `/<node>/get_state` and skips transitions whose target
  state is already reached. Calling `activate_mode("trackdrive")` on
  an already-active stack succeeds as a no-op in ~300 ms instead of
  failing with "transition X returned success=False" after the
  invalid CONFIGURE-from-active call. Same idempotency on the
  tear-down path: `activate_mode("")` against an unconfigured stack
  is now also a no-op.
- **`RPM_TO_MS` reverted to the doc-derived value `0.00821`** (#380).
  Lap-drift bag analysis showed the 2026-04-28 empirical value
  `0.00898` produced a +9.4 % vx overestimate on the current sim
  build (per-sample ratio mean = 0.914 across 3324 samples,
  spread p10..p90 = 0.05). The new value matches the pure-geometry
  formula `(2π · WheelRadius / GearRatio) / 60` from
  `docs/dv_pipeline_rebuild.md §3.5`. Both `OdometryFilter` and
  `cone_graph_slam_node`'s velocity prior share the constant.

### Added

- **DV pipeline diagram alignment** (#359) — five new ROS 2 packages
  under `pipeline/` (`dv_msgs`, `sim_supervisor`, `mission_control`,
  `mode_manager`, `coche_urdf`); four existing autonomy nodes
  (`cone_detection_node`, `slam_node`, `path_planning_node`,
  `control_node`) converted from plain Node to LifecycleNode; full
  StartMission action chain wired from web backend → supervisor →
  mission_control → mode_manager → autonomy lifecycle. Mission
  Control's `/api/pipeline/start` now drives the autonomy through the
  ROS Action protocol (legacy flag-file path retained as fallback).
- **DV pipeline `/odom` split** (#360, Phase 1 of `docs/autonomy_pipeline.md`
  Q1 resolution) — `sim_supervisor_node` now owns `/odom` (100 Hz,
  IMU+RPM complementary filter; no GSS, deliberately matching the
  real IFS-08 input set). `slam_node` keeps `/cone_slam/state` for
  absolute pose. `control_node` now reads pose from `/cone_slam/state`
  and twist from `/odom` — severs the coupling between SLAM
  data-association quality and the velocity estimate driving control.
- **Dependabot** weekly updates for npm (frontend), pip (backend), and
  github-actions, with minor/patch updates grouped per ecosystem.
- **PR template + issue templates** (bug report, feature request) under
  `.github/`. Blank issues are disabled — reporters land on the
  templated forms or the QUICKSTART / FUNCTIONALITIES quick links.
- **CI 5th job: markdown link checker** (lychee, `--offline` mode) —
  catches dead internal links + broken section anchors in `*.md`.
  External URLs not checked (GitHub-the-internet's flakiness is not
  our gate).
- **Pre-commit hooks** (`.pre-commit-config.yaml`) — opt-in local
  checks that mirror CI: ruff format + lint, ESLint, track CSV
  validator, repo hygiene (trailing whitespace, EOL, large-file
  guard). Setup instructions in README.

#### Windows-port + release-prep series (2026-05-13 → 2026-05-14)

- **LiDAR UDP port out of Windows' dynamic range** (#477). Moved the
  legacy chunked-UDP LiDAR port from 51453 → 41500. 51453 lives
  inside Windows' dynamic / ephemeral port range (49152–65535) where
  Docker Desktop's UDP forwarder silently drops bindings — `SendTo`
  returns `ok=1, bytesSent=8032` while zero packets reach the
  container. 41500 is below 49152 AND non-adjacent to 41452 (the
  latter avoids a macOS Docker-Desktop UDP-range-proxy quirk on
  contiguous ports). Same fix applies to both platforms.
- **Plugin Windows-runtime fixes** (#478). Two paired changes guarded
  by `#if PLATFORM_WINDOWS`: `timeBeginPeriod(1)` in
  `FFSDSPluginModule::StartupModule` drops the Windows scheduler tick
  from 15.6 ms → 1 ms so `FPlatformProcess::Sleep` sub-2ms calls
  actually achieve their target cadence; `FSocket::SetNoDelay(true)`
  on per-client RPC sockets kills TCP Nagle so the 400 Hz sensor
  stream doesn't get coalesced into 40-200 ms batches on Win64.
  Brought `/imu` from 12 Hz → 430 Hz on Windows. Mac/Linux unaffected.
- **Windows build tooling** (#479). New `package_windows.sh` mirroring
  `package_mac.sh`: RunUAT.bat-driven Win64 Shipping cook, stages
  tracks + settings.json + GameUserSettings.ini, rewrites
  UECommandLine.txt with absolute -project + windowed + ResX/ResY +
  -ForceRes + FPS cap. New `Config/DefaultGameUserSettings.ini` seeds
  `FullscreenMode=2` (windowed, 1280×720) so a fresh cook doesn't land
  in WindowedFullscreen on first run. `.gitattributes` LF rules for
  `Dockerfile`, `docker-compose*.yml`, `settings.json`, `Default*.ini`
  so Windows clones with `core.autocrlf=true` don't bake CRLF into
  shipping images (the `lichtblick` Caddy port `8080\r` regression
  that bit during testing).
- **Reset button restores start-gate orientation** (#480). `/api/sim/reset`
  now reads the plugin's authoritative start-gate pose via the
  `getStartGatePose` RPC (same data `loadTrack` aligns the car to)
  and teleports with the full 7-tuple `(x, y, z, qw, qx, qy, qz)`.
  Previously dropped the captured quaternion and used position-only
  teleport, leaving the pawn at the spawn XY with whatever yaw it
  had at reset time. Verified: post-reset pose matches post-loadTrack
  pose to 1 mm position / 1.0 quat-dot product.
- **LiDAR TCP transport** (#482). Moved the LiDAR wire path from
  chunked UDP (introduced in #322) to streaming TCP on the existing
  RPC port. New `FFSDSRpcServer::StreamLidar` method mirrors the
  sensor-stream pattern; bridge gains `lidarStreamThread()` that
  reads a fixed 24-byte stream header + total_points×16-byte
  payload. Solves two cross-platform wedge modes the chunked-UDP
  path could not avoid: Docker Desktop's userspace UDP proxy losing
  port bindings under sustained fragmented load (#286, observable
  on Mac without the host-networking toggle AND on Windows
  regardless of toggle), and WSL2 kernel UDP `rcvbuf` overflow
  dropping 28 % of LiDAR chunks on Windows. The original #322
  rationale (~7 MB/s macOS Docker Desktop TCP loopback cap) was
  fixed upstream over the 6+ Docker Desktop releases since then.
  Env-var fallback `IFSSIM_LIDAR_TRANSPORT=udp` preserves the
  chunked-UDP path. Sim's UDP broadcaster is gated off by default —
  bridges using the UDP fallback toggle it on via the new
  `enableLidarUdpBroadcast` / `disableLidarUdpBroadcast` RPCs.
  Verified on Mac (10.021 Hz steady) and Windows (10.0–10.4 Hz over
  sustained 30 s, ~95 k pts/scan).
- **`package_windows.sh` + `package_mac.sh` produce versioned zips**
  (this PR). Both scripts read `ProjectVersion` from
  `Config/DefaultGame.ini` and produce
  `dist/IFSSIM-v<X.Y.Z>-{Mac,Windows-x64}.zip` after staging.
  `dist/` is gitignored. Skip with `SKIP_ARCHIVE=1` during iterative
  cooking.

---

The above accumulator (Added / Changed since v0.1.0 scaffolding) and
the scaffolded feature list below both ship in this same v0.1.0 tag.
Reader can think of v0.1.0 as "everything since the first commit of
IFSSIM as a public project, up to 2026-05-14". Treating it as one
release rather than splitting into 0.0.x increments keeps the SemVer
history honest — the project hadn't been tagged before today.

### Added (scaffolded feature list)

The first cut intended for use outside the ISC Racing Team's internal
dev loop. The sim is feature-complete for FS-DV mission practice; the
items in **Known limitations** below are real but not blockers for
that use case. See `docs/QUICKSTART.md` for first-run instructions.

#### Sensors and vehicle model

- **LiDAR with Hesai ATX-S01 working principle.** Per-point intensity
  computed as `ρ × cos(θ_inc) × (R_ref / range)²`. Per-cone-material
  reflectance values from the datasheet (blue ≈ 0.15, yellow ≈ 0.50,
  orange ≈ 0.65) keyed by `CustomDepthStencilValue` written by the
  cone spawner; non-cone surfaces (asphalt, walls, sky) fall back to
  Rec.709 luminance of the rendered colour. GPU-decode path renders
  depth + colour, runs a compute shader, and async-readbacks 95 k pts
  per scan at 10 Hz.
- **IMU (BMI088 model)** at 400 Hz with Ornstein–Uhlenbeck bias drift,
  Gaussian white noise on accel + gyro.
- **GPS (NavSatFix)** at 10 Hz with Gaussian position noise + flat-Earth
  ENU↔WGS84 conversion.
- **GSS (Kistler Correvit SFII model)** at 100 Hz, body-frame velocity.
- **Cameras** — 2× compressed image streams over the RPC server.
- **Barometer** — standard altitude formula.
- **Vehicle model** — IFS-08 chassis, Chaos physics, EMRAX 228 MV
  motor with NX-tech LUT-based torque envelope, regen gated by
  battery cell-input current limit (not motor mechanical envelope).

#### Wire layer

- **TCP RPC server** on port 41451 — commands, queries, camera
  request/response, sensor stream, and (post-#482) LiDAR stream
  all multiplexed on this single port.
- **UDP broadcaster** on 41452 (sensor frames) + 41500 (LiDAR
  chunks, fallback only). Sensor UDP fanout is benign-but-unused
  at runtime (sensors ride the TCP RPC push). LiDAR UDP is the
  legacy path retained as an escape hatch via
  `IFSSIM_LIDAR_TRANSPORT=udp` on the bridge — production runs
  use TCP because UDP's chunked-fragmentation path has unreliable
  proxy behaviour on every Docker Desktop backend (#286, #482).
- **Optional `/lidar/Lidar1/viz` subsampled cloud** for browser-based
  viewers. Off by default; opt in with
  `LIDAR_VIZ_DECIMATION=4 ./tools/refresh-bridge.sh` to drop the
  Foxglove tab CPU from ~35 % to ~10 % at 1/4 spatial density.

#### ROS 2 bridge (Humble)

- Single integration point for all topics. Subscribers see:
  `gps`, `imu`, `gss`, `motor_rpm`, `tire_loads`,
  `testing_only/odom`, `lidar/Lidar1`, `lidar/Lidar1/viz`
  (when enabled), `camera/cam{1,2}/compressed`, `signal/go`,
  `signal/finished`, `testing_only/extra_info`, `testing_only/track`,
  plus standard `tf` / `tf_static`.
- Foxglove WebSocket bridge on port 8765 for visualisation.

#### Mission Control

- **FastAPI backend** (port 8000) — orchestrates the FS-DV lifecycle:
  load track → set event → start session → SLAM warm-up → release
  EBS → driving. Persistent connection cache, async telemetry
  WebSocket, idempotency on Start, atomic state file, bounded
  session log, path-traversal-safe track endpoints.
- **React frontend** (port 3000) — telemetry dashboard, track
  manager, scoring panel, session log. WS reconnect with
  exponential backoff, shape-validated frames, non-blocking confirm
  modal, accessible keyboard navigation.

#### Track system

- **CSV-based track format** (`cone_type,x,y` per row) consumed by
  `FSDSConeSpawner` and the `loadTrack` RPC.
- **10 built-in tracks** including FS-Rules-canonical
  `acceleration.csv`, `skidpad.csv`, `trackdrive*.csv`.
- **Random track generator** (`tools/random-track-generator/`) for
  procedural autocross-style tracks.
- **Track CSV validator** (`tools/validate_tracks.py`) gates every
  PR via CI — schema check, cone-type whitelist, ±500 m sanity
  bound on coordinates.

#### Referee + scoring

- **FS-Rules 2026 D 9.1.1** — single-run scoring formula across all
  four DV disciplines (Acceleration, Skidpad, Autocross, Trackdrive).
- **D 10 penalties** — DOO (per-event seconds), OC (DQ for Acc/Skid,
  +10 s for Autocross/Trackdrive), USS (DQ for DV disciplines, −50 pts
  for Trackdrive).
- **D 9.2.1 runtime cap** — DV Acc/Skid runs > 25 s are DQ'd.
- **Skidpad averaging** — score time = avg(right laps) + avg(left laps).
- 30 unit tests pin every branch of the scoring formula against
  hand-calculated examples.

#### Shipping pipeline

- **`package_mac.sh`** — produces `IFSSIM-Mac-Shipping.app`, signed
  with sandbox entitlements (network.server for RPC port 41451),
  with `tracks/` sibling, `settings.json` staged to UserSettingsDir,
  and `UECommandLine.txt` patched for windowed mode + 30 FPS cap.
  Zips into `dist/IFSSIM-v<X.Y.Z>-Mac.zip` at release time.
- **`package_windows.sh`** — Win64 Shipping, runs from Git Bash with
  RunUAT.bat, requires a Windows host with VS 2022 (UE5 cannot
  cross-compile to Windows from any other platform). Same set of
  side-effects as the Mac script: tracks/, settings.json,
  GameUserSettings.ini, UECommandLine.txt with absolute -project +
  windowed + ResX/ResY + FPS cap. Zips into
  `dist/IFSSIM-v<X.Y.Z>-Windows-x64.zip` at release time.

#### Continuous integration

- **PR gate** (`ci.yml`) — every PR to `dev`/`main` runs four jobs on
  free GitHub-hosted runners: bridge `colcon build`, Mission Control
  frontend (lint + typecheck + build), Mission Control backend
  (`pytest`, 69 unit tests covering path-traversal validators and
  scoring), and the track CSV validator. Total wall time ≤ 4 min.
  Cannot merge with a red status.
- **Release-on-tag workflows** (`package-{mac,linux,windows}.yml`) —
  trigger on version tag push, run on self-hosted platform-specific
  runners with UE5 5.7 installed.

#### Documentation

- **`docs/FUNCTIONALITIES.md`** — comprehensive technical reference
  for every system, sensor, RPC method, ROS 2 topic, and Mission
  Control endpoint.
- **`docs/autonomy_pipeline.md`** — end-to-end architecture (sim →
  bridge → SLAM/planning/control → Mission Control), with the
  integration contract every autonomy node should respect.
- **`docs/GETTING_STARTED_DOCKER.md`** — bringing up the full
  bridge + autonomy stack alongside the sim.
- **`docs/QUICKSTART.md`** — first-run instructions for someone who
  just wants to drive the sim.

### Known limitations

These are documented because they're real and an operator should be
aware of them; none block first-release usage.

- **IFS-08 physics asset CoG bias.** The `FormulaMesh_PhysicsAsset`
  ships with a forward-biased authored centre-of-mass that runtime
  `BodyInstance.COMNudge` overrides cannot fully correct — saturates
  non-monotonically. The load-transfer RPC reports the actual Chaos
  values so autonomy can consume *relative* wheel loads correctly,
  but the absolute distribution is biased. Tracked as **#142**;
  re-authoring the asset from a real SolidWorks model is the fix.
- **Lichtblick LiDAR flicker on Mac.** Browser-based pointcloud
  viewers (Foxglove web, Lichtblick web) deserialise the 1.5 MB/scan
  stream on the JS thread → 30–40 % CPU on a tab → occasional
  render hiccups that look like LiDAR flicker. Two mitigations:
  (a) use `LIDAR_VIZ_DECIMATION=4` to subscribe to the 1/4-density
  `/lidar/Lidar1/viz` topic; (b) use the native Foxglove Studio /
  Lichtblick desktop app instead of the browser.
- **Default-map BP** (`spline_cones_mini_orange`) has broken
  references that block cooking. `DefaultGame.ini` is scoped around
  it (`+DirectoriesToAlwaysCook` only includes the working
  `trafficones_scaled` subdirectory) so the sim still cooks; the BP
  itself needs a manual editor fix.
- **No autonomy submodule shipped with this release.** The sim runs
  standalone; the autonomy stack lives in a separate repository
  with its own release cadence and its own known issues
  (notably planner behaviour on tight turns, autonomy-side #180).

### Platform support

- **macOS 14+** with UE5 5.7 — first-class. Tested on Apple Silicon.
  Live LiDAR verified at the Hesai datasheet rate (10 Hz).
- **Windows 10/11** with UE5 5.7 — first-class. Verified end-to-end
  on Docker Desktop (WSL2 backend): live LiDAR + sensor stream both
  at nominal rates, Lichtblick reachable, autonomy pipeline drives.
- **Linux** — not in scope for v0.1.0. The build scripts can be
  adapted (RunUAT supports Linux Shipping cooks) but the release
  pipeline isn't wired up and the platform isn't on the tested
  matrix. Tracked for a future release.

[Unreleased]: https://github.com/isc-fs/IFSSIM/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/isc-fs/IFSSIM/releases/tag/v0.1.0
