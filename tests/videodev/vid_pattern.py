"""Test pattern for the CI jobs that test the video devices.

  vid_pattern.py generate FILE FRAMES
      Write FRAMES frames of the camera pattern to FILE, as raw YUY2, for
      ffmpeg to stream into a virtual camera.

  vid_pattern.py bmp FILE
      Write the camera pattern to FILE as a 24-bit BMP picture, for a
      virtual camera that shows a picture.

  vid_pattern.py check DIR [OUTDIR]
      Check that the screenshots in DIR show the camera pattern, as drawn by
      the SDL renderer, at each window size that vid_dev_test scales it to,
      with the bars in the right places. Copy the first screenshot that shows
      it at each size to OUTDIR. PNG screenshots are read with ImageMagick,
      BMP ones directly.

The camera pattern has eight horizontal bars, in reverse order in the right
half. Each bar's colour has one RGB component at 128 and the others at 0 or
255. Every component of the Colorbar device's bars, which vid_dev_test also
draws, is 0 or 255, so the check can't mistake them for the camera's. The
check finds the pattern by its colours, so the rest of the screen may show
anything.
"""
import glob
import os
import re
import shutil
import struct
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
# The window sizes of vid_dev_test, and how far the measured size of the
# pattern may differ from them, as its colours blend at the edges of bars
SIZES = [(176, 144), (352, 288), (704, 576)]
SIZE_TOL = 2
# Pixels between the samples of the first pass
COL_STEP, ROW_STEP = 8, 4
# How many blended pixels may separate two bars
BLEND = 4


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


def write_bmp(path):
    # Bottom-up rows of BGR pixels. A row of W pixels is a multiple of
    # four bytes, so it needs no padding.
    rows = []
    for row in range(H):
        bar = row * 8 // H
        rows.append(b"".join(bytes(reversed(CAMERA_BARS[half_bar][0])) *
                             (W // 2) for half_bar in (bar, 7 - bar)))
    data = b"".join(reversed(rows))
    header = (struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54) +
              struct.pack("<IiiHHIIiiII", 40, W, H, 1, 24, 0, len(data),
                          2835, 2835, 0, 0))
    with open(path, "wb") as f:
        f.write(header + data)


def read_screenshot(shot):
    """Return the width, height and RGB pixels of the screenshot."""
    if shot.lower().endswith(".bmp"):
        return read_bmp(shot)
    ppm = subprocess.run(["convert", shot, "-depth", "8", "ppm:-"],
                         capture_output=True, check=True).stdout
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", ppm)
    return int(m.group(1)), int(m.group(2)), ppm[m.end():]


def read_bmp(path):
    """Read a 24 or 32 bit BMP file, as Windows saves screenshots."""
    with open(path, "rb") as f:
        data = f.read()
    off = struct.unpack_from("<I", data, 10)[0]
    width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
    bpp = bits // 8
    stride = (width * bpp + 3) & ~3
    # The rows are bottom up, unless the height is negative
    rows = range(-height) if height < 0 else range(height - 1, -1, -1)
    pixels = bytearray()
    for y in rows:
        row = data[off + y * stride:off + y * stride + width * bpp]
        rgb = bytearray(width * 3)
        for c in range(3):
            rgb[c::3] = row[2 - c::bpp]
        pixels += rgb
    return width, abs(height), bytes(pixels)


class Screen:
    def __init__(self, shot):
        self.w, self.h, self.pixels = read_screenshot(shot)

    def label(self, x, y):
        """Return the index of the camera bar that the pixel matches, or
        -1."""
        i = (y * self.w + x) * 3
        pixel = self.pixels[i:i + 3]
        for n, (rgb, _) in enumerate(CAMERA_BARS):
            if distance(pixel, rgb) <= TOL:
                return n
        return -1

    def extent(self, x, y, step_x, step_y, n):
        """Return how far the pixels from (x, y) keep matching bar n."""
        k = 0
        while (0 <= x + (k + 1) * step_x < self.w and
               0 <= y + (k + 1) * step_y < self.h and
               self.label(x + (k + 1) * step_x, y + (k + 1) * step_y) == n):
            k += 1
        return k

    def next_match(self, x, y, step_x, step_y, n):
        """Return how far from (x, y) a pixel matches bar n, looking past a
        few blended ones, or None."""
        for k in range(1, BLEND + 2):
            if (0 <= x + k * step_x < self.w and
                    0 <= y + k * step_y < self.h and
                    self.label(x + k * step_x, y + k * step_y) == n):
                return k
        return None


def median(values):
    return sorted(values)[len(values) // 2]


def measure(screen, x, runs):
    """Return the left, top, width and height of the camera pattern whose
    left half shows the eight bars in runs along column x, or None."""
    # Measure the six inner bars. The outer ones may run into the
    # background. Their edges are midway between the blended rows.
    y1 = runs[1][1]
    top1 = y1 - screen.extent(x, y1, 0, -1, 1)
    k0 = screen.next_match(x, top1, 0, -1, 0)
    y6 = runs[6][2]
    bottom6 = y6 + screen.extent(x, y6, 0, 1, 6)
    k7 = screen.next_match(x, bottom6, 0, 1, 7)
    if k0 is None or k7 is None:
        return None
    top1 -= (k0 - 1) / 2
    bottom6 += (k7 - 1) / 2
    bar = (bottom6 - top1 + 1) / 6
    if any(abs(r[2] - r[1] + ROW_STEP - bar) > 2 * ROW_STEP
           for r in runs[1:7]):
        return None
    top = top1 - bar
    # Across each inner bar, find the middle of the pattern, where the
    # colour turns to that of the bar in reverse order, and the halves'
    # widths. Take the median width of each half, as the outer end of a bar
    # may run into the background. The halves must be equal.
    mids, lefts, rights = [], [], []
    for n in range(1, 7):
        y = int(top + (n + 0.5) * bar)
        if screen.label(x, y) != n:
            return None
        end = x + screen.extent(x, y, 1, 0, n)
        k = screen.next_match(end, y, 1, 0, 7 - n)
        if k is None:
            return None
        mid = end + (k + 1) / 2
        left = x - screen.extent(x, y, -1, 0, n)
        right = end + k + screen.extent(end + k, y, 1, 0, 7 - n) + 1
        mids.append(mid)
        lefts.append(mid - left)
        rights.append(right - mid)
    if max(mids) - min(mids) > 2:
        return None
    mid, left, right = median(mids), median(lefts), median(rights)
    if abs(left - right) > SIZE_TOL:
        return None
    box = (round(mid - left), round(top), round(left + right), round(8 * bar))
    left, top, w, h = box
    if left < 0 or top < 0 or left + w > screen.w or top + h > screen.h:
        return None
    # The middle of each bar, in both halves
    for n in range(8):
        y = top + (2 * n + 1) * h // 16
        for x, shown in ((left + w // 4, n), (left + w * 3 // 4, 7 - n)):
            if screen.label(x, y) != shown:
                return None
    return box


def find_camera(screen):
    """Return the left, top, width and height of each area of the
    screenshot that shows the camera pattern."""
    found = set()
    for x in range(0, screen.w, COL_STEP):
        runs = []
        for y in range(0, screen.h, ROW_STEP):
            n = screen.label(x, y)
            if runs and runs[-1][0] == n:
                runs[-1][2] = y
            else:
                runs.append([n, y, y])
        # Drop single samples that match no bar, from the bars' edges
        runs = [r for r in runs if r[0] >= 0 or r[2] > r[1]]
        for i in range(len(runs) - 7):
            if [r[0] for r in runs[i:i + 8]] == list(range(8)):
                box = measure(screen, x, runs[i:i + 8])
                if box:
                    found.add(box)
    return found


def window_size(box):
    """Return the window size of vid_dev_test that the area has, or None."""
    for size in SIZES:
        if (abs(box[2] - size[0]) <= SIZE_TOL and
                abs(box[3] - size[1]) <= SIZE_TOL):
            return size
    return None


def check(shot_dir, out_dir=None):
    shots = sorted(glob.glob(shot_dir + "/*.png") +
                   glob.glob(shot_dir + "/*.bmp"))
    found = {}
    for shot in shots:
        for box in sorted(find_camera(Screen(shot))):
            size = window_size(box)
            if size in found:
                continue
            # Also list each area of a size that vid_dev_test doesn't use
            print(f"{shot}: camera pattern at {box[0]},{box[1]}, "
                  f"{box[2]}x{box[3]} pixels"
                  + (f", window {size[0]}x{size[1]}" if size else ""))
            if size:
                found[size] = shot
                if out_dir:
                    os.makedirs(out_dir, exist_ok=True)
                    ext = os.path.splitext(shot)[1]
                    shutil.copy(shot,
                                f"{out_dir}/camera-{size[0]}x{size[1]}{ext}")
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
    if len(sys.argv) == 3 and sys.argv[1] == "bmp":
        write_bmp(sys.argv[2])
        return 0
    if len(sys.argv) in (3, 4) and sys.argv[1] == "check":
        return check(*sys.argv[2:])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
