#!/usr/bin/env python3
"""Compare real Android Vulkan and GLES output with known SDR color patches.

Requires adb, ffmpeg with libx264, Pillow, and the FSPlayerDemo debug APK.
Run with --serial SERIAL --output DIR. The output directory keeps the test
videos, screen captures, renderer snapshots, and measured RGB values.
Use --mediacodec --bits 8 to exercise the zero-copy paths. The optional
--renderer argument checks a single backend against the reference colors.
"""

import argparse
import io
import json
from pathlib import Path
from statistics import median
import struct
import subprocess
import time

from PIL import Image


PACKAGE = "com.debugly.fsplayerdemo.debug"
ACTIVITY = PACKAGE + "/com.debugly.fsplayerdemo.testing.MainActivity"
SNAPSHOT = "files/snapshot-0.png"
PATCH_WIDTH, HEIGHT = 64, 128
COLORS = {
    "black": (0, 0, 0),
    "white": (255, 255, 255),
    "gray": (128, 128, 128),
    "red": (255, 0, 0),
    "green": (0, 255, 0),
    "blue": (0, 0, 255),
    "orange": (220, 100, 28),
    "teal": (38, 180, 145),
}
MATRICES = {"smpte170m": (0.299, 0.114), "bt709": (0.2126, 0.0722)}
BACKENDS = {"opengl": "OpenGL ES 3", "vulkan": "Vulkan"}
CODEC_MARKERS = {"opengl": "MediaCodec OES consumed", "vulkan": "mc pipeline ready"}
WIDTH = PATCH_WIDTH * len(COLORS)


def make_video(path, matrix, full, bits, mediacodec):
    kr, kb = MATRICES[matrix]
    factor = 1 << (bits - 8)
    max_code = (1 << bits) - 1
    chroma_scale = max_code if full else 224 * factor
    pixel_format = "yuv420p10le" if bits == 10 else "yuv420p"
    color_range = "full" if full else "limited"
    samples = []
    for r, g, b in COLORS.values():
        y = (kr * r + (1 - kr - kb) * g + kb * b) / 255
        u = (b / 255 - y) / (2 * (1 - kb))
        v = (r / 255 - y) / (2 * (1 - kr))
        samples.append((round(max_code * y if full else (16 + 219 * y) * factor),
                        min(max_code, round(128 * factor + chroma_scale * u)),
                        min(max_code, round(128 * factor + chroma_scale * v))))
    frame = b""
    for plane, subsampling in enumerate((1, 2, 2)):
        row = b"".join(struct.pack("<H" if bits == 10 else "B", patch[plane]) *
                       (PATCH_WIDTH // subsampling) for patch in samples)
        frame += row * (HEIGHT // subsampling)
    subprocess.run(
        ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pixel_format", pixel_format,
         "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", "10", "-i", "-",
         "-vf", f"setparams=range={color_range}:colorspace={matrix}:color_primaries={matrix}:color_trc=bt709",
         "-c:v", "libx264", "-qp", "5" if mediacodec else "0", str(path)],
        input=frame * 80, check=True,
    )
    decoded_format = "yuvj420p" if full and bits == 8 else pixel_format
    decoded = subprocess.check_output(
        ["ffmpeg", "-v", "error", "-i", str(path), "-frames:v", "1", "-pix_fmt",
         decoded_format, "-f", "rawvideo", "-"])
    assert len(decoded) == len(frame), path
    if mediacodec:
        assert max(abs(a - b) for a, b in zip(decoded, frame)) <= 3, path
    else:
        assert decoded == frame, f"Test video did not preserve input YUV codes: {path}"


def measure(png, path):
    path.write_bytes(png)
    with Image.open(io.BytesIO(png)) as image:
        image = image.convert("RGB")
        result = {}
        for column, color in enumerate(COLORS):
            x = (2 * column + 1) * image.width // (2 * len(COLORS))
            y = image.height // 3
            patch = [image.getpixel((px, py)) for py in range(y - 4, y + 5)
                     for px in range(x - 4, x + 5)]
            result[color] = [int(median(channel)) for channel in zip(*patch)]
        return result


def max_error(first, second):
    return max(abs(a - b) for color in COLORS for a, b in zip(first[color], second[color]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--bits", nargs="+", choices=(8, 10), type=int)
    parser.add_argument("--mediacodec", action="store_true")
    parser.add_argument("--renderer", choices=BACKENDS)
    args = parser.parse_args()
    bits_to_test = args.bits or ((8,) if args.mediacodec else (8, 10))
    if args.mediacodec and 10 in bits_to_test:
        parser.error("The MediaCodec test uses 8-bit AVC for compatibility with Android decoders")
    renderers = (args.renderer,) if args.renderer else tuple(BACKENDS)
    args.output.mkdir(parents=True, exist_ok=True)

    def adb(*command, data=None, check=True):
        return subprocess.run(["adb", "-s", args.serial, *command], input=data,
                              capture_output=True, check=check, timeout=20)

    assert adb("shell", "getprop", "sys.boot_completed").stdout.strip() == b"1"
    report = {}
    try:
        cases = [(matrix, full, bits) for bits in bits_to_test for matrix in MATRICES
                 for full in (False, True)]
        for matrix, full, bits in cases:
            name = f"{matrix}-{'full' if full else 'limited'}-{bits}bit"
            video = args.output / (name + ".mp4")
            make_video(video, matrix, full, bits, args.mediacodec)
            local = "files/fsplayer-color-" + video.name
            adb("shell", "run-as", PACKAGE, "mkdir", "-p", "files")
            adb("shell", "-T", f"run-as {PACKAGE} sh -c 'cat > {local}'",
                data=video.read_bytes())
            report[name] = {}
            for renderer in renderers:
                adb("shell", "am", "force-stop", PACKAGE)
                adb("shell", "run-as", PACKAGE, "rm", "-f", SNAPSHOT)
                adb("shell", "am", "start", "-W", "-n", ACTIVITY, "--es", "url",
                    f"/data/user/0/{PACKAGE}/{local}", "--es", "videoRenderer", renderer,
                    "--ei", "mediacodec", str(int(args.mediacodec)), "--ei", "ndkCodec", "1",
                    "--ei", "scaleMode", "2",
                    "--ei", "snapshotType", "0", "--ei", "snapshotDelayMs", "1800")
                pid = adb("shell", "pidof", PACKAGE).stdout.decode().strip()
                deadline = time.monotonic() + 15
                while time.monotonic() < deadline:
                    snapshot = adb("exec-out", "run-as", PACKAGE, "cat", SNAPSHOT,
                                   check=False).stdout
                    if snapshot.endswith(b"IEND\xaeB`\x82"):
                        break
                    time.sleep(0.25)
                logs = adb("logcat", "-d", "--pid=" + pid).stdout.decode(errors="replace")
                stem = args.output / f"{name}-{renderer}"
                stem.with_suffix(".log").write_text(logs)
                assert f"FSPlayer render backend: {BACKENDS[renderer]}" in logs, stem
                if args.mediacodec:
                    assert CODEC_MARKERS[renderer] in logs, f"MediaCodec path was not exercised: {stem}"
                assert time.monotonic() < deadline, f"Snapshot timed out: {stem}"
                screen = adb("exec-out", "screencap", "-p").stdout
                report[name][renderer] = {
                    "screen": measure(screen, Path(f"{stem}-screen.png")),
                    "snapshot": measure(snapshot, Path(f"{stem}-snapshot.png")),
                }
    finally:
        adb("shell", "am", "force-stop", PACKAGE)

    (args.output / "rgb.json").write_text(json.dumps(report, indent=2) + "\n")
    failures = []
    for name, values in report.items():
        for target in ("screen", "snapshot"):
            patches = [values[renderer][target] for renderer in renderers]
            errors = {renderer: max_error(rgb, COLORS) for renderer, rgb in zip(renderers, patches)}
            difference = max_error(*patches) if len(patches) == 2 else 0
            detail = ", ".join(f"{renderer}/reference={error}" for renderer, error in errors.items())
            if len(patches) == 2:
                detail += f", Vulkan/GLES={difference}"
            print(f"{name:18} {target:8} max RGB error: {detail}")
            if difference > 2 or max(errors.values()) > 3:
                failures.append((name, target, errors))
    assert not failures, failures


if __name__ == "__main__":
    main()
