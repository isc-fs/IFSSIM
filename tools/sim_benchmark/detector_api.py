"""The pipeline's cone detector, wherever its commit keeps it.

IFS09-DV-PIPELINE #44 split ``cone_detection.cone_detection`` into a package per stage and renamed the
node's module. A benchmark runs any pipeline commit, so what the benchmarks take from the detector goes
through here. ``STAGED`` says which layout this is. Needs ``cone_detection`` on the path (the
dv_pipeline_stack container).
"""

from __future__ import annotations

import importlib.util

STAGED = importlib.util.find_spec("cone_detection.detector") is not None  # since #44

if STAGED:
    from cone_detection.config import ConeDetectionConfig
    from cone_detection.fitting.alternative_fits import cone_fit_varpro
    from cone_detection.fitting.cone_classes import CONE_BIG_C, CONE_BIG_D, CONE_SMALL_C, CONE_SMALL_D
    from cone_detection.fitting.template_fit import cone_fit_template
    from cone_detection.ground.ransac import ransac2
else:
    from cone_detection.cone_detection import ConeDetectionConfig
    from cone_detection.cone_fit import _CONE_BIG_C as CONE_BIG_C
    from cone_detection.cone_fit import _CONE_BIG_D as CONE_BIG_D
    from cone_detection.cone_fit import _CONE_SMALL_C as CONE_SMALL_C
    from cone_detection.cone_fit import _CONE_SMALL_D as CONE_SMALL_D
    from cone_detection.cone_fit import cone_fit_template, cone_fit_varpro
    from cone_detection.ransac import ransac2

__all__ = [
    "CONE_BIG_C", "CONE_BIG_D", "CONE_SMALL_C", "CONE_SMALL_D", "STAGED", "ConeDetectionConfig",
    "cone_fit_template", "cone_fit_varpro", "detect_cones_timed", "pointcloud2_to_xyz", "ransac2",
    "ransac_threshold", "segment",
]


def pointcloud2_to_xyz(msg):
    """Decode a cloud exactly as the car does, with the node's own reader."""
    if STAGED:
        from cone_detection.conversions import pointcloud2_to_xyz as decode

        return decode(msg)
    from cone_detection.cone_detection_node import ConeDetectionNode

    return ConeDetectionNode.pointcloud2_to_xyz(msg)


def ransac_threshold(cfg) -> float:
    """RANSAC's inlier distance (m); one setting for every ground method since #44."""
    return cfg.ground_threshold_m if STAGED else cfg.ransac_threshold


def segment(xyz, cfg):
    """``(labels, points)``: the DBSCAN label of each above-ground point (-1: noise), ground frame."""
    if STAGED:
        from cone_detection.detector import RealtimeConeDetector

        seg = RealtimeConeDetector(cfg).detect(xyz).segmentation
        return seg.labels, seg.above_ground_xyz
    from cone_detection.cone_detection import clustering_separation_rt

    labels, points, _ = clustering_separation_rt(xyz, cfg)
    return labels, points


def detect_cones_timed(strategy, xyz, stage: dict[str, float]):
    """``strategy.detect_cones`` with its per-stage timings in ``stage``."""
    if STAGED:  # the RANSAC subsample is a setting there (ransac_iter_subsample_max, 5000)
        return strategy.detect_cones(xyz, stage_timings=stage)
    return strategy.detect_cones(xyz, stage_timings=stage, ransac_iter_subsample_max=5000)
