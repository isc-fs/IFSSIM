"""Which way round a bag's /steering_angle is (slam_metrics.steering_angle_sign)."""

import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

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


if __name__ == "__main__":
    unittest.main()
