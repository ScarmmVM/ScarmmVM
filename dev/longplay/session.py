"""Interactive longplay session on the Mac build.

  python3 session.py DATADIR STEPS      start the server (replays STEPS first)
  python3 play.py "p.do('Pick up', 'fish')"    run a step (recorded in STEPS if it succeeds)
  python3 play.py "?p.s.summary()"            inspect without recording (must not advance time)
  python3 play.py "!undo 2"                    drop the last 2 steps and replay
  python3 play.py "!shot"                      screenshot to shot.png

Steps are Python statements run with p = driver.Player and the helpers in moves.py.
The engine is deterministic, so replaying STEPS from boot reproduces the game exactly.
"""
import io, os, socket, sys, traceback, contextlib, importlib
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import driver, mac

DATADIR, STEPS = sys.argv[1], sys.argv[2]
SOCK = os.path.join(HERE, 'session.sock')
SHOT = os.path.join(HERE, 'shot.png')
out = io.StringIO()

def log(*a):
    try: f = p.s.frame
    except Exception: f = '-'
    print(f'[{f}]', *a, file=out)

def start():
    global m, p, env
    try: m.close()
    except Exception: pass
    import probe; importlib.reload(probe); importlib.reload(driver); importlib.reload(mac)
    rec = os.path.join(HERE, 'recordings')        # keep only the newest run (each is ~0.5 GB)
    if os.path.isdir(rec):
        for f in os.listdir(rec):
            if f.endswith('.rec'): os.unlink(os.path.join(rec, f))
    m = mac.Mac(DATADIR, record=os.path.join(HERE, 'recordings'))
    p = driver.Player(m, log=log)
    import moves; importlib.reload(moves)
    env = {'p': p, 'driver': driver, 'moves': moves, **{k: getattr(moves, k) for k in dir(moves) if not k.startswith('_')}}
    env['p'] = p
    if os.path.exists(STEPS):
        timing = open(os.path.join(os.path.dirname(STEPS), 'timing.txt'), 'w')
        for n, line in enumerate(open(STEPS), 1):
            if line.strip() and not line.startswith('#'):
                timing.write(f'{n}\t{p.s.frame}\t{p.s.room}\t{line.strip()}\n'); timing.flush()
                try:
                    exec(line, env)
                except Exception:
                    log(f'REPLAY FAILED at step {n}: {line.strip()}')
                    log(traceback.format_exc(limit=2))
                    break
        timing.close()
        open(os.path.join(os.path.dirname(STEPS), 'replay.log'), 'w').write(out.getvalue())

def steps():
    return [l for l in open(STEPS)] if os.path.exists(STEPS) else []

start()
try: os.unlink(SOCK)
except FileNotFoundError: pass
srv = socket.socket(socket.AF_UNIX); srv.bind(SOCK); srv.listen(1)
print(''.join(l for l in out.getvalue().splitlines(True) if 'REPLAY' in l or 'Error' in l or 'Stuck' in l or '  File' in l), end='')
print('session ready:', p.s.summary(), flush=True)
while True:
    c, _ = srv.accept()
    cmd = c.makefile().readline().rstrip('\n')
    out.seek(0); out.truncate()
    try:
        if cmd.startswith('?'):
            r = eval(cmd[1:], env); log(r if not isinstance(r, list) else '\n'.join(map(str, r)))
        elif cmd.startswith('!undo'):
            n = int(cmd.split()[1]) if len(cmd.split()) > 1 else 1
            st = steps(); open(STEPS, 'w').writelines(st[:len(st) - n]); start(); log('undone', n)
        elif cmd == '!replay':
            start(); log('replayed')
        elif cmd == '!shot':
            m.shot(SHOT); log(SHOT)
        else:
            try:
                exec(cmd, env)
                with open(STEPS, 'a') as f: f.write(cmd + '\n')
            except Exception:
                log(traceback.format_exc(limit=3))
                log('FAILED: not recorded; replaying to restore the state')
                keep = out.getvalue(); start()
                out.seek(0); out.truncate(); out.write(keep)     # the error, not the replay log
        log('state:', p.s.summary())
    except Exception:
        log(traceback.format_exc(limit=3))
    c.sendall(out.getvalue().encode()); c.close()
