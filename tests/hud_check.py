"""HUD protection, judged on moving pictures with a drawn HUD: how much of NR's change is taken back on the HUD, and beside it.
   hud_check.py <build dir> <root> <preset> <rgba8|pq|scrgb> <picture.rgba8 1920x1080 [#zoom|#sky] | film> .. [--save dir] [--motion] [--gate]
--motion: with the game's own motion beside the frames, which finds the HUD at once.
A picture slides (or #zoom: driving forward; #sky: only its lower half slides), stops at frame 130 and goes on at 170."""
import sys, os, tempfile, subprocess, threading, numpy as np
from PIL import Image, ImageDraw, ImageFont
W, H, N, AT = 1920, 1080, 215, (4, 60, 120, 160, 210)
def option(name, has=True):
    if name not in sys.argv: return None
    i = sys.argv.index(name); v = sys.argv[i + 1] if has else True; del sys.argv[i:i + 1 + has]; return v
save, gate, led = option("--save"), option("--gate", False), option("--motion", False)
build, root, preset, kind, *scenes = sys.argv[1:]
font = lambda s: ImageFont.load_default(int(s * 1.5))
S = lambda *v: tuple(int(x * 1.5) for x in v)
def hud(n):   # what the HUD draws, and what each pixel of it is: 1 solid, 2 text on glass, 3 glass, 4 inside the map, 5 a number that changes
    im = Image.new("RGBA", (W, H)); d = ImageDraw.Draw(im); lab = Image.new("L", (W, H)); l = ImageDraw.Draw(lab); l.fontmode = "1"
    for D, c in ((d, (255,) * 4), (l, 1)): D.text(S(40, 30), "$ 12,450", font=font(30), fill=c); D.text(S(40, 70), "MISSION: Reach the harbour", font=font(18), fill=c)
    for D, a, b, c in ((d, (20, 20, 20, 255), (60, 200, 80, 255), (230, 230, 230, 255)), (l, 1, 1, 1)):
        D.rectangle(S(40, 640, 260, 660), fill=a); D.rectangle(S(43, 643, 190, 657), fill=b); D.rectangle(S(40, 640, 260, 660), outline=c)
    d.rectangle(S(960, 40, 1240, 130), fill=(10, 14, 20, 128)); l.rectangle(S(960, 40, 1240, 130), fill=3)
    for D, c in ((d, (240, 220, 120, 255)), (l, 2)): D.text(S(975, 50), "OBJECTIVE", font=font(20), fill=c); D.text(S(975, 82), "Follow the red car", font=font(18), fill=c)
    x, y, r = 1140, 580, 90
    for D, a, b in ((d, (240, 240, 240, 255), (50, 60, 55, 255)), (l, 1, 4)): D.ellipse(S(x - r, y - r, x + r, y + r), fill=a); D.ellipse(S(x - r + 5, y - r + 5, x + r - 5, y + r - 5), fill=b)
    for k in range(5):
        a = n * .02 + k * 1.3; d.line(S(x - 80 * np.cos(a), y - 80 * np.sin(a), x + 80 * np.cos(a), y + 80 * np.sin(a)), fill=(150, 150, 140, 255), width=9)
    for D, c in ((d, (255,) * 4), (l, 5)): D.text(S(620, 650), str(80 + n // 6), font=font(36), fill=c)
    return np.asarray(im).astype(np.float32), np.asarray(lab)
def world(scene):
    path, _, how = scene.partition("#")
    if not path.endswith(".rgba8"):
        p = subprocess.Popen(["ffmpeg", "-v", "error", "-ss", how or "2", "-i", path, "-frames:v", str(N), "-vf", f"scale={W}:{H}", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE)
        while len(b := p.stdout.read(W * H * 3)) == W * H * 3: yield np.frombuffer(b, np.uint8).reshape(H, W, 3)
        return
    im = Image.frombytes("RGBA", (W, H), open(path, "rb").read()).convert("RGB"); a = np.asarray(im); wide = np.concatenate((a, a[:, ::-1]), 1)
    for n in range(N):
        m = min(n, 130) + max(n - 170, 0); x = int(m * 2.6)
        if how == "zoom": s = .9965 ** m / 2; yield np.asarray(im.resize((W, H), Image.BICUBIC, box=(W / 2 - W * s, H / 2 - H * s, W / 2 + W * s, H / 2 + H * s)))
        elif how == "sky": b = a.copy(); b[H // 2:] = wide[H // 2:, x:x + W]; yield b
        else: yield wide[:, x:x + W]
def vectors(scene):   # of each frame of world(), where a place was less where it is, in parts of the frame
    how = scene.partition("#")[2]; out = np.zeros((N, 36, 64, 2), np.float32); M = [min(n, 130) + max(n - 170, 0) for n in range(N)]
    for n in range(1, N):
        if how == "zoom": s = .9965 ** (M[n] - M[n - 1]) - 1; out[n, ..., 0] = ((np.arange(64) + .5) / 64 - .5) * s; out[n, ..., 1] = (((np.arange(36) + .5) / 36 - .5) * s)[:, None]
        else: out[n, 18 if how == "sky" else 0:, :, 0] = (int(M[n] * 2.6) - int(M[n - 1] * 2.6)) / W
    return out
def grow(a, r):
    c = np.pad(a.astype(np.int32), ((r + 1, r), (r + 1, r))).cumsum(0).cumsum(1); k = 2 * r + 1; return (c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]) > 0
ok = True
for scene in scenes:
    file = []
    if led: f = tempfile.NamedTemporaryFile(suffix=".vec", delete=False); f.write(vectors(scene).tobytes()); f.close(); file = [f.name]
    run = [subprocess.Popen([build + "/hud_test", str(W), str(H), root, preset, on, kind, ",".join(map(str, AT)), *file], stdin=subprocess.PIPE, stdout=subprocess.PIPE) for on in "01"]
    got = [b"", b""]
    def take(i): got[i] = run[i].stdout.read()
    readers = [threading.Thread(target=take, args=(i,)) for i in (0, 1)]; [t.start() for t in readers]
    kept = {}
    for n, w in enumerate(world(scene)):
        o, lab = hud(n); a = o[..., 3:] / 255
        f = np.full((H, W, 4), 255, np.uint8); f[..., :3] = np.round(w * (1 - a) + o[..., :3] * a)
        if n in AT: kept[n] = (f[..., :3].astype(np.int16), lab)
        for r in run: r.stdin.write(f.tobytes())
    for r in run: r.stdin.close()
    [t.join() for t in readers]
    bad = any(r.wait() for r in run); [os.unlink(f) for f in file]
    if bad: sys.exit("hud_test failed")
    print(scene.split("/")[-1], kind)
    for i, n in enumerate(AT):
        x, lab = kept[n]; off, on = (np.frombuffer(g, np.uint8).reshape(len(AT), H, W, 4)[i, ..., :3].astype(np.int16) for g in got)
        was, now = np.abs(off - x).sum(-1), np.abs(on - x).sum(-1); far = ~grow(lab > 0, 24)
        back = lambda m: 100 * (1 - now[m].sum() / max(was[m].sum(), 1))   # % of NR's change taken back
        part = lambda m: 100 * float(((was >= 6) & (now <= was // 3) & m).sum()) / max(int(((was >= 6) & m).sum()), 1)   # % of the pixels it changed that lost it
        v = [back(lab == k) for k in (1, 2, 3, 4, 5)]
        print(f"  frame {n:3}: text and bars {v[0]:5.1f}  text on glass {v[1]:5.1f}  glass {v[2]:5.1f}  map {v[3]:5.1f}  number {v[4]:5.1f} | beside it {part(~far & (lab == 0)):5.1f}  world {part(far):6.3f}", flush=True)
        if n == AT[-1]: ok &= v[0] > 85 and part(far) < 1
        if led and n == AT[0]: ok &= back((lab == 1) & (np.arange(H)[:, None] < 200)) > 85   # the lettering at once; a flat bar is learned as ever
        if led and n == AT[-1]: ok &= v[3] > 90
        if save:
            gone = np.clip((was - now) * 6, 0, 255)[..., None] / 255
            Image.fromarray((on * (1 - gone * .7) + np.array([255, 0, 255]) * gone * .7).astype(np.uint8)).save(f"{save}/{scene.split('/')[-1]}_{kind}_{n}.jpg")
if gate and not ok: sys.exit("FAIL")
