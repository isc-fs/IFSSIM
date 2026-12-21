"""Which LiDAR topic the benchmarks read from a bag, and which one a new bag records."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import capture_benchmark_bag  # noqa: E402
import common  # noqa: E402
import slam_metrics  # noqa: E402


@pytest.mark.parametrize(
    ("topics", "want"),
    [
        (["/imu", "/lidar/Lidar1"], "/lidar/Lidar1"),  # a bag from before the topic was renamed
        (["/imu", "/lidar_points"], "/lidar_points"),
        (["/lidar_points", "/lidar/Lidar1"], "/lidar/Lidar1"),  # both: as before
        (["/imu"], "/lidar/Lidar1"),  # none: the benchmark says it is missing
    ],
)
def test_bag_lidar_topic(tmp_path: Path, topics: list[str], want: str) -> None:
    lines = "".join(f"    - topic_metadata:\n        name: {t}\n" for t in topics)
    (tmp_path / "metadata.yaml").write_text(f"rosbag2_bagfile_information:\n{lines}")
    assert common.bag_lidar_topic(tmp_path) == want


def test_a_new_bag_records_the_topic_the_bridge_publishes() -> None:
    assert "/lidar_points" in capture_benchmark_bag.DEFAULT_TOPICS


@pytest.mark.parametrize(
    ("topics", "want"),
    [
        ({"/imu", "/testing_only/track", "/lidar/Lidar1"}, "/lidar/Lidar1"),
        ({"/imu", "/testing_only/track", "/lidar_points"}, "/lidar_points"),
        ({"/lidar_points", "/lidar/Lidar1"}, "/lidar/Lidar1"),  # never both: one injection per scan
        ({"/imu", "/testing_only/track"}, "/testing_only/track"),
    ],
)
def test_the_slam_benchmark_times_ground_truth_cones_by_the_bags_lidar(topics: set[str], want: str) -> None:
    assert slam_metrics.gt_cone_trigger(topics) == want
