#!/usr/bin/env python3
#------------------------------------------------------
# Copyright (c) 2026, Elehobica
# Released under the BSD-2-Clause
# refer to https://opensource.org/licenses/BSD-2-Clause
#------------------------------------------------------
"""Take the screenshots of the graph page shown in the README (digest_write.png, digest_read.png).

usage: screenshot_digest.py --site DIR [--out-dir DIR] [--browser CMD]

DIR is the built page (index.html, data.js, microsd/). The browser is Chrome / Chromium, or Firefox,
run headless. The screenshot is taken with a tall window and cut below the chart. Needs Pillow.
"""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

from PIL import Image, ImageChops

WIDTH, HEIGHT = 900, 2400
VIEW = "digest=true&theme=light&metric=speed&range=band&size=4096&board=pico&if=SPI,SPI_PIO,SDIO"
SHOTS = [("write", "digest_write.png"), ("read", "digest_read.png")]
MARGIN = 16  # pixels kept below the chart


def find_browser():
    for name in ("google-chrome", "chromium", "chromium-browser", "firefox"):
        path = shutil.which(name)
        if path:
            return path
    raise SystemExit("no browser found (google-chrome, chromium or firefox)")


def screenshot(browser, url, out):
    if "firefox" in Path(browser).name:
        with tempfile.TemporaryDirectory() as prof:
            cmd = [browser, "--headless", "--no-remote", "--profile", prof,
                   f"--window-size={WIDTH},{HEIGHT}", "--screenshot", str(out), url]
            subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    else:
        cmd = [browser, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-sandbox",
               "--virtual-time-budget=5000", f"--window-size={WIDTH},{HEIGHT}", f"--screenshot={out}", url]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    if not out.exists():
        raise SystemExit(f"screenshot not written: {out}")


def crop_bottom(path):
    """cut the empty area (background color of the bottom-left pixel) below the content"""
    im = Image.open(path).convert("RGB")
    bg = Image.new("RGB", im.size, im.getpixel((0, im.height - 1)))
    box = ImageChops.difference(im, bg).getbbox()
    if box:
        im = im.crop((0, 0, im.width, min(im.height, box[3] + MARGIN)))
    im.save(path, optimize=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--site", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, help="default: --site")
    ap.add_argument("--browser", help="default: the first of google-chrome, chromium, chromium-browser, firefox")
    args = ap.parse_args()
    browser = args.browser or find_browser()
    index = (args.site / "index.html").resolve()
    out_dir = args.out_dir or args.site
    out_dir.mkdir(parents=True, exist_ok=True)
    for op, name in SHOTS:
        out = (out_dir / name).resolve()
        out.unlink(missing_ok=True)
        screenshot(browser, f"{index.as_uri()}#{VIEW}&op={op}", out)
        crop_bottom(out)
        print(f"{out} ({Image.open(out).size[0]} x {Image.open(out).size[1]})")


if __name__ == "__main__":
    main()
