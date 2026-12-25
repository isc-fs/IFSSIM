# ifsbench, vendored

A verbatim copy of what the sim's Benchmarks page needs from the benchweb's client library
(`isc-fs/IFS-DV-BENCHWEB`, commit `b540eb0002e14f99d095172945f18ee65cb5badd`):

| here          | there                              | used for                                             |
|---------------|------------------------------------|------------------------------------------------------|
| `__init__.py` | `cli/ifsbench/__init__.py`         | the package                                          |
| `client.py`   | `cli/ifsbench/client.py`           | sign-in (device flow), runners, jobs                 |
| `snapshot.py` | `cli/ifsbench/snapshot.py`         | "my working copy" as a commit on `refs/bench/...`    |
| `bundle.py`   | `agent/ifs_runner/bundle.py`       | the results bundle a runner uploads (keep in benchweb) |
| `naming.py`   | `cli/ifsbench/naming.py`           | the job name that writes itself (`POST /api/bench/name`) |
| `name_cases.json` | `cli/tests/name_cases.json`    | its test cases, which the benchweb and `ifsbench` run too |
| `foxglove.py` | `cli/ifsbench/foxglove.py`         | the Foxglove button: `serve_foxglove`, ws://localhost:8767 to a running job (needs `websockets`) |

Mission Control's backend imports it (`/ifssim_tools/ifsbench`); `snapshot.py` needs only the
standard library, so `run_spec.py --snapshot` runs it on the host, where the working copy and
the git credentials are. Don't edit these files here: change them in IFS-DV-BENCHWEB, then copy
them again and update the commit above (`tools/ifsbench/sync.sh <path to IFS-DV-BENCHWEB>`).
