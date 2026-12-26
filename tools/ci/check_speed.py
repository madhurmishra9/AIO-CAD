#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fails when something has become clearly slower, or a package too large.

    check_speed.py tests BUILD_DIR      the benchmarks among the core's tests
    check_speed.py start BUNDLE_DIR     the Linux app: from its start to the start screen, and to an open drawing
                                        (needs Xvfb, xdotool and ImageMagick)
    check_speed.py size FILE...         what a person downloads (PROMPT.md: less than 120 MB)

The limits are four times and more what the development container needs (4 cores, no GPU: frames are drawn by the
CPU), because the machines of CI differ and are shared. They find an algorithm that has gone wrong, not a few per
cent. Frame rates on a phone can only be measured on a phone (About > Diagnostics).
A table goes to the job's summary.
"""
import os
import re
import subprocess
import sys
import tempfile
import time

ROOT = os.path.realpath(os.path.join(os.path.dirname(__file__), "..", ".."))

# (what, pattern with one number, limit, unit). Every pattern must be found: a benchmark that is renamed or gone
# must not pass unseen.
CORE = [
    ("50,000 objects: commit", r"50000 entities: create .*commit ([\d.]+) ms", 1500, "ms"),
    ("50,000 objects: first picture", r"50000 entities: first draw ([\d.]+) ms", 2500, "ms"),
    ("50,000 objects: a frame while moving", r"50000 entities: .*pan frame ([\d.]+) ms", 400, "ms"),
    ("50,000 objects: one edit", r"50000 entities: .*edit ([\d.]+) ms", 1200, "ms"),
    ("50,000 objects: find what is under the finger", r"50000 entities: .*pick ([\d.]+) ms", 2, "ms"),
    ("Three floors: first picture", r"three floors.*first draw ([\d.]+) ms", 2500, "ms"),
    ("Three floors: change of floor", r"three floors.*change of floor ([\d.]+) ms", 2500, "ms"),
    ("Three floors: move a wall", r"three floors.*ms, wall edit ([\d.]+) ms; in 3D", 1500, "ms"),
    ("Three floors: move a wall, in 3D", r"three floors.*in 3D: .*wall edit ([\d.]+) ms", 1500, "ms"),
]
MODEL = [
    ("Plan of 220 walls", r"plan with 220 walls.*build ([\d.]+) ms", 60, "ms"),
    ("10,000 objects in a drawing of 50,000: copy", r"10000 objects in 50000: copy ([\d.]+) ms", 700, "ms"),
    ("10,000 objects in a drawing of 50,000: paste", r"10000 objects in 50000: .*paste ([\d.]+) ms", 600, "ms"),
    ("10,000 objects in a drawing of 50,000: array", r"10000 objects in 50000: .*array ([\d.]+) ms", 500, "ms"),
    ("10,000 objects in a drawing of 50,000: match", r"10000 objects in 50000: .*match ([\d.]+) ms", 300, "ms"),
    ("8,000 lines in a drawing of 50,000: join", r"10000 objects in 50000: .*join ([\d.]+) ms", 1500, "ms"),
    ("Outline in a grid of 40,000 cells", r"region in a 200 x 200 grid.*: ([\d.]+) ms", 400, "ms"),
    ("40 connected curves: change a dimension", r"solver, 40 connected.*dimension change ([\d.]+) ms", 30, "ms"),
    ("160 connected curves: change a dimension", r"solver, 160 connected.*dimension change ([\d.]+) ms", 500, "ms"),
    ("160 connected curves: a frame while dragging", r"solver, 160 connected.*drag frame ([\d.]+) ms", 5, "ms"),
]
PART = [
    ("Part of 30 steps", r"30 features: ([\d.]+) ms from nothing", 3000, "ms"),
    ("Part of 30 steps: change its walls", r"30 features: .*?([\d.]+) ms after", 3000, "ms"),
    ("Part of 200,000 triangles", r"\d+ triangles: ([\d.]+) ms", 6000, "ms"),
]
START = 2500  # ms, PROMPT.md
SIZE = 120  # MB, PROMPT.md


def report(rows):
    bad = [r for r in rows if r[1] is None or r[1] > r[2]]
    lines = ["| | measured | limit |", "|---|---:|---:|"]
    for what, value, limit, unit in rows:
        got = "not found" if value is None else f"{value:g} {unit}"
        lines.append(f"| {what} | {got}{'' if value is not None and value <= limit else ' ❌'} | {limit:g} {unit} |")
    print("\n".join(lines))
    if path := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(path, "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n\n")
    for what, value, limit, unit in bad:
        print(f"::error::{what}: {'no such number in the output' if value is None else f'{value:g} {unit}, limit {limit:g} {unit}'}")
    return 1 if bad else 0


def tests(build):
    rows = []
    for program, only, limits in [
        ("tests/aiocad_core_tests", "RenderDraft.FiftyThousandEntities:RenderDraft.ThreeFloors", CORE),
        ("tests/model/aiocad_model_tests", "PlanAreas.TwoHundredWallsBuildQuickly:SolverBenchmark.*:EditBenchmark.*:*Region*", MODEL),
        ("tests/aiocad_part_tests", "Sample.*", PART),
    ]:
        # The best of up to three: another program on the machine can make one slow, but not one fast.
        best = {}
        for _ in range(3):
            p = subprocess.run([os.path.join(build, program), f"--gtest_filter={only}"], cwd=build,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors="replace")
            if p.returncode:
                print(p.stdout)
                sys.exit(f"{program} failed ({p.returncode})")
            for what, pattern, _, _ in limits:
                if m := re.search(pattern, p.stdout):
                    best[what] = min(best.get(what, 1e9), float(m[1]))
            if all(what in best and best[what] <= limit for what, _, limit, _ in limits):
                break
        rows += [(what, best.get(what), limit, unit) for what, _, limit, unit in limits]
    return report(rows)


def start(bundle):
    display = ":96"
    server = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x720x24"], stderr=subprocess.DEVNULL)
    env = {**os.environ, "DISPLAY": display, "LC_ALL": "C.UTF-8"}

    def picture(path):
        subprocess.run(["import", "-window", "root", path], env=env, stderr=subprocess.DEVNULL)

    def same(a, b):
        """Whether two pictures differ in less than one pixel of 200."""
        out = subprocess.run(["compare", "-metric", "AE", "-fuzz", "8%", a, b, "null:"], capture_output=True, text=True)
        try:
            return float(out.stderr.split()[0]) < 1280 * 720 / 200
        except (IndexError, ValueError):
            return False

    def once(home, arguments, done=None):
        """Starts the app. Without [done], the picture after eight seconds; with it, the time until it looks so."""
        began = time.monotonic()
        app = subprocess.Popen([os.path.join(bundle, "aio_cad"), *arguments], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL,
                               env={**env, "HOME": home, "XDG_DATA_HOME": home + "/data", "XDG_CONFIG_HOME": home + "/config"})
        now = os.path.join(home, "now.png")
        try:
            if done is None:
                time.sleep(8)
                done = os.path.join(home, f"done-{len(arguments)}.png")
                picture(done)
                return done
            while time.monotonic() - began < 20:
                at = time.monotonic()
                picture(now)
                if same(now, done):
                    return round((at - began) * 1000)
            return None
        finally:
            app.kill()
            app.wait()

    try:
        time.sleep(1)
        rows = []
        with tempfile.TemporaryDirectory() as home:
            house = os.path.join(home, "house.aiocad")
            with open(os.path.join(ROOT, "tests/fixtures/plan/house_20x30.aiocad"), "rb") as a, open(house, "wb") as b:
                b.write(a.read())
            for what, arguments, limit in [("From the start to the start screen", [], START),
                                           ("From the start to a plan on the screen", [house], START + 1500)]:
                # The first start is for the picture only. It is also the one that reads the libraries from the disk.
                once(home, arguments)
                done = once(home, arguments)
                got = [t for t in (once(home, arguments, done) for _ in range(3)) if t is not None]
                rows.append((what, min(got) if got else None, limit, "ms"))
        return report(rows)
    finally:
        server.terminate()
        server.wait()


def size(files):
    return report([(os.path.basename(f), round(os.path.getsize(f) / 1e6, 1), SIZE, "MB") for f in files])


if __name__ == "__main__":
    kind = sys.argv[1] if len(sys.argv) > 2 else ""
    if kind == "tests":
        sys.exit(tests(os.path.realpath(sys.argv[2])))
    if kind == "start":
        sys.exit(start(os.path.realpath(sys.argv[2])))
    if kind == "size":
        sys.exit(size(sys.argv[2:]))
    sys.exit(__doc__)
