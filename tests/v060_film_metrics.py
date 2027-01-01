#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Offline production em_synth + C120 ROM-based color model (WSL/GCC 13)."""
import ctypes
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"host"))
import pack_emulora_2a as codec

# Classic 24-patch sRGB / D65 digital reference, in row order.
CHART = np.array([
    [115,82,68],[194,150,130],[98,122,157],[87,108,67],[133,128,177],[103,189,170],
    [214,126,44],[80,91,166],[193,90,99],[94,60,108],[157,188,64],[224,163,46],
    [56,61,150],[70,148,73],[175,54,60],[231,199,31],[187,86,149],[8,133,161],
    [243,243,242],[200,200,200],[160,160,160],[122,122,121],[85,85,85],[52,52,52],
])
CHART = np.rint(CHART*4095/255).astype(np.int64)
RAMP = np.repeat(np.arange(4096)[:, None], 3, axis=1)
GRID = np.indices((17,)*3).reshape(3,-1).T*4095//16
SAMPLES = np.vstack((CHART, RAMP, GRID))
WRAPPER = """
#define Z5_V060 1
#include "v050/emulora_2a.h"
void render(UxTable *dst,const UxTable *src,const UxTable *film,unsigned pct,unsigned t,int w) {
    em_synth(dst,src,film,pct,t,w);
}
"""


def require(cond, msg="check failed"):
    if not cond:
        raise RuntimeError(msg)


def key(cb, cr):
    den = np.maximum(1, abs(cb)+abs(cr))
    k = (abs(cr)*32768+den//2)//den
    k = np.where(cb < 0, 65536-k, k)
    return np.where(cr < 0, -k, k) % 131072


def stock_tables():
    with Path(os.environ["Z5II_P0"]).open("rb") as f:
        def read(va, n):
            f.seek(va-0x40000000)
            return np.frombuffer(f.read(2*n), "<i2").astype(np.int64)
        axis = read(0x44b5c290, 64).reshape(32, 2)
        inv = read(0x44b92db6, 9).reshape(3, 3)
        rgb = read(0x44b4c0b6, 195)
        h = read(0x44b4f820+384, 192).reshape(32, 6)
    require(np.array_equal(rgb, codec.NEUTRAL*3), "stock rgb mismatch")
    edge = key(*axis.T)
    require(np.array_equal(edge.argsort(), codec.ORDER), "sector order mismatch")
    require(np.array_equal(np.sort(edge), codec.EDGE[:-1]), "sector edge mismatch")
    yuv = np.rint(np.linalg.inv(inv/1024)*16384).astype(np.int64)
    yuv[:, 1] += [16384,0,0]-yuv.sum(1)
    return inv, yuv, [np.concatenate((np.zeros(10, int), row.T.ravel() & 1023, rgb))
                      .astype("<u2").tobytes() for row in (np.tile([256,0,0,256,0,0], (32,1)), h)]


def model(table, samples, inv, yuv, *, legacy=False):
    """Linear interpolation in 64-code RGB segments and folded Q8 chroma sectors.
    The IC's interpolation/rounding after the register writers is a model.
    """
    words = np.frombuffer(table, "<u2").astype(np.int64)
    curves = words[202:].reshape(3, 65)
    h = ((words[10:202].reshape(6, 32).T+512)%1024)-512
    require(0 <= curves.min() and curves.max() <= 4095 and np.all(words[10:202] < 1024), "curve/h range")
    require(np.all(curves[:,0] == 0), "curve start != 0")
    if not legacy:
        require(np.all(curves[:,-1] == 4095), "curve end != 4095")
    require(np.all(np.diff(curves) > 0), "curve not strictly increasing")
    i, frac = np.divmod(samples, 64)
    frac = np.where(samples == 4095, 64, frac)
    rgb = (curves[np.arange(3),i]*(64-frac)+curves[np.arange(3),i+1]*frac+32)//64
    # Retain 15-bit working precision as in the C120 Tail65 reference.
    work = (rgb*32767+2047)//4095
    y, u, v = ((work@yuv.T+8192)//16384).T
    k = key(u, v)
    edge = np.array(codec.EDGE)
    idx = np.searchsorted(edge, k, side="right")-1
    span = edge[idx+1]-edge[idx]
    w = ((k-edge[idx])*256+span//2)//span
    ordered = h[list(codec.ORDER)]
    a,b,c,d,e,f = ((ordered[idx]*(256-w[:,None]) +
                     ordered[(idx+1)%32]*w[:,None]+128)//256).T
    out = np.column_stack((y+(e*u+f*v+128)//256, (a*u+b*v+128)//256, (c*u+d*v+128)//256))
    raw = (out@inv.T+512)//1024
    return ((np.clip(raw, 0, 32767)*4095+16383)//32767,
            (out*4095+16383)//32767, curves, h, np.any((raw<0)|(raw>32767), axis=1))


def oklab(y):
    linear = np.where(y <= .04045, y/12.92, ((y+.055)/1.055)**2.4)
    lms = linear @ np.array([[.4122214708,.5363325363,.0514459929],
                             [.2119034982,.6806995451,.1073969566],
                             [.0883024619,.2817188376,.6299787005]]).T
    return np.cbrt(lms) @ np.array([[.2104542553,.793617785,-.0040720468],
                                     [1.9779984951,-2.4285922050,.4505937099],
                                     [.0259040371,.7827717662,-.808675766]]).T


def reference_checks(rows, films, fits, previous, inv, yuv):
    """Hold the native pipeline at identity, compare both actual wire packs
    to the archived spectral renders on the calibrator's evaluation split.
    These are digital references, not measurements of developed film."""
    def samples(path):
        with np.load(path) as z:
            return np.vstack([z[k] for k in ("grid","gray","dark","skin","sat")])

    x = samples(fits/"inputs.npz")
    encoded = np.where(x <= .0031308, 12.92*x, 1.055*x**(1/2.4)-.055)
    inputs = np.rint(encoded*4095).astype(np.int64)
    require(inputs.shape == (36352, 3), "inputs shape mismatch")
    for row, (name, file) in zip(rows, codec.STOCKS):
        ref = oklab(samples(fits/"stage2_u202_calibrator/spectral"/(name+"_oracle.npz")))
        for label, folder in (("previous",previous),("current",films)):
            data = (folder/file).read_bytes()
            codec.validate(data)
            rgb = model(data[12:], inputs, inv, yuv, legacy=(label == "previous"))[0]
            distance = np.linalg.norm(oklab(rgb/4095)-ref, axis=1)
            row[label+"_ok_mean"] = float(distance.mean())
            row[label+"_ok_p95"] = float(np.percentile(distance, 95))
        require(row["current_ok_mean"] < row["previous_ok_mean"], f"oklab regressed: {name}")


def run(films, output, *reference):
    inv, yuv, natives = stock_tables()
    responses = []
    rows = []
    with tempfile.TemporaryDirectory(dir=ROOT/"build") as tmp:
        lib = Path(tmp)/"synth.so"
        subprocess.run(["gcc-13","-std=c11","-Wall","-Wextra","-Werror","-O2",
                        "-shared","-fPIC","-I", ROOT/"port-z5ii","-xc","-","-o",lib],
                       check=True, text=True, input=WRAPPER)
        render = ctypes.CDLL(str(lib)).render
        render.argtypes = [ctypes.c_void_p]*3+[ctypes.c_uint, ctypes.c_uint, ctypes.c_int]
        render.restype = None
        out = ctypes.create_string_buffer(794)
        for name, file in codec.STOCKS:
            data = (films/file).read_bytes()
            codec.validate(data)
            require(not any(data[12:32]), f"non-zero ctrl header: {name}")
            if name == "trix":
                require(not any(data[32:288]), "non-zero trix chroma")
            metrics = dict(stock=name, cases=0, min_knot=4096, max_ramp_step=0, max_abs_h=0,
                           min_contrast=1., mono_max=0., max_flat=0, grid_out=0., min_step=0, reversals=0)
            for n, stock in enumerate(natives):
                for pct in (100,80,60,40,20,0):
                    for tone in range(4):
                        for warmth in range(-2,3):
                            render(out, stock, data[12:], pct, tone, warmth)
                            if pct == 0:
                                require(out.raw == stock, "pct=0 != stock")
                            if (n, pct, tone, warmth) == (0, 100, 0, 0):
                                require(out.raw == data[12:], "identity != film")
                            rgb, ycc, curves, h, clipped = model(out.raw, SAMPLES, inv, yuv)
                            ramp = ycc[24:4120, 0]
                            require(not rgb[24].any() and np.all(rgb[4119]==4095), "ramp endpoints")
                            metrics["min_step"] = min(metrics["min_step"],int(np.diff(ramp).min()))
                            metrics["reversals"] += int((np.diff(ramp)<0).sum())
                            delta = np.diff(np.r_[0, np.where(np.diff(ramp))[0]+1, 4096])
                            metrics["max_flat"] = max(metrics["max_flat"], int(delta.max()))
                            metrics["max_ramp_step"] = max(metrics["max_ramp_step"], int(np.diff(ramp).max()))
                            metrics["min_knot"] = min(metrics["min_knot"], int(np.diff(curves).min()))
                            metrics["max_abs_h"] = max(metrics["max_abs_h"], int(abs(h).max()))
                            metrics["min_contrast"] = min(metrics["min_contrast"], (ramp[3072]-ramp[1024])/4095)
                            metrics["grid_out"] = max(metrics["grid_out"], clipped[4120:].mean())
                            if name == "trix" and pct == 100:
                                require(not h[:,:4].any(), "trix chroma non-zero")
                                metrics["mono_max"] = max(metrics["mono_max"], np.ptp(rgb,axis=1).max()/4095)
                            if not tone and warmth == 0 and n == 1:
                                if pct == 100:
                                    metrics["Y25_Y50_Y75"] = ramp[[1024,2048,3072]].tolist()
                                    metrics["patch_chroma"] = float(np.linalg.norm(ycc[:18,1:],axis=1).mean()/4095)
                                    metrics["chart_clipped"] = int(clipped[:24].sum())
                                    responses.append(rgb[:24].astype(float)/4095)
                                metrics[f"chroma_{pct}"] = float(np.linalg.norm(ycc[:18,1:],axis=1).mean()/4095)
                            metrics["cases"] += 1
            require(metrics["mono_max"] <= .005 and metrics["max_abs_h"] < 511, f"mono/h bound: {name}")
            require(metrics["min_contrast"] >= .44 and metrics["max_ramp_step"] <= 5, f"contrast/ramp: {name}")
            require(metrics["min_step"] >= -1 and metrics["max_flat"] <= 8, f"step/flat: {name}")
            rows.append(metrics)
            print(name, metrics["Y25_Y50_Y75"], metrics["min_knot"],metrics["max_flat"],
                  metrics["max_ramp_step"], round(metrics["patch_chroma"],4), flush=True)
    rgb = np.array(responses)
    dist = np.sqrt(np.mean((rgb[:,None]-rgb[None,:])**2, axis=(2,3)))
    np.fill_diagonal(dist, np.inf)
    for row, distances in zip(rows, dist):
        row["nearest"] = rows[distances.argmin()]["stock"]
        row["nearest_rms"] = float(distances.min())
    require(dist.min() > .005, "stocks too close")
    if reference:
        reference_checks(rows, films, *reference, inv, yuv)
    output.write_text(json.dumps(rows, indent=2)+"\n")


if __name__ == "__main__":
    if len(sys.argv) not in (3, 5):
        sys.exit("usage: v060_film_metrics.py pack out.json [fits_dir previous_pack]")
    run(*map(Path, sys.argv[1:]))
