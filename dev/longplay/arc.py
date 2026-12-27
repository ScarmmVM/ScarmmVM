"""Real-time backend: drives ScarmmVM running in the patched Arculator.

The game's state comes from the watch (watch.py: with ScarmmVM$Watch set, the patched
Arculator snapshots it once a frame at no cost to the emulated machine), or else from the
probe block (ScarmmVM$Probe: the game fills it each frame, which costs the A3020 time),
read with the control socket's peek command. SCARM_SOURCE=watch|probe|auto (auto: the
watch when the game provides it). The pointer is moved with
relative mouse motion (as a real mouse would), closed-loop on the game's own idea of
where it is.

  Arc(probe_addr)    probe_addr: address of 'probe' in build/scarmmvm.elf (nm)
"""
import os, socket, subprocess, time
from probe import State, SIZE
import watch

HERE = os.path.dirname(os.path.abspath(__file__))
SOCK = os.environ.get('ARCULATOR_SOCK') or os.path.join(HERE, '..', '..', '..', 'emu', 'arculator', 'arculator.sock')
ELF = os.path.join(HERE, '..', '..', 'build', 'scarmmvm.elf')

# Game pixels per mickey in the VGA 4:3 screen (measured): 1.5 across, 0.625 down.
PX_PER_MICKEY = (1.5, 0.625)
BUTTONS = {1: 'select', 2: 'adjust', 4: 'menu'}
# ScummVM key codes the driver uses -> Arculator key names
COMPARE = os.environ.get('SCARM_COMPARE')    # file: log where the watch and the probe differ
KEYS = {27: 'Escape', 13: 'Return', 8: 'Backspace', 32: 'Space',
        **{315 + i: f'F{i + 1}' for i in range(10)}}

def symbol(name):
    nm = subprocess.run(['nm', ELF], capture_output=True, text=True).stdout   # macOS nm reads ELF
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    raise RuntimeError(f'{name} symbol not found in ' + ELF)

def probe_address():
    return symbol('probe')

class Arc:
    realtime = True

    def __init__(self, addr=None, log=None):
        self.addr = addr if addr is not None else probe_address()
        self.sock = socket.socket(socket.AF_UNIX); self.sock.connect(SOCK)
        self.f = self.sock.makefile('rw')
        self.log = log or (lambda *a: None)
        self.state = None
        self.x, self.y, self.b = 160, 100, 0     # where the driver wants the pointer
        self.rem = [0.0, 0.0]                    # fractions of a mickey not yet sent
        self.last_seq = None
        self.moved_at = 0.0                      # when motion was last sent
        self.source = os.environ.get('SCARM_SOURCE', 'auto')
        self.watch_addr = symbol('watch_desc')
        self.w = None

    # ------------------------------------------------------------ socket
    def cmd(self, line):
        self.f.write(line + '\n'); self.f.flush()
        r = self.f.readline().strip()
        if r.startswith('err'):
            raise RuntimeError(f'arcctl {line.split()[0]}: {r}')
        return r[3:] if r.startswith('ok ') else ''

    def read(self):
        """The game's state as it is now (None while the game isn't running with either on)."""
        if self.source in ('watch', 'auto'):
            s = self.read_watch()
            if s or self.source == 'watch':
                return s
        return self.read_probe()

    def read_watch(self):
        try:
            if self.w is None:
                seq, _ = watch.Watch.peek_seq(self)
                if not seq:
                    return None
                self.w = watch.Watch(self, self.watch_addr)
            return self.w.read()
        except RuntimeError:
            self.w = None
            return None

    def compare(self, s):
        """Check the watch against the probe of the same frame (both on: SCARM_COMPARE=file)."""
        p = self.read_probe()
        if not p or p.frame != s.frame:
            return
        diffs = []
        for k in ('room', 'camera_x', 'screen_top', 'screen_height', 'room_width', 'room_height',
                  'mouse_x', 'mouse_y', 'buttons', 'userput', 'cursor_state', 'cutscene_sp',
                  'sentence_num', 'talk_delay', 'have_msg', 'talk_actor', 'under_mouse',
                  'vars', 'msg', 'sentence', 'inv'):
            if getattr(p, k) != getattr(s, k):
                diffs.append(f'{k}: probe {getattr(p, k)!r:.120} watch {getattr(s, k)!r:.120}')
        for name, a, b in (('actor', p.actors, s.actors), ('verb', p.verbs, s.verbs), ('obj', p.objs, s.objs)):
            if len(a) != len(b):
                diffs.append(f'{name} count: probe {len(a)} watch {len(b)}')
            for x, y in zip(a, b):
                if vars(x) != vars(y):
                    diffs.append(f'{name}: probe {x!r} watch {y!r}')
        with open(COMPARE, 'a') as f:
            f.write(f'f{s.frame} r{s.room} ' + ('ok' if not diffs else 'DIFF\n  ' + '\n  '.join(diffs)) + '\n')

    def read_probe(self):
        try:
            b = bytes.fromhex(self.cmd(f'peek {self.addr:x} {SIZE}'))
        except RuntimeError:
            return None
        if b[:8] != b'SCMMPRB1':
            return None
        return State(b)

    # ------------------------------------------------------------ time
    def frame(self, key=0, timeout=5.0):
        """Wait for the game's next frame (as the lockstep backend runs one)."""
        if key:
            self.key(key)
        end = time.monotonic() + timeout
        while True:
            s = self.read()
            if s and s.seq != self.last_seq:
                self.last_seq = s.seq
                self.state = s
                if COMPARE and self.w:
                    self.compare(s)
                self._correct()
                return s
            if time.monotonic() > end:
                if s:
                    self.state = s
                    return s
                raise RuntimeError('no probe: is the game running with ScarmmVM$Probe set?')
            time.sleep(0.01)

    def wait_game(self, timeout=600):
        """Until the game is up (probe present)."""
        end = time.monotonic() + timeout
        first = self.read()                  # a reset keeps RAM: this may be an old run's block
        stale = first.seq if first else None
        while time.monotonic() < end:
            s = self.read()
            if s and s.seq != stale:
                self.state, self.last_seq = s, s.seq
                return s
            time.sleep(0.3)
        raise RuntimeError('the game did not start')

    # ------------------------------------------------------------ mouse
    def _move(self, dx, dy):
        """Move the pointer by (dx, dy) game pixels."""
        mx = dx / PX_PER_MICKEY[0] + self.rem[0]
        my = dy / PX_PER_MICKEY[1] + self.rem[1]
        ix, iy = int(round(mx)), int(round(my))
        self.rem = [mx - ix, my - iy]
        if ix or iy:
            self.cmd(f'mousemove {ix} {iy}')
            self.moved_at = time.monotonic()

    def _error(self):
        s = self.state
        return self.x - s.mouse_x, self.y - s.mouse_y

    def _correct(self, settle=0.3, tol=2):
        """Nudge the pointer onto the target if the game sees it elsewhere, once motion
        already sent has had time to arrive (the game reads the mouse once a frame)."""
        ex, ey = self._error()
        if (abs(ex) >= tol or abs(ey) >= tol) and time.monotonic() - self.moved_at >= settle:
            self.rem = [0.0, 0.0]
            self._move(ex, ey)

    def set_mouse(self, x, y):
        self._move(x - self.x, y - self.y)
        self.x, self.y = x, y

    def glide(self, path, T):
        """Move along path(u), u from 0 to 1, over T seconds (sent about 50 times a second)."""
        start = time.monotonic()
        while True:
            u = min(1.0, (time.monotonic() - start) / max(T, 0.01))
            x, y = path(u)
            self._move(x - self.x, y - self.y)
            self.x, self.y = x, y
            if u >= 1.0:
                break
            time.sleep(0.02)
        self.frame()

    def click(self, button, hold):
        name = BUTTONS[button]
        end = time.monotonic() + 1.5                   # the game must see the pointer on target
        while time.monotonic() < end:
            self.frame()
            ex, ey = self._error()
            if abs(ex) <= 1 and abs(ey) <= 1:
                break
            self._correct(settle=0.15, tol=1)
        self.cmd(f'button {name} down')                # (arcctl holds about 80 ms)
        time.sleep(max(0.0, hold - 0.08))
        self.cmd(f'button {name} up')
        self.frame()

    def key(self, code):
        if code in KEYS:
            self.cmd(f'key {KEYS[code]}')
        elif 32 < code < 127:
            self.cmd(f'type {chr(code)}')
        else:
            raise ValueError(f'no key for code {code}')

    # ------------------------------------------------------------ misc
    def shot(self, path):
        self.cmd(f'screenshot {path}')

    def dump(self): pass
    def trace(self, on): pass
    def save(self, n): raise RuntimeError('no save slots in the real-time backend')
    def load(self, n): raise RuntimeError('no save slots in the real-time backend')

    def close(self):
        try: self.sock.close()
        except Exception: pass
