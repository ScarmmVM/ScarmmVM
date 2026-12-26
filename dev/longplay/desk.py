"""RISC OS desktop moves for the start of the longplay: from the freshly booted desktop,
open HostFS on the icon bar and double-click !Monkey, with natural pointer movement.

Positions are in the 640 x 480 desktop of the A3020 VGA setup (mode 27). After a reset the
pointer sits at the centre, and relative motion moves it exactly (no acceleration in
RISC OS 3.10), so its position is tracked rather than looked for.
"""
import math, os, random, struct, time, zlib

PX_PER_MICKEY = 1.5                # desktop pixels per mickey, both ways (measured)
HOSTFS = (32, 446)                 # icon bar
MONKEY = (46, 44)                  # !Monkey, the only item in the HostFS root window (top left)
SHOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'desk.png')

def _png(path):
    d = open(path, 'rb').read(); i = 8; idat = b''
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i + 8]); c = d[i + 8:i + 8 + n]
        if t == b'IHDR': w, h, bd, ct = struct.unpack('>IIBB', c[:10])
        if t == b'IDAT': idat += c
        i += 12 + n
    raw = zlib.decompress(idat); bpp = 4 if ct == 6 else 3; stride = w * bpp
    rows, prev, p = [], bytearray(stride), 0
    for y in range(h):
        f = raw[p]; line = bytearray(raw[p + 1:p + 1 + stride]); p += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0; b = prev[x]; c = prev[x - bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + b) & 255
            elif f == 3: line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pp = a + b - c; pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line)); prev = line
    return w, h, bpp, rows

class Desk:
    def __init__(self, arc, seed=3020):
        self.a = arc
        self.rng = random.Random(seed)
        self.pos = (320, 240)             # where a reset leaves the pointer

    def look(self):
        self.a.shot(SHOT)
        return _png(SHOT)

    def wait_desktop(self, timeout=120):
        """Until the icon bar is up and the pointer shows."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            w, h, bpp, rows = self.look()
            bar = rows[440][300 * bpp:300 * bpp + 3] if h > 440 else b'\0\0\0'
            if min(bar) > 180:
                return
            time.sleep(1.0)
        raise RuntimeError('no desktop')

    def glide(self, x, y):
        """Move the pointer to (x, y) along a slightly curved, eased path."""
        sx, sy = self.pos
        dist = math.hypot(x - sx, y - sy)
        if dist < 2:
            return
        T = min(1.0, 0.25 + dist / 900) * self.rng.uniform(0.85, 1.15)
        bend = self.rng.uniform(-0.12, 0.12) * dist          # a hand's arc
        nx, ny = -(y - sy) / dist, (x - sx) / dist
        def at(u):
            e = u * u * (3 - 2 * u)                           # ease in and out
            b = 4 * u * (1 - u) * bend
            return sx + (x - sx) * e + nx * b, sy + (y - sy) * e + ny * b
        sent = [0, 0]                                         # whole mickeys sent so far
        t0 = time.monotonic()
        while True:
            u = min(1.0, (time.monotonic() - t0) / T)
            px, py = at(u)
            want = (round((px - sx) / PX_PER_MICKEY), round((py - sy) / PX_PER_MICKEY))
            dx, dy = want[0] - sent[0], want[1] - sent[1]
            if dx or dy:
                self.a.cmd(f'mousemove {dx} {dy}')
                sent = list(want)
            if u >= 1:
                break
            time.sleep(0.02)
        self.pos = (sx + sent[0] * PX_PER_MICKEY, sy + sent[1] * PX_PER_MICKEY)
        time.sleep(0.15)

    def click(self, double=False):
        self.a.cmd('click select')
        if double:
            time.sleep(self.rng.uniform(0.05, 0.12))
            self.a.cmd('click select')

    def boot(self, tries=3):
        """Reset the machine and wait for the desktop (resetting again if a boot hangs)."""
        for attempt in range(tries):
            self.a.cmd('reset')
            self.pos = (320, 240)
            time.sleep(4)                     # the old desktop is still on screen just after a reset
            try:
                self.wait_desktop(timeout=60)
                time.sleep(1.5)               # let the desktop finish starting
                return
            except RuntimeError:
                pass
        raise RuntimeError('the machine did not boot to the desktop')

    def launch(self):
        """Booted desktop -> HostFS window -> double-click !Monkey; returns when the game runs."""
        self.wait_desktop()
        time.sleep(self.rng.uniform(1.5, 2.5))
        self.glide(HOSTFS[0] + self.rng.uniform(-4, 4), HOSTFS[1] + self.rng.uniform(-3, 3))
        time.sleep(self.rng.uniform(0.2, 0.4))
        self.click()
        time.sleep(self.rng.uniform(1.0, 1.6))
        self.glide(MONKEY[0] + self.rng.uniform(-3, 3), MONKEY[1] + self.rng.uniform(-3, 3))
        time.sleep(self.rng.uniform(0.3, 0.6))
        self.click(double=True)
        return self.a.wait_game(timeout=90)
