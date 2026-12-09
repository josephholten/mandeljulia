"""Render reference images with Jan's MandelJulia.py, unmodified.

Runs the real application main loop and drives it through its own bookmark
and F12 export paths, so every image comes from exactly the renderer users see.
One process renders all requested scenes; settings are reset to the startup
baseline before each scene, so scenes do not leak into each other.

    .venv/bin/python reference/render.py                  # all scenes, full size
    .venv/bin/python reference/render.py --preview        # quick 480x360 drafts
    .venv/bin/python reference/render.py mandelbrot julia_rabbit

Scene files live in reference/scenes/<name>.json:

    {
      "title": "...", "description": "...",
      "settings": {...},              # MandelJulia setting names, merged over the baseline
      "camera": {
        "position": [x, y, z, w],
        "basis": ["z", "w", "x", "y"],  # world axes of local right, up, forward, 4th
        "rotations": [[i, j, degrees]], # optional, applied in camera space afterwards
        "rotation": [[...4x4...]],      # alternative to basis/rotations
        "target": [x, y, z, w],         # with "distance" instead of "position":
        "distance": 3.0                 #   orbit camera looking at target
      },
      "light": [x, y, z, w],           # absolute, or
      "light": {"camera": [r, u, f, o]} # offset in the camera frame (right, up, forward, 4th)
    }

World coordinates in complex mode are (x, y, z, w) = (Re z0, Im z0, Re c, Im c).
"""

from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT))

import MandelJulia as mj  # noqa: E402

AXES = {"x": 0, "y": 1, "z": 2, "w": 3}

# Reference quality: well above interactive, far below Jan's 8000x6000 defaults.
FULL = {
    "WIDTH": 800, "HEIGHT": 600,
    "SCREENSHOT_WIDTH": 1600, "SCREENSHOT_HEIGHT": 1200,
    "SCREENSHOT_ITERATIONS": 600, "SCREENSHOT_MAX_STEPS": 3000,
    "SCREENSHOT_STEP_SIZE": 0.001, "SCREENSHOT_SHADOW_STEPS": 400,
    "SCREENSHOT_TILE_SIZE": 400,
}
PREVIEW = {
    "WIDTH": 480, "HEIGHT": 360,
    "SCREENSHOT_WIDTH": 480, "SCREENSHOT_HEIGHT": 360,
    "SCREENSHOT_ITERATIONS": 300, "SCREENSHOT_MAX_STEPS": 1200,
    "SCREENSHOT_STEP_SIZE": 0.002, "SCREENSHOT_SHADOW_STEPS": 120,
    "SCREENSHOT_TILE_SIZE": 480,
}


def camera_rotation(spec: dict) -> np.ndarray:
    if "rotation" in spec:
        rotation = np.asarray(spec["rotation"], dtype=np.float64)
    else:
        basis = spec.get("basis", ["x", "y", "z", "w"])
        rotation = np.zeros((4, 4))
        for column, axis in enumerate(basis):
            sign = -1.0 if axis.startswith("-") else 1.0
            rotation[AXES[axis.lstrip("-")], column] = sign
        if np.linalg.det(rotation) < 0.0:
            rotation[:, 3] *= -1.0
    for i, j, degrees in spec.get("rotations", []):
        rotation = mj.apply_rotation(rotation, i, j, math.radians(degrees))
    rotation = np.asarray(rotation, dtype=np.float64)
    if not np.allclose(rotation.T @ rotation, np.eye(4), atol=1e-5):
        raise ValueError("camera rotation is not orthonormal")
    return rotation


def scene_bookmark(scene: dict, baseline: dict, quality: dict) -> dict:
    settings = dict(baseline["settings"])
    settings.update(quality)
    settings.update(scene.get("settings", {}))
    camera = scene.get("camera", {})
    rotation = camera_rotation(camera)
    if "position" in camera:
        position = np.asarray(camera["position"], dtype=np.float64)
    else:
        target = np.asarray(camera.get("target", [0.0, 0.0, 0.0, 0.0]), dtype=np.float64)
        position = target - camera.get("distance", 3.0) * rotation[:, 2]
    light = scene.get("light", [0.0, 0.0, -1.5, 0.0])
    if isinstance(light, dict):
        light = position + rotation @ np.asarray(light["camera"], dtype=np.float64)
    return {
        "settings": settings,
        "camera_position": position.tolist(),
        "camera_rotation": rotation.tolist(),
        "light_position": list(map(float, light)),
        "move_speed": baseline.get("move_speed", mj.MOVE_SPEED),
    }


def git_describe() -> str:
    try:
        return subprocess.run(
            ["git", "describe", "--always", "--dirty"], cwd=ROOT,
            capture_output=True, text=True, check=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("scenes", nargs="*", help="scene names or .json paths (default: all)")
    parser.add_argument("--preview", action="store_true", help="small, fast drafts")
    parser.add_argument("--out", type=Path, help="output directory")
    parser.add_argument("--timeout", type=float, default=120.0,
                        help="seconds a scene may wait before its export starts")
    args = parser.parse_args()

    scene_dir = HERE / "scenes"
    names = args.scenes or sorted(p.stem for p in scene_dir.glob("*.json"))
    paths = [Path(n) if n.endswith(".json") else scene_dir / f"{n}.json" for n in names]
    scenes = [(path.stem, json.loads(path.read_text())) for path in paths]
    quality = PREVIEW if args.preview else FULL
    out_dir = args.out or (HERE / ("preview" if args.preview else "images"))
    out_dir.mkdir(parents=True, exist_ok=True)

    # Module-level configuration read by Jan's code at runtime.
    mj.WIDTH, mj.HEIGHT = quality["WIDTH"], quality["HEIGHT"]
    mj.SCREENSHOT_DIRECTORY = out_dir
    mj.SCREENSHOT_TILE_DIRECTORY = out_dir / "_temporary_tiles"
    mj.PERFORMANCE_DIAGNOSTICS_ENABLED = False
    # The loop skips rendering while unfocused; references must not depend on focus.
    mj.application_has_focus = lambda *_args, **_kwargs: True

    manifest_path = out_dir / "manifest.json"
    previous = json.loads(manifest_path.read_text()) if manifest_path.exists() else {}
    manifest = {"source": git_describe(), "quality": quality,
                "scenes": previous.get("scenes", {}) if previous.get("quality") == quality else {}}
    pending = list(scenes)
    failures = []
    current = {"name": None, "frames": 0, "idle": 0, "started": 0.0, "shot": False}
    holder = {}

    original_screenshot = mj.save_high_resolution_screenshot

    def finish(error=None, **entry):
        name = current["name"]
        if error is not None:
            failures.append(name)
            entry["error"] = error
            print(f"[reference] {name}: FAILED: {error}", file=sys.stderr, flush=True)
        manifest["scenes"][name] = entry
        current["name"] = None

    def screenshot(*a, **kw):
        # Jan's loop swallows exceptions from the export, so never raise here:
        # always finish the scene, or the driver would wait for it forever.
        try:
            before = set(out_dir.glob("*.png"))
            export_started = time.perf_counter()
            original_screenshot(*a, **kw)
            export_seconds = time.perf_counter() - export_started
            created = sorted(set(out_dir.glob("*.png")) - before, key=lambda p: p.stat().st_mtime)
            if not created:
                raise RuntimeError("export produced no PNG")
            target = out_dir / f"{current['name']}.png"
            sidecar = created[-1].with_suffix(".json")
            created[-1].replace(target)
            if sidecar.exists():
                sidecar.replace(target.with_suffix(".json"))
        except Exception as error:  # noqa: BLE001 - reported per scene
            finish(f"{type(error).__name__}: {error}")
            return
        elapsed = time.perf_counter() - current["started"]
        print(f"[reference] {current['name']}: {target} "
              f"(export {export_seconds:.1f} s, total {elapsed:.1f} s)", flush=True)
        finish(export_seconds=round(export_seconds, 2), total_seconds=round(elapsed, 2))

    mj.save_high_resolution_screenshot = screenshot

    class State(mj.RuntimeState):
        def __init__(self, *a, **kw):
            super().__init__(*a, **kw)
            holder["state"] = self

    mj.RuntimeState = State

    class Driver(mj.SettingsWindow):
        def set_compile_progress(self, message, active=True):
            self._reference_compiling = active
            super().set_compile_progress(message, active)

        def update(self):
            super().update()
            state = holder.get("state")
            if state is None:
                return
            if "baseline" not in holder:
                holder["baseline"] = self.get_current_state()
            if current["name"] is None:
                if not pending:
                    state.running = False
                    return
                name, scene = pending.pop(0)
                current.update(name=name, frames=0, idle=0, shot=False,
                               started=time.perf_counter())
                print(f"[reference] {name}: {scene.get('title', '')}", flush=True)
                try:
                    bookmark = scene_bookmark(scene, holder["baseline"], quality)
                    self._apply_bookmark_settings(bookmark)
                    self.on_teleport(bookmark)
                except Exception as error:  # noqa: BLE001 - reported per scene
                    finish(f"{type(error).__name__}: {error}")
                return
            if time.perf_counter() - current["started"] > args.timeout:
                finish(f"no export within {args.timeout:.0f} s")
                return
            current["frames"] += 1
            compiling = getattr(self, "_reference_compiling", False)
            current["idle"] = 0 if compiling else current["idle"] + 1
            # Let settings propagate and any variant build finish before exporting.
            if not current["shot"] and current["frames"] >= 5 and current["idle"] >= 5:
                current["shot"] = True
                state.take_screenshot = True

    mj.SettingsWindow = Driver
    mj.main()

    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    if pending or current["name"] is not None:
        print("[reference] stopped before all scenes were rendered", file=sys.stderr)
        return 1
    if failures:
        print(f"[reference] failed: {', '.join(failures)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
