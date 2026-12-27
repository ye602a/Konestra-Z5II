# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Compare actual native scanout, keeping all bounds half-open."""
import json
import shutil
import time
import menu_replay
from PIL import Image, ImageChops
from build import OUT, ensure, sha


# The Portrait output scales the 640x422 target by 4/3. The content
# starts at (277,480). Include the two-tap scanout filter footprint.
CONTENT = (276, 478, 1094, 786)
ROTATE = [960, 1280, 1280, 960, 2048, -2048, 2619392]


def calibration(image):
    def patch(x, y):
        return image.crop((x-3, y-3, x+3, y+3))

    def solid(x, y):
        colors = patch(x, y).getcolors()
        ensure(len(colors) == 1, "uneven marker")
        return colors[0][1]

    colors = [solid(x, y) for x, y in ((300, 502), (1061, 508), (309, 756),
                                       (1061, 756), (315, 513), (480, 540))]
    print("calibration", colors, flush=True)
    # Independent reference run through the same C 1.20 YYUV/Op-2 path.
    # The native color conversion is not an RGB pass-through. Check the
    # flat interiors exactly, as well as the bounds of every solid region.
    reference = [(229, 63, 49), (96, 226, 70), (65, 97, 242),
                 (229, 185, 25), (173, 51, 198), (37, 43, 65)]
    ensure(colors == reference, "marker position/color or overlap")
    bounds = [(294, 497, 325, 519), (1046, 497, 1077, 519),
              (294, 745, 325, 767), (1046, 745, 1077, 767),
              (310, 509, 369, 539), (654, 589, 713, 671)]
    # Both arms and their intersection must have the same non-background fill.
    cyan = solid(408, 576)
    ensure(cyan != colors[-1] and cyan[1] > cyan[0] and cyan[2] > cyan[0] and
           all(solid(x, y) == cyan for x, y in ((437, 552), (437, 576), (457, 576), (437, 600))),
           "nonzero winding at overlap")
    print("solid cross", cyan, flush=True)
    region = image.crop(CONTENT)
    for color, expected in zip(reference[:5] + [(255, 255, 255)], bounds, strict=True):
        r, g, b = ImageChops.difference(region, Image.new("RGB", region.size, color)).split()
        mask = ImageChops.lighter(r, ImageChops.lighter(g, b)).point(lambda v: 0 if v else 255)
        box = mask.getbbox()
        ensure(box and tuple(n + d for n, d in zip(box, CONTENT[:2]*2)) == expected, "solid bounds")
    # 5x7 bitmap at 9 backing pixels per cell. Check 36 interior pixels
    # per bit, including every hole, excluding resampled edges.
    for row, mask in enumerate((14, 17, 17, 31, 17, 17, 17)):
        for col in range(5):
            rgb = solid(659 + col*12, 594 + row*12)
            ensure(min(rgb) >= 245 if mask & (16 >> col) else rgb == colors[-1], "A mask")
    return colors


def verify_pixels(args, display, frames):
    by_name = {item["name"]: item for item in frames}
    end = by_name["exit"]["frame"]["scene"]
    ensure(end[1] == end[2] == end[3] == end[14] > 1 and not any(end[10:14]), "scene teardown")
    ensure(end[4:10] == [640, 422, 12, 180, 624, 408] and end[17:] == [1, 4, 2], "scene target")
    ensure(not display.stats.gfx_skips, "unmodelled draw")
    if display.stats.rotation or display.stats.clocked:
        ensure(display.stats.rotation and all(r == ROTATE for r in display.stats.rotation), "Op-2 rotation")
    else:
        # Mainline omits FXROT. Require independently pinned upright frames.
        ensure(display.stats.key_frames or display.stats.dwell, "missing native input")
        for step, key in (("preview", "preview.idle"), ("photo", "photo"), ("tabs", "tab.0")):
            ensure(by_name[step]["frame"]["rgb"] == menu_replay.REFERENCES[key], "portrait " + step)
    ensure(by_name["setup_first"]["frame"]["rgb"] == by_name["exit"]["frame"]["rgb"], "Setup changed")
    dest = OUT / "r136" / "r135" / args.case
    dest.mkdir(parents=True, exist_ok=True)
    data = dict(end=end, skips=display.stats.gfx_skips, rotation=display.stats.rotation[-1:], frames={})
    images = {}
    for name in ("setup_first", "first", "play", "pause", "exit"):
        if name == "first":
            src, frame = args.out / "first.png", display.captures[name]
        else:
            item = by_name[name]
            src, frame = args.out / item["png"], item["frame"]
        png = dest / (name + ".png")
        shutil.copyfile(src, png)
        ensure(sha(png.read_bytes()) == frame["sha256"], "candidate mismatch")
        image = Image.open(png).convert("RGB")
        ensure(image.size == (1280, 960), "portrait scanout")
        images[name] = image
        data["frames"][name] = dict(png=frame["sha256"], scene=frame["scene"], pool=frame["pool"],
                                    seq=frame["seq"], ticks=frame["ticks"])
        if name in ("first", "play") and args.case in ("Q3-scene-calib", "Q3-upstream-wlm"):
            ppm = dest / (name + ".ppm")
            image.save(ppm)
            raw = ppm.read_bytes()
            ensure(raw == b"P6\n1280 960\n255\n" + image.tobytes(), "P6 encoding")
            data["frames"][name]["ppm"] = sha(raw)
    diff = ImageChops.difference(images["play"], images["first"])
    data["bbox"] = diff.getbbox()
    data["pixels"] = 1280 * 960 - dict((v, n) for n, v in diff.getcolors(1280*960)).get((0, 0, 0), 0)
    print("pixel change", data["bbox"], data["pixels"], data["rotation"], flush=True)
    diff.paste((0, 0, 0), CONTENT)
    ensure(not diff.getbbox() and data["pixels"] > 0, "scene spill or no change")
    ensure(not ImageChops.difference(images["setup_first"], images["exit"]).getbbox(), "restore")
    data.update(content=CONTENT, outside=0, restore=0)
    if args.case == "Q3-scene-calib":
        ensure(data["frames"]["first"]["scene"][3] < 14 and end[15] == 19, "pattern sequence")
        ensure(data["bbox"] == (277, 479, 1094, 785) and data["pixels"] == 250002,
               "clear footprint or calibration clipping")
        data["calibration"] = calibration(images["play"])
    (dest / "stats.json").write_text(json.dumps(data, indent=2) + "\n")


class InFlightKey:
    """Inject the next MCU press while the guest is inside a scene transaction."""
    def __init__(self, qmp, address, frame):
        self.qmp, self.address, self.frame = qmp, address, frame

    def call(self, command, **kwargs):
        ensure(command == "qom-set" and kwargs["value"] in ("left", "menu"), "interrupt key")
        until = time.monotonic() + 5
        while time.monotonic() < until:
            self.qmp.call("stop")
            try:
                s = self.qmp.words(self.address, 20)
                if len(s) == 20 and s[16] & 1:
                    self.frame["interrupt"] = s
                    print("press during submit", kwargs["value"], s, flush=True)
                    return self.qmp.call(command, **kwargs)
            finally:
                self.qmp.call("cont")
            time.sleep(.015)
        raise ValueError("no in-flight frame to interrupt")


def verify_interrupt(args, display, d):
    dest = OUT / "r136" / "r135" / args.case
    dest.mkdir(exist_ok=True)
    items = {entry["name"]: entry for entry in d["menu"]}
    frames = {k: item["frame"] for k, item in items.items()}
    ensure(not display.stats.gfx_skips and d["heap_free"] == d["pools"][1], "graphics or heap")
    for name, frame in frames.items():
        s = frame["scene"]
        ensure(not any(s[10:13]) and frame["pool"] >= 7864320, name + " error or budget")
        if name.startswith(("cut", "setup", "live", "exit")):
            ensure(s[1] == s[2] == s[3] == s[14] and not s[13] and not s[16] % 2, name + " teardown")
        if name.startswith(("setup", "live", "exit", "play", "cut", "preview")):
            shutil.copyfile(display.folder / items[name]["png"], dest / (name + ".png"))
    for name in ("setup2", "setup3", "exit", "live2", "live3"):
        ref = "preview" if name.startswith("live") else "setup_first"
        ensure(frames[name]["rgb"] == frames[ref]["rgb"], name + " restore")
    for i, name in enumerate(("play", "play2", "play3"), 1):
        first = display.captures[name]
        play = frames[name]
        cut = frames["cut" + str(i)]
        ensure(first["scene"][3] < play["scene"][3] <= cut["scene"][3], "interrupted motion")
        at_key = play["interrupt"]
        ensure(at_key[16] & 1 and not any(at_key[10:13]) and cut["scene"][16] > at_key[16],
               "key must interrupt active transaction")
        print(name, "presented", first["scene"][3], play["scene"][3], cut["scene"][3], flush=True)
    (dest / "stats.json").write_text(json.dumps(frames, indent=2) + "\n")
    print("PASS three active cuts, zero Setup and LiveView restore delta")
