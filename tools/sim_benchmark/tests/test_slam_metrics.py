from __future__ import annotations

import math
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from slam_metrics import (  # noqa: E402
    MapPoint,
    PoseStepSample,
    aggregate_map_match,
    aggregate_pose_steps,
    odom_frame_to_gt_aligned,
    pose_err_m,
    world_pose_to_aligned,
    yaw_err,
    _sample_latest_before,
    _state_to_pose3,
)


def _has_gtsam() -> bool:
    try:
        import gtsam  # noqa: F401

        return True
    except ImportError:
        return False


@unittest.skipUnless(_has_gtsam(), "gtsam not installed")
class OdomFrameAlignedTest(unittest.TestCase):
    def test_sync_is_origin(self) -> None:
        sync = _state_to_pose3(3.0, 4.0, 0.2)
        x, y, yaw = odom_frame_to_gt_aligned(sync, 3.0, 4.0, 0.2)
        self.assertAlmostEqual(x, 0.0, places=5)
        self.assertAlmostEqual(y, 0.0, places=5)
        self.assertAlmostEqual(yaw, 0.0, places=5)


@unittest.skipUnless(_has_gtsam(), "gtsam not installed")
class WorldPoseAlignedTest(unittest.TestCase):
    def test_identity_at_origin(self) -> None:
        import gtsam
        import numpy as np

        gt0 = gtsam.Pose3(gtsam.Rot3.Yaw(0.1), np.array([5.0, 2.0, 0.0]))
        x, y, yaw = world_pose_to_aligned(gt0, 5.0, 2.0, 0.1)
        self.assertAlmostEqual(x, 0.0, places=5)
        self.assertAlmostEqual(y, 0.0, places=5)
        self.assertAlmostEqual(yaw, 0.0, places=5)

    def test_offset_pose(self) -> None:
        import gtsam
        import numpy as np

        gt0 = gtsam.Pose3(gtsam.Rot3.Yaw(0.0), np.array([0.0, 0.0, 0.0]))
        x, y, _ = world_pose_to_aligned(gt0, 3.0, 4.0, 0.0)
        self.assertAlmostEqual(x, 3.0, places=5)
        self.assertAlmostEqual(y, 4.0, places=5)


class AggregateMapMatchTest(unittest.TestCase):
    def test_greedy_match(self) -> None:
        gt = [MapPoint(0, 0), MapPoint(5, 0)]
        slam = [MapPoint(0.1, 0.0), MapPoint(5.2, 0.0), MapPoint(99, 99)]
        stats = aggregate_map_match(gt, slam, gate_m=0.5)
        self.assertEqual(stats.matched, 2)
        self.assertEqual(stats.false_positive, 1)
        self.assertEqual(stats.false_negative, 0)


class SampleLatestBeforeTest(unittest.TestCase):
    def test_hold_last_value(self) -> None:
        series = [(100, 1.0), (200, 2.0), (300, 3.0)]
        self.assertIsNone(_sample_latest_before(series, 50))
        self.assertAlmostEqual(_sample_latest_before(series, 150), 1.0)
        self.assertAlmostEqual(_sample_latest_before(series, 300), 3.0)


class AggregatePoseStepsTest(unittest.TestCase):
    def test_imu_filter_stats(self) -> None:
        steps = [
            PoseStepSample(
                t_s=1.0,
                event="imu",
                gt_x=0.0,
                gt_y=0.0,
                gt_yaw=0.0,
                filter_err_m=0.1,
                filter_err_delta_m=0.05,
            ),
            PoseStepSample(
                t_s=2.0,
                event="imu",
                gt_x=1.0,
                gt_y=0.0,
                gt_yaw=0.0,
                filter_err_m=0.3,
                filter_err_delta_m=0.2,
            ),
            PoseStepSample(
                t_s=3.0,
                event="cone",
                gt_x=1.0,
                gt_y=0.0,
                gt_yaw=0.0,
                slam_err_m=0.5,
            ),
        ]
        stats = aggregate_pose_steps(steps, event="imu")
        self.assertEqual(stats["steps"], 2)
        self.assertAlmostEqual(stats["mean_err_m"], 0.2)
        self.assertAlmostEqual(stats["max_err_m"], 0.3)
        self.assertIn("mean_step_delta_m", stats)

    def test_imu_only_stats(self) -> None:
        steps = [
            PoseStepSample(
                t_s=1.0,
                event="imu",
                gt_x=0.0,
                gt_y=0.0,
                gt_yaw=0.0,
                imu_only_err_m=1.0,
                imu_only_err_delta_m=0.5,
            ),
            PoseStepSample(
                t_s=2.0,
                event="imu",
                gt_x=1.0,
                gt_y=0.0,
                gt_yaw=0.0,
                imu_only_err_m=3.0,
                imu_only_err_delta_m=2.0,
            ),
        ]
        stats = aggregate_pose_steps(steps, event="imu", err_field="imu_only_err_m")
        self.assertEqual(stats["steps"], 2)
        self.assertAlmostEqual(stats["mean_err_m"], 2.0)
        self.assertIn("mean_step_delta_m", stats)

    def test_prefix_specific_yaw_stats(self) -> None:
        steps = [
            PoseStepSample(
                t_s=1.0,
                event="imu",
                gt_x=0.0,
                gt_y=0.0,
                gt_yaw=0.0,
                wheel_err_m=1.0,
                wheel_yaw_err_rad=math.radians(5.0),
                supervisor_err_m=2.0,
                supervisor_yaw_err_rad=math.radians(7.0),
                slam_yaw_err_rad=math.radians(99.0),
            ),
        ]
        wheel = aggregate_pose_steps(steps, event="imu", err_field="wheel_err_m")
        supervisor = aggregate_pose_steps(
            steps,
            event="imu",
            err_field="supervisor_err_m",
        )
        self.assertAlmostEqual(wheel["mean_yaw_err_deg"], 5.0)
        self.assertAlmostEqual(supervisor["mean_yaw_err_deg"], 7.0)

    def test_pose_err_and_yaw(self) -> None:
        self.assertAlmostEqual(pose_err_m(0, 0, 3, 4), 5.0)
        self.assertAlmostEqual(abs(yaw_err(0.1, -0.1)), 0.2, places=5)

class ConeNoiseTest(unittest.TestCase):
    def test_seeded_and_grows_with_the_level(self):
        import random

        from perception_metrics import Cone2D
        from slam_metrics import noisy_cones

        cones = [Cone2D(x=1.0, y=2.0, color=1, track_idx=3), Cone2D(x=5.0, y=-1.0)]
        a = noisy_cones(cones, 0.05, random.Random(0))
        self.assertEqual(a, noisy_cones(cones, 0.05, random.Random(0)))
        b = noisy_cones(cones, 0.10, random.Random(0))
        for c, small, big in zip(cones, a, b):
            self.assertNotEqual((c.x, c.y), (small.x, small.y))
            self.assertAlmostEqual(big.x - c.x, 2 * (small.x - c.x))
            self.assertEqual((small.color, small.track_idx), (c.color, c.track_idx))
        self.assertEqual(noisy_cones(cones, 0.0, random.Random(0)), cones)

def _has_slam() -> bool:
    try:
        import cone_slam.cone_graph_slam_node  # noqa: F401
        import rclpy  # noqa: F401

        return _has_gtsam()
    except ImportError:
        return False


@unittest.skipUnless(_has_slam(), "needs the pipeline's SLAM node (run in the stack's image)")
class MapOriginTest(unittest.TestCase):
    """A bag that begins with the car moving: SLAM's map starts at the first scan after the calibration."""

    def _replay(self, still_s: float = 0.0, **kwargs):
        """6 s around a circle, at speed once ``still_s`` seconds have passed."""
        from nav_msgs.msg import Odometry
        from sensor_msgs.msg import Imu, PointCloud2

        from perception_metrics import WorldCone
        from slam_metrics import replay_slam

        speed, radius = 5.0, 10.0

        def odom(t_ns: int) -> Odometry:
            moving = t_ns * 1e-9 >= start * 1e-9 + still_s
            v = speed if moving else 0.0
            a = speed * (t_ns * 1e-9 - (start * 1e-9 + still_s if still_s else 0.0)) / radius if moving else 0.0
            m = Odometry()
            m.header.stamp.sec, m.header.stamp.nanosec = divmod(t_ns, 10**9)
            m.pose.pose.position.x, m.pose.pose.position.y = radius * math.sin(a), radius * (1 - math.cos(a))
            m.pose.pose.orientation.z, m.pose.pose.orientation.w = math.sin(a / 2), math.cos(a / 2)
            m.twist.twist.linear.x, m.twist.twist.angular.z = v, v / radius
            return m

        events, truth = [], []
        start = 10**12
        for i in range(1200):  # 6 s: 3 of calibration, 3 of mapping
            t = start + i * 5_000_000
            imu = Imu()
            imu.header.stamp = odom(t).header.stamp
            v = odom(t).twist.twist.linear.x
            imu.linear_acceleration.y, imu.linear_acceleration.z = v**2 / radius, 9.81
            imu.angular_velocity.z = v / radius
            events.append((t, "/imu", imu))
            if i % 2 == 0:
                truth.append((t, odom(t)))
                events += [(t, "/testing_only/odom", odom(t)), (t, "/odom", odom(t))]
            if i % 20 == 10:  # 10 Hz, half a period off the calibration's end
                scan = PointCloud2()
                scan.header.stamp = odom(t).header.stamp
                events.append((t, "/lidar_points", scan))
        # a corridor of cones around the circle
        track = [WorldCone(r * math.sin(a), radius - r * math.cos(a), 0)
                 for a in (k * math.pi / 12 for k in range(24)) for r in (radius - 2.0, radius + 2.0)]

        return replay_slam(events, odom_msgs=truth, world_track=track, strategy="trackdrive", sync_ns=start, **kwargs)

    def test_no_error_from_the_metres_driven_before_the_first_scan(self) -> None:
        out = self._replay()

        first = out.samples[0]
        self.assertLess(first.err_m, 0.02)
        self.assertLess(abs(first.yaw_err_rad), 0.005)
        self.assertEqual(out.map_stats.false_positive, 0)
        self.assertLess(out.map_stats.mean_match_err_m, 0.08)

    def test_a_car_that_stood_still_keeps_its_steps_from_the_calibration_on(self) -> None:
        out = self._replay(still_s=4.0)

        self.assertLess(out.pose_steps[0].t_s, out.samples[0].t_s - 0.02)

    def test_the_imu_model_is_left_alone_however_it_was_asked_for(self) -> None:
        out = self._replay(param_overrides={"motion_model": "imu"})

        self.assertLess(out.pose_steps[0].t_s, out.samples[0].t_s - 0.02)


if __name__ == "__main__":
    unittest.main()
