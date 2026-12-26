"""Check that macOS screenshots show the Colorbar pattern.

  vid_colorbar.py DIR [OUTDIR]
      Check that the screenshots in DIR show the Colorbar pattern, as drawn
      by the Metal renderer, at each window size that vid_dev_test uses.
      Copy the first screenshot that shows it at each size to OUTDIR.

The screenshots are read with sips, so this runs only on macOS.
"""
import glob
import os
import shutil
import struct
import subprocess
import sys
import tempfile

# The bars of the Colorbar device, left to right
COLORBAR = [
    (255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
    (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0),
]
TOL = 48
# The window sizes of vid_dev_test, in points
SIZES = [(176, 144), (352, 288), (704, 576)]
# Pixels between the samples of the first pass
ROW_STEP, COL_STEP = 8, 4


class Shot:
    def __init__(self, path):
        with tempfile.TemporaryDirectory() as d:
            bmp = os.path.join(d, "shot.bmp")
            subprocess.run(["sips", "-s", "format", "bmp", path, "--out", bmp],
                           capture_output=True, check=True)
            with open(bmp, "rb") as f:
                data = f.read()
        off = struct.unpack_from("<I", data, 10)[0]
        w, h, _, bits = struct.unpack_from("<iiHH", data, 18)
        self.bpp = bits // 8
        self.w, self.h = w, abs(h)
        stride = (w * self.bpp + 3) & ~3
        self.rows = [data[off + y * stride:off + y * stride + w * self.bpp]
                     for y in range(self.h)]
        if h > 0:
            self.rows.reverse()

    def label(self, x, y):
        """Return the index of the Colorbar bar that the pixel matches, or
        -1."""
        i = x * self.bpp
        b, g, r = self.rows[y][i:i + 3]
        for n, (cr, cg, cb) in enumerate(COLORBAR):
            if abs(r - cr) <= TOL and abs(g - cg) <= TOL and abs(b - cb) <= TOL:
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


def find_colorbars(shot):
    """Return the left, top, width and height in pixels of each area that
    shows the Colorbar pattern."""
    found = set()
    for y in range(0, shot.h, ROW_STEP):
        runs = []
        for x in range(0, shot.w, COL_STEP):
            n = shot.label(x, y)
            if runs and runs[-1][0] == n:
                runs[-1][2] = x
            else:
                runs.append([n, x, x])
        # Drop up to two samples in a row that match no bar, from the
        # bars' edges, which blend over twice as many pixels on a Retina
        # screen
        runs = [r for r in runs if r[0] >= 0 or r[2] - r[1] > COL_STEP]
        for i in range(len(runs) - 7):
            if [r[0] for r in runs[i:i + 8]] != list(range(8)):
                continue
            # Measure the six coloured bars. The white and the black ones
            # may run into a title bar or a dark background.
            x1 = runs[i + 1][1]
            left = x1 - shot.extent(x1, y, -1, 0, 1)
            x6 = runs[i + 6][2]
            right = x6 + shot.extent(x6, y, 1, 0, 6)
            bar = (right - left + 1) / 6
            if any(abs(r[2] - r[1] + COL_STEP - bar) > 2 * COL_STEP
                   for r in runs[i + 1:i + 7]):
                continue
            # The places of the white and the black bars must be on the
            # screen, and the bars must fill at least the middle half of
            # them, as YUV colours blend at the edges of the bars
            if (left - bar < -0.5 or right + 1 + bar > shot.w + 0.5 or
                    any(shot.label(x, y) != 0 for x in
                        range(round(left - bar * 3 / 4),
                              round(left - bar / 4))) or
                    any(shot.label(x, y) != 7 for x in
                        range(round(right + 1 + bar / 4),
                              round(right + 1 + bar * 3 / 4)))):
                continue
            left -= bar
            tops, bottoms = [], []
            for n in range(1, 7):
                x = int(left + (n + 0.5) * bar)
                tops.append(y - shot.extent(x, y, 0, -1, n))
                bottoms.append(y + shot.extent(x, y, 0, 1, n))
            if max(tops) - min(tops) > 2 or max(bottoms) - min(bottoms) > 2:
                continue
            top, bottom = max(tops), min(bottoms)
            found.add((round(left), top, round(bar * 8), bottom - top + 1))
    return found


def screen_scale():
    """Return the pixels per point of the main screen."""
    out = subprocess.run(
        ["osascript", "-l", "JavaScript", "-e",
         'ObjC.import("AppKit"); $.NSScreen.mainScreen.backingScaleFactor'],
        capture_output=True, check=True, text=True).stdout
    return int(float(out))


def window_size(box, scale):
    """Return the window size in points that the area has, or None."""
    _, _, w, h = box
    for size in SIZES:
        if (abs(w - size[0] * scale) <= 2 * scale and
                abs(h - size[1] * scale) <= 2 * scale):
            return size
    return None


def check(shot_dir, out_dir=None):
    shots = sorted(glob.glob(shot_dir + "/*.png"))
    scale = screen_scale()
    print(f"The screen has {scale} pixel(s) per point")
    found = {}
    for path in shots:
        for box in sorted(find_colorbars(Shot(path))):
            size = window_size(box, scale)
            if size in found:
                continue
            # Also list each area of a size that vid_dev_test doesn't use
            print(f"{path}: Colorbar at {box[0]},{box[1]}, "
                  f"{box[2]}x{box[3]} pixels"
                  + (f", window {size[0]}x{size[1]}" if size else ""))
            if size:
                found[size] = path
                if out_dir:
                    os.makedirs(out_dir, exist_ok=True)
                    shutil.copy(path,
                                f"{out_dir}/colorbar-{size[0]}x{size[1]}.png")
    missing = [f"{w}x{h}" for w, h in SIZES if (w, h) not in found]
    if missing:
        print(f"::error::none of {len(shots)} screenshots shows the Colorbar "
              f"pattern at {', '.join(missing)}")
        return 1
    return 0


def main():
    if len(sys.argv) in (2, 3):
        return check(*sys.argv[1:])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
