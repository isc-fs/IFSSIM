"""Which way round a bag's /steering_angle is (slam_metrics.steering_angle_sign)."""

import sys
import unittest
from pathlib import Path
from types import ModuleType, SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import run_onboard_replay
from slam_metrics import steering_angle_sign


def _imu(wz: float) -> SimpleNamespace:
    return SimpleNamespace(angular_velocity=SimpleNamespace(z=wz))


class SteeringAngleSignTest(unittest.TestCase):
    def _sign(self, steer: float, wz: float, n: int = 100) -> float:
        events = [(i * 10_000_000, "/imu", _imu(wz)) for i in range(n)]
        return steering_angle_sign(events, [(0, steer)])

    def test_left_positive_is_kept(self) -> None:
        self.assertEqual(self._sign(0.1, 0.5), 1.0)
        self.assertEqual(self._sign(-0.1, -0.5), 1.0)

    def test_right_positive_is_flipped(self) -> None:
        self.assertEqual(self._sign(0.1, -0.5), -1.0)

    def test_too_few_turns_keeps_the_cars_convention(self) -> None:
        self.assertEqual(self._sign(0.1, -0.5, n=10), 1.0)
        self.assertEqual(self._sign(0.0, -0.5), 1.0)


class ReplaySignOnASimBagTest(unittest.TestCase):
    """/imu carries sim time and /steering_angle only the bag's wall clock, ages apart."""

    def test_an_old_and_a_new_sim_bag(self) -> None:
        wall = 1_780_000_000 * 10**9
        for steer, to_command in ((0.1, -1.0), (-0.1, 1.0)):  # turning left, new bag then old
            msgs = []
            for i in range(100):
                sim = i * 10_000_000
                header = SimpleNamespace(stamp=SimpleNamespace(sec=sim // 10**9, nanosec=sim % 10**9))
                msgs.append(("/steering_angle", SimpleNamespace(data=steer), wall + sim - 1))
                msgs.append(("/imu", SimpleNamespace(header=header, angular_velocity=SimpleNamespace(z=0.5)), wall + sim))
            left = iter(msgs)
            reader = SimpleNamespace(has_next=lambda: left.__length_hint__() > 0, read_next=lambda: next(left))
            serialization = ModuleType("rclpy.serialization")
            serialization.deserialize_message = lambda raw, cls: raw
            with mock.patch.dict(sys.modules, {"rclpy": ModuleType("rclpy"), "rclpy.serialization": serialization}), \
                    mock.patch.object(run_onboard_replay, "_open_bag", lambda _: reader), \
                    mock.patch.object(run_onboard_replay, "_topic_classes", lambda _: {"/imu": None, "/steering_angle": None}):
                self.assertEqual(run_onboard_replay.steering_to_command_sign(Path("bag")), to_command)


if __name__ == "__main__":
    unittest.main()
