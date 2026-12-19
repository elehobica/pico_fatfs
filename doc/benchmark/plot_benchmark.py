#!/usr/bin/env python3
#------------------------------------------------------
# Copyright (c) 2026, Elehobica
# Released under the BSD-2-Clause
# refer to https://opensource.org/licenses/BSD-2-Clause
#------------------------------------------------------
"""Read the benchmark logs and write the graphs (PNG) and/or the data of the interactive page.

usage: plot_benchmark.py [--bench-dir DIR] [--readme FILE] [--png-dir DIR] [--data-js FILE]

The logs are DIR/NN - Vendor Name Capacity/benchmark_{pico,pico2}_{SPI,SPI_PIO,SDIO}_{512,4096}.log.
The picture of each card is taken from the card table of the README (doc/microsd/*), and the page expects it in microsd/.
--data-js needs only the Python standard library; --png-dir needs matplotlib.
"""
import argparse
import json
import re
import statistics
from pathlib import Path

BOARDS = [("pico", "Pico"), ("pico2", "Pico 2")]
IFS = [("SPI", "SPI"), ("SPI_PIO", "SPI PIO"), ("SDIO", "SDIO")]
SIZES = [512, 4096]


def parse_log(path):
    """returns {'clk': str, 'pad': str, 'card': {...}, 'write': [[speed, max, min, avg], ...], 'read': [...]}"""
    res = {"clk": "", "pad": "", "card": {}, "write": [], "read": []}
    cur = None
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("Operation"):
            res["clk"] = re.sub(r"\s+", " ", line[len("Operation"):]).strip()
        elif line.startswith("SCK / CLK pad:"):
            res["pad"] = line.split(":", 1)[1].strip()
        elif line.startswith("Card ID:"):
            res["card"]["id"] = line.split(":", 1)[1].strip()
        elif line.startswith("Type is "):
            res["card"]["fs"] = line[len("Type is "):].strip()
        elif line.startswith("Card size:"):
            res["card"]["size"] = re.sub(r"\s+", " ", line.split(":", 1)[1]).strip()
        elif line.startswith("write speed"):
            cur = "write"
        elif line.startswith("read speed"):
            cur = "read"
        elif cur and re.match(r"^\s*[0-9.]+\s*,", line):
            res[cur].append([float(x) for x in line.split(",")[:4]])
    return res


SPEC_COLS = ["vendor", "name", "capacity", "pn", "standard", "format"]


def card_table(readme):
    """returns {card number: {'image': file name of its picture, 'spec': {vendor, name, ...}}}
    from the card table of the README (| # | Image | Vendor | Name | Capacity | P/N | Standard | Format |)"""
    table = {}
    if readme and readme.exists():
        for line in readme.read_text(errors="replace").splitlines():
            m = re.match(r'^\|\s*(?:<a [^>]*>)?(\d+)(?:</a>)?\s*\|\s*(?:<a [^>]*>)?<img src="([^"]+)"[^|]*\|(.*)\|\s*$', line)
            if m:
                cols = [c.strip() for c in m.group(3).split("|")]
                spec = dict(zip(SPEC_COLS, cols)) if len(cols) == len(SPEC_COLS) else {}
                table[int(m.group(1))] = {"image": Path(m.group(2)).name, "spec": spec}
    return table


def load(bench_dir, readme=None):
    table = card_table(readme)
    cards = []
    for d in sorted(p for p in bench_dir.iterdir() if p.is_dir()):
        m = re.match(r"^(\d+) - (.+)$", d.name)
        if not m:
            continue
        data = {}
        for board, _ in BOARDS:
            for iface, _ in IFS:
                for size in SIZES:
                    f = d / f"benchmark_{board}_{iface}_{size}.log"
                    if f.exists():
                        data[(board, iface, size)] = parse_log(f)
        no = int(m.group(1))
        t = table.get(no, {})
        cards.append({"no": no, "name": m.group(2), "folder": d.name, "image": t.get("image"), "spec": t.get("spec", {}),
                      "data": data})
    return cards


def write_data_js(cards, out):
    doc = {
        "boards": [{"id": b, "label": l} for b, l in BOARDS],
        "ifs": [{"id": i, "label": l} for i, l in IFS],
        "sizes": SIZES,
        "cards": [{
            "no": c["no"],
            "name": c["name"],
            "folder": c["folder"],
            "image": f"microsd/{c['image']}" if c["image"] else None,
            "spec": c["spec"],
            # card ID, file system and size as the logs show them (from one of the logs that have them)
            "info": next((v["card"] for _, v in sorted(c["data"].items(), reverse=True) if v["card"]), {}),
            "logs": {f"{b}_{i}_{s}": {k: v[k] for k in ("clk", "pad", "write", "read")} for (b, i, s), v in c["data"].items()},
        } for c in cards],
    }
    out.parent.mkdir(parents=True, exist_ok=True)
    # a script (not JSON) so that the page also works when opened as a local file
    out.write_text("window.BENCHMARK_DATA = " + json.dumps(doc, separators=(",", ":")) + ";\n")


# ---- PNG (static graphs for the README) ----

IF_COLOR = {"SPI": "#257de0", "SPI_PIO": "#f47230", "SDIO": "#00b894"}
TEXT, TEXT2, GRID = "#191919", "#666666", "#e6e6e6"
ROWS = [(b, i) for i, _ in IFS for b, _ in BOARDS]  # SPI (Pico, Pico 2), SPI PIO (...), SDIO (...)
BAR_H = 0.8 / len(ROWS)


def _color(board, iface):
    from matplotlib.colors import to_rgb
    r, g, b = to_rgb(IF_COLOR[iface])
    a = 0.5 if board == "pico" else 0.0  # Pico: light tint, Pico 2: full color
    return (r + (1 - r) * a, g + (1 - g) * a, b + (1 - b) * a)


def _card_layout(ax, cards):
    ax.set_yticks(range(len(cards)))
    ax.set_yticklabels([f"{c['no']}  {c['name']}" for c in cards], color=TEXT)
    ax.set_ylim(len(cards) - 0.5, -0.5)
    for k in range(len(cards) - 1):
        ax.axhline(k + 0.5, color=GRID, lw=0.8, zorder=0)
    ax.tick_params(axis="y", length=0)
    for s in ("top", "right", "left"):
        ax.spines[s].set_visible(False)
    ax.spines["bottom"].set_color(TEXT2)
    ax.tick_params(axis="x", colors=TEXT2)


def plot_performance(cards, op, out):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Patch
    fig, axes = plt.subplots(1, 2, figsize=(13, 0.62 * len(cards) + 2.2), sharey=True)
    for ax, size in zip(axes, SIZES):
        _card_layout(ax, cards)
        for k, c in enumerate(cards):
            for r, (board, iface) in enumerate(ROWS):
                d = c["data"].get((board, iface, size))
                if not d or not d[op]:
                    continue
                sp = [v[0] for v in d[op]]
                y = k - 0.4 + BAR_H * (r + 0.5)
                ax.barh(y, statistics.median(sp), height=BAR_H * 0.85, color=_color(board, iface), zorder=2)
                if max(sp) > min(sp):
                    w = BAR_H * 0.3
                    ax.plot([min(sp), max(sp)], [y, y], color=TEXT, lw=0.9, zorder=3)
                    ax.plot([min(sp)] * 2, [y - w, y + w], color=TEXT, lw=0.9, zorder=3)
                    ax.plot([max(sp)] * 2, [y - w, y + w], color=TEXT, lw=0.9, zorder=3)
        ax.set_title(f"{size} bytes per f_{op}()", color=TEXT, fontsize=11)
        ax.set_xlabel("KB/s (1 KB = 1000 bytes)", color=TEXT2)
        ax.grid(axis="x", color=GRID, lw=0.8, zorder=0)
        ax.set_xlim(left=0)
    fig.suptitle(f"{op.capitalize()} performance  (bar: median of passes, whisker: min - max)",
                 color=TEXT, fontsize=13)
    handles = [Patch(facecolor=_color(b, i), label=f"{bl} {il}") for i, il in IFS for b, bl in BOARDS]
    fig.legend(handles=handles, loc="upper center", ncol=6, frameon=False,
               bbox_to_anchor=(0.5, 0.985 - 0.35 / fig.get_figheight()))
    fig.tight_layout(rect=(0, 0, 1, 1 - 0.75 / fig.get_figheight()))
    fig.savefig(out, dpi=110)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bench-dir", type=Path, default=Path(__file__).resolve().parent)
    ap.add_argument("--readme", type=Path, help="default: README.md two levels above --bench-dir")
    ap.add_argument("--png-dir", type=Path)
    ap.add_argument("--data-js", type=Path)
    args = ap.parse_args()
    if not args.png_dir and not args.data_js:
        ap.error("give --png-dir and/or --data-js")
    cards = load(args.bench_dir, args.readme or args.bench_dir.resolve().parent.parent / "README.md")
    if not cards:
        ap.error(f"no card folder in {args.bench_dir}")
    if args.data_js:
        write_data_js(cards, args.data_js)
    if args.png_dir:
        args.png_dir.mkdir(parents=True, exist_ok=True)
        for op in ("write", "read"):
            plot_performance(cards, op, args.png_dir / f"{op}_performance.png")


if __name__ == "__main__":
    main()
