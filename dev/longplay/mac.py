"""Lockstep backend: drives build/scarmmvm-mac (SCARM_CONTROL=1) one frame at a time."""
import os, subprocess
from probe import State, SIZE

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.join(HERE, '..', '..', 'build', 'scarmmvm-mac')

class Mac:
    realtime = False
    def __init__(self, datadir, boot=None, record=None, env=None):
        e = dict(os.environ, SCARM_CONTROL='1')
        if record: e['SCARM_RECORD'] = record
        if env: e.update(env)
        args = [ENGINE, datadir] + ([str(boot)] if boot else [])
        log = os.path.join(HERE, 'mac.log')
        if os.path.exists(log): os.replace(log, log + '.1')     # keep the previous run's log
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(os.path.join(HERE, 'mac.log'), 'w'), env=e)
        self.x, self.y, self.b = 160, 100, 0
        self.state = None
        self.t = 0.0
        self._read()                      # the probe of the first poll
    def frame(self, key=0):
        self.p.stdin.write(f'f {int(self.x)} {int(self.y)} {self.b} {key}\n'.encode()); self.p.stdin.flush()
        self._read()
        self.t += max(1, self.state.vars[19] if False else 6) / 60
        return self.state
    def _read(self):
        b = self.p.stdout.read(SIZE)
        if len(b) < SIZE: raise EOFError('engine exited')
        self.state = State(b)
    def set_mouse(self, x, y):
        self.x, self.y = x, y
    def glide(self, path, T):
        """Move along path(u), u from 0 to 1, over T seconds (sampled once per frame)."""
        n = max(1, round(T * 10))
        for i in range(1, n + 1):
            self.x, self.y = path(i / n)
            self.frame()
    def click(self, button, hold):
        self.b = button; self.frame(); self.b = 0; self.frame()
    def key(self, code):
        self.frame(code)
    def shot(self, path):
        import os, time
        try: os.unlink(path)
        except FileNotFoundError: pass
        self.p.stdin.write(f'shot {path}\n'.encode()); self.p.stdin.flush()
        for _ in range(200):
            if os.path.exists(path) and os.path.getsize(path) > 100: break
            time.sleep(0.01)
        time.sleep(0.05)
    def dump(self):
        """Engine state (scripts, objects, boxes) to mac.log."""
        import time
        self.p.stdin.write(b'dump\n'); self.p.stdin.flush(); time.sleep(0.2)
    def trace(self, on):
        self.p.stdin.write(f'trace {int(on)}\n'.encode()); self.p.stdin.flush()
    def save(self, n): self.p.stdin.write(f'save {n}\n'.encode()); self.p.stdin.flush()
    def load(self, n): self.p.stdin.write(f'load {n}\n'.encode()); self.p.stdin.flush()
    def close(self):
        try: self.p.stdin.write(b'q\n'); self.p.stdin.flush()
        except Exception: pass
        self.p.wait()
