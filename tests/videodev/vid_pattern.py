"""Test pattern for the CI job that tests the video devices.

  vid_pattern.py generate FILE FRAMES
      Write FRAMES frames of the camera pattern to FILE, as raw YUY2, for
      ffmpeg to stream into a virtual camera.

  vid_pattern.py check DIR [OUTDIR]
      Check that the screenshots in DIR show the camera pattern, as drawn by
      the SDL renderer, at each window size that vid_dev_test scales it to,
      with the bars in the right places. Copy the first screenshot that shows
      it at each size to OUTDIR.

The camera pattern has eight horizontal bars, in reverse order in the right
half. Each bar's colour has one RGB component at 128 and the others at 0 or
255. Every component of the Colorbar device's bars, which vid_dev_test also
draws, is 0 or 255, so the check can't mistake them for the camera's.
"""
import glob
import os
import re
import shutil
import subprocess
import sys

W, H = 640, 480

# RGB colour of each bar, and its YUV (BT.601, limited range) value, which
# must match pattern_yuv[] in pjmedia/src/test/vid_dev_test.c
CAMERA_BARS = [
    ((0, 0, 128), (29, 184, 119)),
    ((128, 0, 0), (49, 109, 184)),
    ((128, 0, 255), (74, 221, 166)),
    ((0, 128, 255), (105, 203, 63)),
    ((255, 128, 0), (146, 53, 193)),
    ((255, 128, 255), (171, 165, 175)),
    ((128, 255, 255), (202, 147, 72)),
    ((255, 255, 128), (223, 72, 137)),
]

# The bars of the Colorbar device, which no camera bar may resemble
COLORBAR_BARS = [
    (255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
    (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0),
]

# A screenshot pixel matches a bar if no component differs by more than
# TOL, which allows for SDL converting YUV with a different matrix
TOL = 48
# The window sizes of vid_dev_test
SIZES = [(176, 144), (352, 288), (704, 576)]


def rgb_to_yuv(rgb):
    r, g, b = rgb
    y = 16 + (65.481 * r + 128.553 * g + 24.966 * b) / 255
    u = 128 + (-37.797 * r - 74.203 * g + 112.0 * b) / 255
    v = 128 + (112.0 * r - 93.786 * g - 18.214 * b) / 255
    return tuple(int(round(c)) for c in (y, u, v))


def distance(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def self_check():
    camera = [rgb for rgb, _ in CAMERA_BARS]
    for rgb, yuv in CAMERA_BARS:
        assert rgb_to_yuv(rgb) == yuv, f"{rgb} is YUV {rgb_to_yuv(rgb)}"
    # No pixel can then match two camera bars, or a camera bar and a
    # Colorbar bar
    for i, a in enumerate(camera):
        for b in camera[i + 1:] + COLORBAR_BARS:
            assert distance(a, b) > 2 * TOL, f"{a} is too close to {b}"


def generate(path, frames):
    frame = bytearray()
    for row in range(H):
        bar = row * 8 // H
        for half_bar in (bar, 7 - bar):
            y, u, v = CAMERA_BARS[half_bar][1]
            frame += bytes((y, u, y, v)) * (W // 4)
    with open(path, "wb") as f:
        f.write(bytes(frame) * frames)


def read_screenshot(shot):
    """Return the width, height and RGB pixels of the screenshot."""
    ppm = subprocess.run(["convert", shot, "-depth", "8", "ppm:-"],
                         capture_output=True, check=True).stdout
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", ppm)
    return int(m.group(1)), int(m.group(2)), ppm[m.end():]


def find_window(width, height, pixels):
    """Return the left, top, width and height of the area that isn't
    black, assuming that it is one rectangle, or None."""
    stride = width * 3
    rows = [y for y in range(height)
            if pixels[y * stride:(y + 1) * stride].strip(b"\0")]
    if not rows:
        return None
    top, bottom = rows[0], rows[-1]
    mid = (top + bottom) // 2
    row = pixels[mid * stride:(mid + 1) * stride]
    left = (len(row) - len(row.lstrip(b"\0"))) // 3
    right = (len(row.rstrip(b"\0")) - 1) // 3
    return left, top, right - left + 1, bottom - top + 1


def camera_window(shot):
    """Return the size of the window in which the screenshot shows the
    camera pattern, or None."""
    width, height, pixels = read_screenshot(shot)
    box = find_window(width, height, pixels)
    if not box or box[2:] not in SIZES:
        return None
    left, top, w, h = box
    # The middle of each bar, in both halves
    for bar in range(8):
        y = top + (2 * bar + 1) * h // 16
        for x, shown in ((left + w // 4, bar), (left + w * 3 // 4, 7 - bar)):
            i = (y * width + x) * 3
            if distance(pixels[i:i + 3], CAMERA_BARS[shown][0]) > TOL:
                return None
    return (w, h)


def check(shot_dir, out_dir=None):
    shots = sorted(glob.glob(shot_dir + "/*.png"))
    found = {}
    for shot in shots:
        size = camera_window(shot)
        if size and size not in found:
            found[size] = shot
            print(f"{shot} shows the camera pattern at {size[0]}x{size[1]}")
            if out_dir:
                os.makedirs(out_dir, exist_ok=True)
                shutil.copy(shot, f"{out_dir}/camera-{size[0]}x{size[1]}.png")
    missing = [f"{w}x{h}" for w, h in SIZES if (w, h) not in found]
    if missing:
        print(f"::error::none of {len(shots)} screenshots shows the camera "
              f"pattern at {', '.join(missing)}")
        return 1
    return 0


def main():
    self_check()
    if len(sys.argv) == 4 and sys.argv[1] == "generate":
        generate(sys.argv[2], int(sys.argv[3]))
        return 0
    if len(sys.argv) in (3, 4) and sys.argv[1] == "check":
        return check(*sys.argv[2:])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
