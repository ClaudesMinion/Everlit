"""Text protection (amdnr_set_hud 2, amdnr_text.comp), judged on the very first frame: subtitles over a picture, a menu, the bare picture.
   text_check.py <build dir> <root> <preset> <rgba8|pq|scrgb> <picture.rgba8 1920x1080>"""
import sys, subprocess, numpy as np
from PIL import Image, ImageDraw, ImageFont
W, H = 1920, 1080
build, root, preset, kind, path = sys.argv[1:]
font = lambda s: ImageFont.load_default(s)
bare = Image.frombytes("RGBA", (W, H), open(path, "rb").read()).convert("RGB")
def lines(im, rows):   # the picture with its lettering, and where the ink is
    im = im.copy(); ink = Image.new("L", (W, H)); d, i = ImageDraw.Draw(im), ImageDraw.Draw(ink)
    for x, y, s, c, edge in rows:
        d.text((x, y), "We ride at dawn, 0123", font=font(s), fill=c, stroke_width=edge, stroke_fill=(0, 0, 0)); i.text((x, y), "We ride at dawn, 0123", font=font(s), fill=255)
    return im, np.asarray(ink) > 200
menu = Image.new("RGB", (W, H)); d = ImageDraw.Draw(menu)
for y in range(200, 800, 60): d.rectangle((1200, y, 1320, y + 44), fill=(60, 60, 60)); d.rectangle((1340, y, 1460, y + 44), fill=(180, 180, 180))
# a tree against the light: a sky with a slow gradient, seen through gaps of a few pixels
n = np.random.default_rng(1).random((H // 6 + 2, W // 6 + 2)); leaf = np.asarray(Image.fromarray((n * 255).astype(np.uint8)).resize((W, H), Image.BICUBIC)) < 150
leaf[:, :600] = False; y = np.linspace(0, 12, H)[:, None]
tree = np.stack([np.broadcast_to(np.round(c + y), (H, W)) for c in (180, 200, 230)], -1); tree = np.where(leaf[..., None], np.random.default_rng(2).integers(20, 60, (H, W, 3)), tree).astype(np.uint8)
film = np.asarray(bare).copy(); film[:133] = film[-133:] = 0   # bars whose edges fall inside a tile
scenes = {"subtitles": lines(bare, [(500, 900, 40, (255, 255, 255), 2), (500, 960, 30, (255, 214, 90), 1), (60, 60, 28, (235, 235, 235), 0)]),
          "menu": lines(menu, [(300, y, 34, (90, 90, 90), 0) for y in range(200, 800, 60)] + [(300, 80, 60, (120, 0, 0), 0)]), "bars": (Image.fromarray(film), None), "bare": (bare, None), "tree": (Image.fromarray(tree), None)}
ok = True
for name, (im, ink) in scenes.items():
    x = np.asarray(im).astype(np.int16); f = np.full((H, W, 4), 255, np.uint8); f[..., :3] = x
    out = []
    for on in "02":
        r = subprocess.run([build + "/hud_test", str(W), str(H), root, preset, on, kind, "0"], input=f.tobytes(), stdout=subprocess.PIPE)
        if r.returncode: sys.exit("hud_test failed")
        out.append(np.frombuffer(r.stdout, np.uint8).reshape(H, W, 4)[..., :3].astype(np.int16))
    was, now = (np.abs(o - x).sum(-1).astype(float) for o in out)
    if name == "bars":
        z = np.asarray(im).max(-1) == 0; z[133:-133] = False; v = was[~z].size and 100 * (np.abs(out[0] - out[1]).sum(-1) > 3)[~z].mean()
        good = now[z].max() == 0 and v < 1; say = f"bars at most {was[z].max():.0f} codes off black without, {now[z].max():.0f} with; {v:.2f} % of the picture touched"
    elif ink is None: v = 100 * (np.abs(out[0] - out[1]).sum(-1) > 3).mean(); good = v < 1; say = f"{v:.2f} % of the scene touched"
    else:
        m = ink if name == "subtitles" else np.ones((H, W), bool)
        v = 100 * (1 - now[m].sum() / max(was[m].sum(), 1)); good = v > (60 if name == "subtitles" else 95); say = f"{v:.0f} % of the change taken back"
        if name == "subtitles": say += " (by line " + ", ".join(f"{100 * (1 - now[a:b][m[a:b]].sum() / was[a:b][m[a:b]].sum()):.0f}" for a, b in ((890, 955), (955, 1000), (50, 100))) + ")"
    ok &= good; print(f"{kind} {name}: {say}{'' if good else '  FAIL'}")
print("PASS" if ok else "FAIL"); sys.exit(not ok)
