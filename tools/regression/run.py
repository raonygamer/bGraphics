#!/usr/bin/env python3
"""Record the regression scenes with several builds of bGraphics, then score them.

Each build is a version installed in bRunner/run/mods, or the folder of a built package. The first is the baseline and runs
twice: the difference between its two runs is the noise every other build is judged against.

    tools/regression/run.py 0.26.52 out/build/linux-release/mods/bgraphics
"""

import argparse
import contextlib
import fcntl
import json
import os
import pathlib
import runpy
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from math import cos, sin

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
RUNNER = ROOT.parent / "bRunner"
UUID = "6a1afe38-933e-4aa2-9efd-1cf263771839"
RECORDER = "3f0a1c52-5d0e-4f0b-9a57-6b1d2c8e7f41"
PORT = 19673
EYES = 1.45   # Metres from a standing player's feet to the eyes.
LEAD = 900    # World ticks, of 1/60 s, from a stage's beginning to the first picture.
AIM = 60      # Last ticks of the lead, during which the recorder holds the camera.
SETTLE = 120  # Frames for filters and upscaler at the first view.
BLACK = 16    # Brightness, of 255, no pixel reaches while a stage has yet to fade in. Dark views pass 100.


def package(build):
    """Return the package folder of an installed version or a path."""
    for folder in (RUNNER / "run/mods" / f"bgraphics@{build}", pathlib.Path(build)):
        if (folder / "mod.json").is_file():
            return folder.resolve()
    sys.exit(f"{build}: no such version or package")


def runtime():
    """Return the package folder of the newest bundled bFoundry, the one bRunner loads."""
    folders = [manifest.parent for manifest in (RUNNER / "run/mods/bundled").glob("bfoundry@*/mod.json")]
    if not folders:
        sys.exit("no bundled bFoundry: build bRunner first")
    return max(folders, key=lambda folder: [int(number) for number in folder.name.partition("@")[2].split(".")])


def running():
    """Return whether any game runs, the user's included."""
    return subprocess.run(["pgrep", "-x", "brunner"], capture_output=True).returncode == 0


def keep(packages, builds, recorder):
    """Copy what the runs load, so that a build finishing meanwhile cannot change it between them."""
    shutil.copytree(runtime(), packages / "bfoundry")
    shutil.copytree(recorder, packages / "recorder")
    return [pathlib.Path(shutil.copytree(build, packages / str(index))) for index, build in enumerate(builds)]


def prepare(profile, mod, packages):
    """Build a private profile, so that no run touches the user's saves or settings."""
    mods = profile / "mods"
    shutil.copytree(RUNNER / "run/storage", profile / "storage")
    shutil.copytree(packages / "bfoundry", mods / "bundled/bfoundry")
    version = json.loads((mod / "mod.json").read_text())["version"]
    shutil.copytree(mod, mods / f"{UUID}@{version}")
    shutil.copytree(packages / "recorder", mods / f"{RECORDER}@1.0.0")
    for name, settings in json.loads((HERE / "settings.json").read_text()).items():
        (mods / "data" / name).mkdir(parents=True)
        (mods / "data" / name / "settings.json").write_text(json.dumps(settings, indent=2))
    (mods / "enabled.json").write_text(json.dumps({"enabled": {UUID: True, RECORDER: True}, "versions": {}}))


class Game:
    """One game process, driven through the runtime's debugger."""

    def __init__(self, profile):
        os.environ["BRUNNER_DEBUG_TOKEN"] = secrets.token_hex(32)
        environment = os.environ | {"SDL_VIDEO_DRIVER": "x11", "SDL_AUDIO_DRIVER": "dummy", "SDL_JOYSTICK_HIDAPI": "0",
                                    "SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT": "0xFFFF/0xFFFF", "MANGOHUD": "0"}
        self.request = runpy.run_path(str(RUNNER / "packages/bFoundry/tools/debug-client.py"))["request"]
        self.log = (profile / "log").open("w")
        self.process = subprocess.Popen(
            [RUNNER / "out/build/linux-release/bin/brunner", f"--game={RUNNER / 'run/game.iso'}", f"--mods={profile / 'mods'}",
             f"--hdd={profile / 'storage'}", f"--debug-http={PORT}", "--debug-write"],
            cwd=profile, stdout=self.log, stderr=self.log, env=environment)
        self.wait(lambda: "error" not in self.call("status"), 60, "the debugger")

    def call(self, command, **arguments):
        try:
            status, result = self.request(PORT, command, arguments)
        except (OSError, ValueError) as error:
            return {"error": str(error)}
        return result if status == 200 else {"error": f"{status} {result}"}

    def wait(self, ready, limit, what):
        deadline = time.monotonic() + limit
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"the game exited while waiting for {what}")
            if ready():
                return
            time.sleep(.05)
        raise RuntimeError(f"no sign of {what} after {limit} s")

    def enter(self, scenario, aimed):
        """Start the stage over and put the player at a view in it, looking along it if `aimed`.

        Some missions keep the player's eyes where they want them at first. The recorder holds the camera by itself, so only
        a shot has to wait for them.
        """
        self.wait(lambda: "error" not in self.call("scenario", **scenario, restart=True), 20, "the scenario command")

        def arrived():
            step = self.call("mission").get("scenario", {})
            if step.get("step") == "failed":
                raise RuntimeError(f"scenario failed: {step.get('reason')}")
            return step.get("step") in (("ready",) if aimed else ("placing", "ready"))

        time.sleep(.1)
        self.wait(arrived, 95, "the scenario")

    def record(self, name, scenario, track, weapon=None):
        """Record a track from the stage's beginning and return its status once the file is complete."""
        self.wait(lambda: "error" not in self.call("bgraphics-recorder.play", name=name, **track), 20, "the recorder")
        self.enter(scenario, track["fire"] > 0)
        if weapon:
            result = self.call("player", action="weapon", weapon=weapon, rounds=8)
            if not result.get("ok"):
                raise RuntimeError(f"{name}: failed to equip {weapon}: {result}")
            self.wait(lambda: self.call("mission").get("player", {}).get("weapon") == weapon, 10, weapon)
        frame = self.call("bgraphics-recorder.status").get("frame")
        if frame is None or frame > track["lead"] - max(AIM, track["fire"]):
            raise RuntimeError(f"{name}: at the view in frame {frame}, too late for a lead of {track['lead']}")
        progress = (frame, 0)
        advanced = time.monotonic()
        while True:
            time.sleep(.2)
            status = self.call("bgraphics-recorder.status")
            if status.get("state") == "done":
                return status | {"arrival": frame}
            if status.get("state") == "failed" or self.process.poll() is not None:
                raise RuntimeError(f"{name}: {status.get('reason', 'the game exited')}")
            # The world advances through the lead and settling period before
            # the first image. A capped run can spend over 30 seconds there.
            current = status.get("frame", 0), status.get("written", 0)
            if current > progress:
                progress = current
                advanced = time.monotonic()
            elif time.monotonic() - advanced > 30:
                raise RuntimeError(f"{name}: stuck on frame {progress[0]} after {progress[1]} pictures, {status}")

    def close(self):
        self.process.terminate()
        try:
            self.process.wait(5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.log.close()


def keys(scenario, path):
    """Turn offsets [right, up, forward, heading, pitch] into poses around a view."""
    (x, y, z), heading, pitch = scenario["position"], scenario["heading"], scenario["pitch"]
    return [[x + right * cos(heading) + forward * sin(heading), y + EYES + up, z - right * sin(heading) + forward * cos(heading), heading + turn, pitch + tilt]
            for right, up, forward, turn, tilt in path]


def black(file, size):
    """Return whether a recording begins or ends without a picture, which would compare as perfect."""
    with file.open("rb") as pictures:
        first = pictures.read(size)
        pictures.seek(-size, os.SEEK_END)
        return min(max(first), max(pictures.read(size))) < BLACK


def inside(profile, output, scenes):
    """Record every scene in one game. Runs on the private display."""
    game = Game(profile)
    recordings = profile / "mods/data/bgraphics-recorder/recordings"
    results = {}
    try:
        game.wait(lambda: "error" not in game.call("bgraphics-recorder.status"), 20, "the recorder, see the game's log")
        for scene in scenes:
            name = scene["name"]
            try:
                track = {"keys": keys(scene["scenario"], scene["path"]), "steps": scene["steps"], "lead": scene.get("lead", LEAD), "fire": scene.get("fire", 0)}
                # A blast needs an absolute check while the light changes. Holding a tick
                # for a second recording would give the light time to converge.
                parts = {"motion": {"settle": 0 if scene.get("fire") else SETTLE}}
                if "blast" not in scene:
                    parts["settled"] = {"settle": SETTLE, "hold": scene["hold"], "average": scene["average"]}
                arrivals = []
                for part, timing in parts.items():
                    clip = game.record(part, scene["scenario"], track | timing, scene.get("weapon"))
                    arrivals.append(clip["arrival"])
                    if black(recordings / f"{part}.rgb", clip["width"] * clip["height"] * 3):
                        raise RuntimeError(f"{part}: black pictures, the stage needs a longer lead")
                    shutil.move(recordings / f"{part}.rgb", output / f"{name}.{part}.rgb")
                results[name] = {"width": clip["width"], "height": clip["height"], "frames": clip["expected"], "arrivals": arrivals}
                for check in ("blast", "stability"):
                    if check in scene:
                        results[name][check] = scene[check]
                print(f"{name}: recorded", flush=True)
            except RuntimeError as error:
                results[name] = {"error": str(error)}
                print(f"{name}: {error}", flush=True)
                if game.process.poll() is not None:
                    break
    finally:
        game.close()
        (output / "recordings.json").write_text(json.dumps(results, indent=2))


@contextlib.contextmanager
def display(arguments):
    """Run a command on a headless gamescope of its own and stop everything it started."""
    with tempfile.TemporaryDirectory(prefix="regression-") as runtime:
        environment = {key: value for key, value in os.environ.items() if key not in ("DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE")}
        environment |= {"XDG_RUNTIME_DIR": runtime, "XDG_STATE_HOME": f"{runtime}/state", "PIPEWIRE_RUNTIME_DIR": runtime,
                        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={runtime}/null"}
        command = ["gamescope", "--backend", "headless", "-W", "1920", "-H", "1080", "-w", "1920", "-h", "1080", "-r", "60", "--", *arguments]
        process = subprocess.Popen(command, env=environment, start_new_session=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            yield process
        finally:
            for sign in (signal.SIGTERM, signal.SIGKILL):
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(process.pid, sign)
                with contextlib.suppress(subprocess.TimeoutExpired):
                    process.wait(3)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("builds", nargs="*", help="baseline, then the builds to judge")
    parser.add_argument("--scenes", help="comma-separated names, all by default")
    parser.add_argument("--output", type=pathlib.Path, default=ROOT / "out/regression/latest")
    parser.add_argument("--recorder", type=pathlib.Path, default=ROOT / "out/build/linux-release/tools/regression/recorder/bgraphics-recorder")
    parser.add_argument("--no-score", action="store_true", help="only record")
    parser.add_argument("--inside", nargs=2, type=pathlib.Path, help=argparse.SUPPRESS)
    options = parser.parse_args()
    scenes = json.loads((HERE / "scenes.json").read_text())
    if options.scenes:
        wanted = options.scenes.split(",")
        if unknown := set(wanted) - {scene["name"] for scene in scenes}:
            parser.error(f"unknown scenes: {', '.join(sorted(unknown))}")
        scenes = [scene for scene in scenes if scene["name"] in wanted]
    if options.inside:
        return inside(*options.inside, scenes)
    if not options.builds:
        parser.error("name a baseline")
    builds = [package(build) for build in options.builds]
    if not (options.recorder / "mod.json").is_file():
        sys.exit("build the recorder first: cmake --build out/build/linux-release --target bGraphicsRecorder")
    # The game runs from inside its profile, so the paths it is given have to be absolute.
    options.output = options.output.resolve()
    if options.output.exists():
        options.output.rename(options.output.with_name(f"{options.output.name}-{time.strftime('%Y%m%d-%H%M%S')}"))
    lock = (ROOT / "out/.headless.lock").open("w")
    fcntl.flock(lock, fcntl.LOCK_EX)
    packages = options.output / "packages"
    builds = keep(packages, builds, options.recorder)
    runs = [("baseline", builds[0]), *((f"build{index}", build) for index, build in enumerate(builds[1:], 1)), ("repeat", builds[0])]
    for name, mod in runs:
        if running():
            sys.exit("a game is already running, stopping")
        output = options.output / name
        output.mkdir(parents=True)
        profile = output / "profile"
        prepare(profile, mod, packages)
        version = json.loads((mod / "mod.json").read_text())["version"]
        (output / "build.json").write_text(json.dumps({"version": version}))
        print(f"== {name}: {version}", flush=True)
        command = [sys.executable, str(HERE / "run.py"), "--inside", str(profile), str(output)]
        with display(command + (["--scenes", options.scenes] if options.scenes else [])) as process, (output / "display.log").open("w") as log:
            for line in process.stdout:
                log.write(line)
                if any(line.startswith(scene["name"] + ":") for scene in scenes):
                    print(" ", line, end="", flush=True)
        shutil.copy(profile / "log", output / "game.log")
        shutil.rmtree(profile)
        if not json.loads((output / "recordings.json").read_text()):
            sys.exit(f"nothing recorded, see {output}")
    shutil.rmtree(packages)
    if options.no_score:
        return 0
    return subprocess.run([sys.executable, str(HERE / "score.py"), str(options.output)]).returncode


if __name__ == "__main__":
    sys.exit(main())
