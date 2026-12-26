"""Play the longplay steps in real time in Arculator (the take that gets recorded).

  python3 live.py STEPS [--boot] [--from N] [--to M]
      --boot     reset the emulated machine first, then launch the game from the desktop
      --record F with --boot: record the emulated screen and sound to F (arcctl record)
      --stop-record   stop the recording after the last step
      --from N   start at step N (the game is already where step N expects it)
      --to M     stop after step M
  python3 live.py STEPS --exec "statement"     one extra statement now (logged, not added to STEPS)

The game state lives in the emulator, so a failed step can be fixed and the run continued
with --from. What the driver remembers between steps (retorts learned, lines heard) is
kept in live.state. Every step run, with wall time and game frame, goes to live.log next
to STEPS.
"""
import importlib, json, os, sys, time, traceback
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import arc, desk, driver

args = sys.argv[1:]
STEPS = args.pop(0)
opt = lambda name, default=None: args[args.index(name) + 1] if name in args else default
BASE = os.path.dirname(os.path.abspath(STEPS))
LOG = open(os.path.join(BASE, 'live.log'), 'a', buffering=1)
STATE = os.path.join(BASE, 'live.state')
T0 = time.monotonic()

def log(*a):
    try: f = p.s.frame
    except Exception: f = '-'
    line = ' '.join(str(x) for x in a)
    LOG.write(f'{time.strftime("%H:%M:%S")} [{f}] {line}\n')

def save_state():
    json.dump({'known_retorts': sorted(getattr(p, 'known_retorts', ())),
               'fight_lines': sorted(getattr(p, 'fight_lines', ())),
               'heard': p.heard}, open(STATE, 'w'))

def load_state():
    if os.path.exists(STATE):
        d = json.load(open(STATE))
        p.known_retorts = set(d.get('known_retorts', ()))
        p.fight_lines = set(d.get('fight_lines', ()))
        p.heard = d.get('heard', '')

a = arc.Arc()
if '--boot' in args:
    log('=== boot')
    if os.path.exists(STATE): os.unlink(STATE)
    d = desk.Desk(a)
    if opt('--record'):                       # the video starts with the machine booting
        try: a.cmd('record stop')
        except RuntimeError: pass
        a.cmd(f'record start {opt("--record")}')
        log(f'recording to {opt("--record")}')
    d.boot()
    d.launch()
    log('game started')
p = driver.Player(a, log=log)
if '--boot' not in args:
    load_state()
else:                                          # out of the way for the intro: bottom right
    time.sleep(1.0)
    p.move_to(306 + p.rng.uniform(-3, 3), 188 + p.rng.uniform(-3, 3))
    p.moved()
import moves
env = {'p': p, 'driver': driver, 'moves': moves, **{k: getattr(moves, k) for k in dir(moves) if not k.startswith('_')}}

if '--exec' in args:
    stmt = opt('--exec')
    log(f'exec: {stmt}')
    try:
        code = compile(stmt, '<exec>', 'eval')
    except SyntaxError:
        exec(stmt, env)
    else:
        r = eval(code, env)
        if r is not None: print(r)
    save_state()
    print('state:', p.s.summary())
    sys.exit(0)

lines = open(STEPS).read().split('\n')
first, last = int(opt('--from', 1)), int(opt('--to', len(lines)))
for n in range(first, last + 1):
    line = lines[n - 1].strip()
    if not line or line.startswith('#'):
        continue
    log(f'step {n}: {line}')
    t = time.monotonic()
    try:
        exec(line, env)
    except Exception:
        log(f'FAILED at step {n}: {line}')
        log(traceback.format_exc(limit=3))
        save_state()
        print(f'FAILED at step {n}: {line}')
        print(traceback.format_exc(limit=3))
        print('state:', p.s.summary())
        sys.exit(1)
    save_state()
    log(f'  done in {time.monotonic() - t:.1f}s (run {(time.monotonic() - T0) / 60:.1f} min)')
print(f'finished steps {first}-{last} in {(time.monotonic() - T0) / 60:.1f} min; state: {p.s.summary()}')
if '--stop-record' in args:                    # the end of the take: keep a few seconds, then stop
    time.sleep(5)
    log('stopping the recording')
    a.cmd('record stop')
    log('recording stopped')
