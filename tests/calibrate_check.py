"""calibrate_check.py <frames> back|new: what calibrate.sh recorded, HDR10 codes."""
import glob, sys
import numpy as np
W, H = 1280, 800
def code(n): p = (n / 10000) ** (2610 / 16384); return round(1023 * ((3424 / 4096 + 2413 / 128 * p) / (1 + 2392 / 128 * p)) ** (2523 / 32))
F = []
for f in sorted(glob.glob(sys.argv[1] + '/*_64.raw')): v = np.fromfile(f, np.uint32).reshape(H, W); F.append(np.stack([v & 1023, v >> 10 & 1023, v >> 20 & 1023], -1))
kind, first, wrong = [], F[0], 0
def flat(a, n): return n is not None and (a == code(n)).all()
for a in F:
    box, around, page, grey = a[180:380, 520:760], a[:120], a[780:, :300], a[:600, 660:]
    n = next((n for n in range(300, 2001, 10) if flat(box, n)), None)
    if n and flat(around, 0) and flat(a[420:600], 0): kind.append(('peak', n)); continue
    n = next((n for n in (203, 208) if flat(page, n)), None)
    if n and flat(grey, .18 * n): kind.append(('white', n)); continue
    # the game's own picture: everywhere but where the menu or the panel can be
    same = (a[:, :600][:560] == first[:, :600][:560]).all(); kind.append(('game', None)); wrong += not same
runs = [k for i, k in enumerate(kind) if not i or kind[i - 1] != k]; print(*(k if n is None else f'{k} {n}' for k, n in runs), sep=', '); print(f'{len(F)} frames, the game\'s picture other than before on {wrong}')
back = [('game', None), ('peak', 600), ('peak', 610), ('peak', 620), ('white', 203), ('white', 208), ('white', 203), ('peak', 620), ('peak', 610), ('peak', 600), ('white', 203), ('game', None)]
new = [('game', None), ('peak', 600), ('peak', 610), ('white', 203), ('white', 208), ('game', None)]   # and the game's picture brighter from Done on, not before
if sys.argv[2] == 'back': sys.exit(not (runs == back and not wrong))
sys.exit(not (runs == new and wrong == len(kind) - 1 - max(i for i, k in enumerate(kind) if k[0] != 'game')))
