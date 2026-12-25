#!/usr/bin/env python3
"""Does the network shift the colour of bright things? Pixels whose brightest channel is above 90 %, network on against off: change of
hue (degrees, only where there is a colour to have one) and of saturation (OKLab chroma over lightness), in SDR and through Auto HDR.
    highlights.py <build> <root> <W> <H> <picture.rgba8,..> [peak nits]     picture "glows": drawn fire, neon and a sun over the first one"""
import subprocess, sys, tempfile, pathlib
import numpy as np
build, root, W, H, pics = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5].split(',')
peak, paper = float(sys.argv[6]) if len(sys.argv) > 6 else 1000.0, 203.0
KNEE = 0.6   # expand.hpp's
T = np.array([[.6274039, .3292830, .0433131], [.0690973, .9195404, .0113623], [.0163914, .0880133, .8955953]])
def lin(c): return np.where(c <= .04045, c / 12.92, ((c + .055) / 1.055) ** 2.4)
def pq(n): v = np.clip(n / 1e4, 0, 1) ** (2610 / 16384); return ((3424 / 4096 + 2413 / 128 * v) / (1 + 2392 / 128 * v)) ** (2523 / 32)
def unpq(e): v = np.clip(e, 0, 1) ** (32 / 2523); return 1e4 * (np.maximum(v - 3424 / 4096, 0) / (2413 / 128 - 2392 / 128 * v)) ** (16384 / 2610)
def expand(c):
    m = c.max(-1, keepdims=True); t = np.clip((m - KNEE) / (1 - KNEE), 0, 1)
    return c * (1 + (peak / paper - 1) * t ** 3) * paper
def lab(c):   # linear BT.709, any scale
    M = np.array([[.4122214708, .5363325363, .0514459929], [.2119034982, .6806995451, .1073969566], [.0883024619, .2817188376, .6299787005]])
    N = np.array([[.2104542553, .7936177850, -.0040720468], [1.9779984951, -2.4285922050, .4505937099], [.0259040371, .7827717662, -.8086757660]])
    return np.cbrt(np.maximum(c @ M.T, 0)) @ N.T
def report(name, a, b, bright):
    A, B = lab(a[bright]), lab(b[bright]); ca, cb = np.hypot(A[:, 1], A[:, 2]), np.hypot(B[:, 1], B[:, 2])
    sa, sb = ca / np.maximum(A[:, 0], 1e-6), cb / np.maximum(B[:, 0], 1e-6); has = (sa > .04) & (sb > .01)
    h = np.degrees(np.arctan2(B[:, 2], B[:, 1]) - np.arctan2(A[:, 2], A[:, 1])); h = np.abs((h + 180) % 360 - 180)[has]
    ds = sb - sa; Y = np.array([.2126, .7152, .0722]); light = (b[bright] @ Y).mean() / (a[bright] @ Y).mean()
    w = lambda v: float(np.sort(np.abs(v))[-max(len(v) // 100, 1):].mean()) if len(v) else float('nan')
    print(f'{name:<16} {bright.mean() * 100:5.2f} % bright | hue {h.mean() if len(h) else float("nan"):5.2f} deg, worst 1 % {w(h):6.2f} | saturation {ds.mean():+.4f} of {sa.mean():.3f}, worst 1 % {w(ds):.3f} | light x{light:.3f}')
d = pathlib.Path(tempfile.mkdtemp()); n8 = []; src = []
first = np.fromfile(next(p for p in pics if p != 'glows'), np.uint8).reshape(H, W, 4)
for i, p in enumerate(pics):
    a = first.copy() if p == 'glows' else np.fromfile(p, np.uint8).reshape(H, W, 4)
    if p == 'glows':
        y, x = np.mgrid[:H, :W].astype(np.float32); l = lin(a[..., :3] / 255.)
        for cx, cy, r, c in ((.15, .3, .05, (1.6, .55, .08)), (.35, .3, .04, (.1, .9, 1.5)), (.55, .3, .04, (1.5, .08, .5)), (.75, .3, .06, (2.0, 1.8, 1.4)), (.25, .7, .05, (1.4, .9, .1)), (.5, .7, .05, (.2, 1.4, .2)), (.8, .7, .05, (.35, .3, 1.6))):
            q = np.hypot(x - cx * W, y - cy * H) / (r * H); l += (np.exp(-q ** 4)[..., None] + .15 * np.exp(-q / 1.5)[..., None]) * np.array(c)
        l = np.clip(l, 0, 1); a[..., :3] = np.round(255 * np.where(l <= .0031308, l * 12.92, 1.055 * np.maximum(l, 1e-9) ** (1 / 2.4) - .055))
    src.append(lin(a[..., :3] / 255.)); a.tofile(d / f's{i}')
    o = np.ones((H, W, 4), np.float16); o[..., :3] = pq(expand(src[-1]) @ T.T); o.tofile(d / f'h{i}')
keep = len(sys.argv) > 7   # a seventh argument: that folder keeps the frames
bright = [np.fromfile(d / f's{i}', np.uint8).reshape(H, W, 4)[..., :3].max(-1) > 229 for i in range(len(pics))]
for kind in 'sh':
    out = d / kind; out.mkdir()
    subprocess.run([f'{build}/look_test', str(W), str(H), root, '6', ','.join(str(d / f'{kind}{i}') for i in range(len(pics))), str(out)], input='on 0 1 1 1 1\n', text=True, check=True, capture_output=True)
    print('SDR' if kind == 's' else f'Auto HDR, peak {peak:.0f}')
    for i, p in enumerate(pics):
        name = pathlib.Path(p).stem
        if kind == 's':
            m = src[i].max(-1); mid = (m > .1) & ~bright[i]; report(name + ' rest', src[i], lin(np.fromfile(out / f'{i}_on.rgba8', np.uint8).reshape(H, W, 4)[..., :3] / 255.), mid)
        if kind == 's': report(name, src[i], lin(np.fromfile(out / f'{i}_on.rgba8', np.uint8).reshape(H, W, 4)[..., :3] / 255.), bright[i])
        else: report(name, expand(src[i]) / peak, np.maximum(unpq(np.fromfile(out / f'{i}_on.rgba8', np.float16).reshape(H, W, 4)[..., :3].astype(np.float64)) @ np.linalg.inv(T).T, 0) / peak, bright[i])
if keep:
    import shutil; shutil.copytree(d, sys.argv[7], dirs_exist_ok=True)
import shutil; shutil.rmtree(d)
