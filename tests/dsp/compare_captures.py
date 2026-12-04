#!/usr/bin/env python3
"""Replay recorded captures through our DSP and through upstream rtl_433, and compare every package.

Our OOK front end runs rtl_433's own pulse detector, so on the same samples it must produce the same packages:
same count, same type, same pulse and gap widths, same level and frequency estimates. This script:

  1. fetches rtl_433 at the pinned commit and builds it (cached in tests/dsp/.cache),
  2. checks the vendored files in components/rtl_sdr/ are byte-identical to it (pulse_detect.c: upstream plus
     rtl433-pulse_detect.patch),
  3. fetches the captures listed in captures.txt from rtl_433_tests at its pinned commit (cached),
  4. runs each through `rtl_433 -Y classic -w ref.ook` and `rsdr_replay --ook`, and compares (ours is also
     replayed one sample at a time, which must not change anything),
  5. prints what our bridge would forward from each capture.

Your own captures: pass them as arguments. Name them like rtl_433 does (`rtl_433 -S unknown` writes
g001_433.92M_250k.cu8), so frequency and rate come from the name.

    python3 tests/dsp/compare_captures.py [--build-dir tests/dsp/build] [extra.cu8 ...]
"""

import argparse
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parents[1]
CACHE = HERE / ".cache"
COMPONENT = REPO / "components" / "rtl_sdr"

RTL_433_URL = "https://github.com/merbanan/rtl_433"
RTL_433_SHA = "bd9073191aff109d7ea013bdcb921992b4f5a11f"
TESTS_URL = "https://github.com/merbanan/rtl_433_tests"
TESTS_SHA = "1aa8c29d6b9383739d1aeed495dbc5069b704392"

# component file -> upstream path
VENDORED = {
    "baseband.h": "include/baseband.h",
    "baseband.c": "src/baseband.c",
    "pulse_detect.h": "include/pulse_detect.h",
    "pulse_detect_fsk.h": "include/pulse_detect_fsk.h",
    "pulse_detect_fsk.c": "src/pulse_detect_fsk.c",
    "pulse_data.h": "include/pulse_data.h",
    "c_util.h": "include/c_util.h",
}
# component file -> (upstream path, patch in components/rtl_sdr/)
PATCHED = {
    "pulse_detect.c": ("src/pulse_detect.c", "rtl433-pulse_detect.patch"),
}


def git(*args, cwd):
    subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True)


def fetch_commit(url: str, sha: str, dest: pathlib.Path, blobs: bool) -> None:
    """A checkout-less clone holding one commit (with or without its file contents)."""
    if (dest / ".git").is_dir():
        if subprocess.run(["git", "cat-file", "-e", f"{sha}^{{commit}}"], cwd=dest, capture_output=True).returncode == 0:
            return
    dest.mkdir(parents=True, exist_ok=True)
    git("init", "-q", cwd=dest)
    subprocess.run(["git", "remote", "add", "origin", url], cwd=dest, capture_output=True)
    git("fetch", "-q", "--depth", "1", *([] if blobs else ["--filter=blob:none"]), "origin", sha, cwd=dest)


def build_rtl_433() -> pathlib.Path:
    src = CACHE / "rtl_433"
    binary = src / "build" / "src" / "rtl_433"
    if binary.exists() and (src / ".built-sha").exists() and (src / ".built-sha").read_text() == RTL_433_SHA:
        return binary
    print(f"Building rtl_433 {RTL_433_SHA[:10]} (once)...")
    fetch_commit(RTL_433_URL, RTL_433_SHA, src, blobs=True)
    git("checkout", "-q", "-f", RTL_433_SHA, cwd=src)
    flags = ["-DENABLE_RTLSDR=OFF", "-DENABLE_SOAPYSDR=OFF", "-DENABLE_OPENSSL=OFF", "-DBUILD_TESTING=OFF",
             "-DCMAKE_BUILD_TYPE=Release"]
    subprocess.run(["cmake", "-S", ".", "-B", "build", *flags], cwd=src, check=True, capture_output=True)
    subprocess.run(["cmake", "--build", "build", "-j8"], cwd=src, check=True, capture_output=True)
    (src / ".built-sha").write_text(RTL_433_SHA)
    return binary


def check_vendored() -> list[str]:
    """The vendored files must be byte-identical to upstream, and RTL433_UPSTREAM.md must list their hashes."""
    src = CACHE / "rtl_433"
    manifest = (COMPONENT / "RTL433_UPSTREAM.md").read_text()
    problems = []
    for name, upstream in VENDORED.items():
        ours = (COMPONENT / name).read_bytes()
        theirs = (src / upstream).read_bytes()
        if ours != theirs:
            problems.append(f"{name} differs from rtl_433 {upstream}")
        digest = hashlib.sha256(ours).hexdigest()
        if digest not in manifest:
            problems.append(f"{name}: hash {digest[:12]}... is not in RTL433_UPSTREAM.md")
    for name, (upstream, patch) in PATCHED.items():
        with tempfile.TemporaryDirectory(prefix="rsdr-patch-") as tmp:
            target = pathlib.Path(tmp) / upstream
            target.parent.mkdir(parents=True)
            target.write_bytes((src / upstream).read_bytes())
            applied = subprocess.run(["git", "apply", "-p1", str(COMPONENT / patch)], cwd=tmp, capture_output=True,
                                     text=True)
            if applied.returncode != 0:
                problems.append(f"{patch} does not apply to rtl_433 {upstream}: {applied.stderr.strip()}")
            elif target.read_bytes() != (COMPONENT / name).read_bytes():
                problems.append(f"{name} is not rtl_433 {upstream} plus {patch}")
        digest = hashlib.sha256((COMPONENT / name).read_bytes()).hexdigest()
        if digest not in manifest:
            problems.append(f"{name}: hash {digest[:12]}... is not in RTL433_UPSTREAM.md")
    return problems


def fetch_captures(paths: list[str]) -> list[pathlib.Path]:
    repo = CACHE / "rtl_433_tests"
    out_dir = CACHE / "captures"
    files = []
    for path in paths:
        dest = out_dir / path
        if not dest.exists():
            fetch_commit(TESTS_URL, TESTS_SHA, repo, blobs=False)
            data = subprocess.run(["git", "show", f"{TESTS_SHA}:{path}"], cwd=repo, check=True,
                                  capture_output=True).stdout
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
        files.append(dest)
    return files


def packages(ook_text: str) -> list[list[str]]:
    """Packages of an rtl_433 .ook dump, without the time each was received."""
    result, current = [], None
    for line in ook_text.splitlines():
        if re.match(r";(ook|fsk) \d+ pulses", line):
            current = [line]
        elif current is not None:
            if line.startswith(";received"):
                continue
            current.append(line)
            if line == ";end":
                result.append(current)
                current = None
    return result


def compare(capture: pathlib.Path, rtl_433: pathlib.Path, replay: pathlib.Path) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="rsdr-cmp-") as tmp:
        ref_path = pathlib.Path(tmp) / "ref.ook"
        # -Y classic: the FSK detector our front end uses by default (docs/DSP.md)
        subprocess.run([str(rtl_433), "-r", str(capture), "-Y", "classic", "-w", str(ref_path), "-F",
                        f"json:{tmp}/decoded.json"], check=True, capture_output=True)
        ref = packages(ref_path.read_text())
    ours = packages(subprocess.run([str(replay), "--ook", str(capture)], check=True, capture_output=True,
                                   text=True).stdout)
    # The result must not depend on how the samples are split: replay again one sample at a time
    one_by_one = packages(subprocess.run([str(replay), "--ook", "--chunk", "1", str(capture)], check=True,
                                         capture_output=True, text=True).stdout)
    n_ook = sum(p[0].startswith(";ook") for p in ref)
    summary = f"{len(ref)} packages ({n_ook} OOK, {len(ref) - n_ook} FSK)"
    if one_by_one != ours:
        return False, f"{summary}; ours changes when fed one sample at a time"
    if len(ref) != len(ours):
        return False, f"{summary}; ours has {len(ours)}"
    for i, (a, b) in enumerate(zip(ref, ours)):
        if a != b:
            for line_a, line_b in zip(a, b):
                if line_a != line_b:
                    return False, f"{summary}; package {i} differs: rtl_433 {line_a!r}, ours {line_b!r}"
            return False, f"{summary}; package {i} differs in length"
    return True, summary


def bridge_summary(capture: pathlib.Path, replay: pathlib.Path) -> tuple[int, str]:
    """(bursts forwarded, the replay's summary line)"""
    out = subprocess.run([str(replay), str(capture)], check=True, capture_output=True, text=True).stdout
    last = out.strip().splitlines()[-1]
    forwarded = int(re.search(r"(\d+) forwarded", last).group(1))
    return forwarded, last.split(": ", 1)[1] if ": " in last else last


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", default=str(HERE / "build"), help="CMake build dir with rsdr_replay")
    parser.add_argument("extra", nargs="*", help="more .cu8 captures to compare")
    args = parser.parse_args()

    replay = pathlib.Path(args.build_dir) / "rsdr_replay"
    if not replay.exists():
        print(f"{replay} not found: build tests/dsp first (tests/dsp/run_tests.sh)")
        return 2
    rtl_433 = build_rtl_433()

    failed = 0
    problems = check_vendored()
    for problem in problems:
        print(f"FAIL  vendored: {problem}")
    if not problems:
        print(f"ok    vendored files match rtl_433 {RTL_433_SHA[:10]} (pulse_detect.c with its patch) and "
              "RTL433_UPSTREAM.md")
    failed += len(problems)

    listed = [line.split() for line in (HERE / "captures.txt").read_text().splitlines()
              if line.strip() and not line.startswith("#")]
    expect = dict(listed)
    captures = fetch_captures([path for path, _ in listed]) + [pathlib.Path(p).resolve() for p in args.extra]
    for capture in captures:
        same, summary = compare(capture, rtl_433, replay)
        name = capture.relative_to(CACHE / "captures") if CACHE / "captures" in capture.parents else capture
        forwarded, bridge = bridge_summary(capture, replay)
        want = expect.get(str(name))
        right = want is None or (want == "forward") == (forwarded > 0)
        print(f"{'ok  ' if same and right else 'FAIL'}  {name}: {summary}")
        print(f"      bridge: {bridge}" + ("" if right else f"  <- want {want}"))
        failed += not (same and right)
    print(f"\n{len(captures)} captures, {failed} failure(s)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
