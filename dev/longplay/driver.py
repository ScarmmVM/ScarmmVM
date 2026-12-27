"""Longplay driver: plays Monkey Island through a backend (mac.Mac lockstep, or arc.Arc in
real time inside Arculator), using the engine's probe block to see the game.

Targets are given by name ("door"), by object id (323), as "inv:name" for an inventory item,
or "actor:name" / an Actor number via ("actor", n).
"""
import math, random, re, sys, time

STD_VERBS = {1: 'Open', 2: 'Close', 6: 'Push', 7: 'Pull', 10: 'Walk to', 11: 'Pick up',
             13: 'Talk to', 3: 'Give', 8: 'Use', 9: 'Look at', 4: 'Turn on', 5: 'Turn off'}
INV_SLOTS = range(101, 107)
VERB_NAMES = {v.lower() for v in STD_VERBS.values()}
# walking onto these would leave the room
EXIT_WORDS = ('door', 'path', 'archway', 'jungle', 'cave', 'exit', 'street', 'trail', 'hole', 'dock',
              'stairs', 'ladder', 'hatch', 'village', 'beach', 'doorway', 'alley', 'tunnel', 'passage',
              'clearing', 'forest', 'outside', 'town', 'rowboat', 'boat', 'monkey head')
ARROW_UP, ARROW_DOWN = 107, 108
DLG_UP, DLG_DOWN = 109, 110            # dialogue list scroll arrows


class Stuck(Exception):
    pass


class Alarm(Exception):
    """Raised from a wait when Player.alarm() says something needs doing now."""


def clean(name):
    return name.replace('@', '').strip()


PREPOSITIONS = ('to', 'at', 'up', 'on', 'off', 'use', 'give', 'open', 'close', 'push', 'pull', 'with')


def move_time(d):
    """Seconds for a hand to move the pointer d game pixels (Fitts-like: quick over long
    distances, never instant for short ones)."""
    return 0.18 + 0.10 * math.log2(1 + d / 10)


class Player:
    def __init__(self, backend, seed=1990, log=print):
        self.b = backend
        self.rng = random.Random(seed)
        self.log = log
        self.s = backend.frame()
        self.heard = ''
        self.alarm = None             # alarm(state) -> True interrupts waits (raises Alarm)
        self.hurry = False            # in a hurry: quick moves, no pauses
        self.anchor = None          # idle drift: where the pointer was left
        self.drift = None           # (from, to, frames left, total) of the current drift
        self.still = 0              # frames to stay perfectly still

    # ------------------------------------------------------------ time and input primitives
    def tick(self):
        """Advance to the next engine frame (or wait for it, in real time)."""
        self.s = self.b.frame()
        s = self.s
        if s.msg.strip() and s.talk_actor != s.vars[1]:
            n = ''.join(c for c in s.msg.lower() if c.isalnum())
            if n and n[:25] != getattr(self, 'said_norm', '')[:25]:
                self.heard = s.msg                 # the last thing someone else said
        return self.s

    def idle_tick(self):
        """A frame of waiting: a resting hand is not perfectly still. Mostly the pointer stays
        put; now and then it creeps a pixel or two from where it was left, and back."""
        if self.alarm and self.alarm(self.s):
            raise Alarm()
        if self.anchor is None:
            self.anchor = (self.b.x, self.b.y)
        if self.drift:
            (fx, fy), (tx, ty), left, total = self.drift
            u = 1 - (left - 1) / total
            self.b.set_mouse(fx + (tx - fx) * u, fy + (ty - fy) * u)
            self.drift = ((fx, fy), (tx, ty), left - 1, total) if left > 1 else None
            if not self.drift:
                self.still = self.rng.randint(10, 60)
        elif self.still > 0:
            self.still -= 1
        else:
            ax, ay = self.anchor
            far = self.rng.random() < 0.08            # now and then the hand shifts a little further
            if far:
                r = self.rng.uniform(6, 20)
                n = self.rng.randint(4, 10)
            else:                                     # mostly a pixel or two around where it was left
                r = self.rng.choice((0.5, 1, 1, 1.5, 2, 3))
                n = self.rng.randint(5, 20)
            ang = self.rng.uniform(0, 2 * math.pi)
            to = (max(0, min(319, ax + r * math.cos(ang))), max(0, min(199, ay + r * math.sin(ang))))
            if far:
                self.anchor = to                      # and rests in the new place
            self.drift = ((self.b.x, self.b.y), to, n, n)
        return self.tick()

    def moved(self):
        """The pointer was moved on purpose: drift around the new place."""
        self.anchor = (self.b.x, self.b.y)
        self.drift = None
        self.still = self.rng.randint(5, 30)

    def wait(self, seconds):
        if self.b.realtime:
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                self.idle_tick()
        else:
            for _ in range(max(1, round(seconds * 10))):
                self.idle_tick()

    def wait_until(self, cond, timeout=120, what='condition'):
        """Wait until cond(state) holds; timeout in game seconds (frames / 10)."""
        frames = 0
        start = time.monotonic()
        while not cond(self.s):
            self.idle_tick()
            frames += 1
            elapsed = (time.monotonic() - start) if self.b.realtime else frames / 10
            if elapsed > timeout:
                raise Stuck(f'timeout waiting for {what}: {self.s.summary()}')
        return self.s

    MAP_ROOMS = {85, 2, 3, 4, 5, 6}         # overhead maps: place labels are messages

    def ready(self, s):
        e = s.ego
        if s.room in self.MAP_ROOMS:
            return s.userput > 0 and s.cursor_state > 0 and s.cutscene_sp == 0 and not e.moving
        return (s.userput > 0 and s.cursor_state > 0 and s.cutscene_sp == 0 and s.sentence_num == 0
                and not e.moving and not (s.have_msg and s.talk_actor in (s.vars[1], 255)
                                          and not (s.talk_actor == 255 and not s.msg.strip())))

    def wait_ready(self, timeout=300, settle=6):
        """Wait until the player has control, nothing is said and Guybrush stands still,
        for `settle` frames in a row."""
        n = 0
        frames = 0
        while n < settle:
            self.idle_tick()
            frames += 1
            n = n + 1 if self.ready(self.s) else 0
            if frames > timeout * 10:
                raise Stuck(f'timeout waiting for control: {self.s.summary()}')

    def move_to(self, x, y):
        """Move the pointer to screen pixel (x, y) along a natural path."""
        x = max(0, min(319, x)); y = max(0, min(199, y))
        x0, y0 = self.b.x, self.b.y
        d = math.hypot(x - x0, y - y0)
        if d < 1:
            return
        T = move_time(d) * self.rng.uniform(0.85, 1.2)
        if self.hurry:
            T *= 0.45
        # curved path: quadratic Bezier with the control point off to one side
        mx, my = (x0 + x) / 2, (y0 + y) / 2
        nx, ny = -(y - y0) / d, (x - x0) / d
        bend = self.rng.uniform(-0.18, 0.18) * d
        cx, cy = mx + nx * bend, my + ny * bend
        overshoot = d > 80 and self.rng.random() < 0.3 and not self.hurry
        ox, oy = (x + (x - x0) / d * self.rng.uniform(2, 5), y + (y - y0) / d * self.rng.uniform(1, 3)) if overshoot else (x, y)

        def path(u):
            s = 10 * u ** 3 - 15 * u ** 4 + 6 * u ** 5
            px = (1 - s) ** 2 * x0 + 2 * (1 - s) * s * cx + s * s * ox
            py = (1 - s) ** 2 * y0 + 2 * (1 - s) * s * cy + s * s * oy
            return px, py
        self.b.glide(path, T)
        if overshoot:
            self.b.glide(lambda u: (ox + (x - ox) * u, oy + (y - oy) * u), self.rng.uniform(0.12, 0.2))
        self.b.set_mouse(x, y)
        self.moved()

    def click(self, button=1):
        self.b.click(button, self.rng.uniform(0.07, 0.14))

    def pause(self, lo=0.2, hi=0.7):
        if not self.hurry:
            self.wait(self.rng.uniform(lo, hi))

    def key(self, code):
        self.b.key(code)

    # ------------------------------------------------------------ the screen
    def visible_verbs(self):
        return [v for v in self.s.verbs if v.mode == 1 and v.x2 > v.x]

    def verb_rect(self, name_or_id):
        for v in self.visible_verbs():
            if v.id == name_or_id or (isinstance(name_or_id, str) and clean(v.name).lower() == name_or_id.lower()):
                return v
        return None

    def screen_of_room(self, rx, ry):
        return rx - (self.s.camera_x - 160), ry + self.s.screen_top

    def find_obj(self, spec):
        s = self.s
        if isinstance(spec, int):
            return next((o for o in s.objs if o.id == spec), None)
        name = spec.lower()
        cands = [o for o in s.objs if clean(o.name).lower() == name]
        if not cands:
            cands = [o for o in s.objs if name in clean(o.name).lower()]
        return cands[0] if cands else None

    def find_actor(self, spec):
        if isinstance(spec, tuple):
            return self.s.actors[spec[1]]
        name = spec.lower()
        for a in self.s.actors:
            if a.room == self.s.room and a.visible and name in clean(a.name).lower():
                return a
        return None

    def target_points(self, spec):
        """Candidate screen points for a target, best first, and the name the sentence line
        should show for it."""
        s = self.s
        if isinstance(spec, str) and spec.startswith('inv:'):
            want = spec[4:].lower()
            for v in s.verbs:
                if v.id in INV_SLOTS and self.inv_match(want, v.name) and v.x2 > v.x:
                    return [((v.x + v.x2) / 2 if v.x2 - v.x < 40 else v.x + 12, (v.y + v.y2) / 2)], clean(v.name).split('|')[0]
            return [], spec[4:].split('|')[0]
        if isinstance(spec, str) and spec.startswith('actor:') or isinstance(spec, tuple):
            a = self.find_actor(spec[6:] if isinstance(spec, str) else spec)
            if not a:
                return [], str(spec)
            sx, sy = self.screen_of_room(a.x, a.y - a.elevation)
            return [(sx, sy - 30), (sx, sy - 20), (sx, sy - 40), (sx - 4, sy - 25)], clean(a.name)
        o = self.find_obj(spec)
        if not o:
            return [], str(spec)
        pts = []
        for fy in (0.5, 0.3, 0.7, 0.15, 0.85, 0.05, 0.95):
            for fx in (0.5, 0.3, 0.7, 0.15, 0.85, 0.05, 0.95):
                pts.append((o.x + o.w * fx, o.y + o.h * fy))
        # points no other touchable object covers come first (the engine hits objects in order)
        others = [q for q in s.objs if q.id != o.id and q.w and q.h and not q.cls & 0x800000]
        covered = lambda x, y: any(q.x <= x < q.x + q.w and q.y <= y < q.y + q.h for q in others)
        pts.sort(key=lambda pt: covered(*pt))
        return [self.screen_of_room(x, y) for x, y in pts], clean(o.name)

    def on_screen(self, x, y):
        return 0 <= x < 320 and self.s.screen_top <= y < self.s.screen_top + self.s.screen_height

    # ------------------------------------------------------------ actions
    def hover(self, spec, want_in_sentence=True):
        """Put the pointer on a target so the sentence line names it; returns True if so."""
        inv = isinstance(spec, str) and spec.startswith('inv:')
        if not inv and not self.hurry:
            self.wait_camera()
        for walks in range(8):                       # wide rooms: walk until it's on screen
            pts, name = self.target_points(spec)
            if not pts:
                raise Stuck(f'no such target {spec!r} in room {self.s.room}')
            if inv or any(self.on_screen(x, y) for x, y in pts):
                break
            self.bring_on_screen(pts[0])
        for attempt in range(3):
            pts, name = self.target_points(spec)
            for x, y in pts:
                if not inv and not self.on_screen(x, y):
                    continue
                self.move_to(x + self.rng.uniform(-1.5, 1.5), y + self.rng.uniform(-1.5, 1.5))
                for _ in range(3):
                    self.tick()
                    sent = self.s.sentence.lower().strip()
                    if not want_in_sentence or name.lower() in sent:
                        return True
                    if isinstance(spec, tuple) and sent and sent.split()[-1] not in PREPOSITIONS:
                        return True          # an actor by number: its name may have changed
            # not found: maybe the camera moved; retry
        return False

    def ensure_visible(self, spec):
        """Walk until a room target is on screen (before a verb is chosen)."""
        if isinstance(spec, str) and spec.startswith('inv:'):
            return
        self.wait_camera()
        for walks in range(8):
            pts, name = self.target_points(spec)
            if not pts or any(self.on_screen(x, y) for x, y in pts):
                return
            self.bring_on_screen(pts[0])
            self.wait_camera()

    def wait_camera(self, frames=3, timeout=20):
        """Wait until the camera has stopped scrolling."""
        last, n, t = self.s.camera_x, 0, 0
        while n < frames and t < timeout * 10:
            self.idle_tick(); t += 1
            n = n + 1 if self.s.camera_x == last else 0
            last = self.s.camera_x

    def bring_on_screen(self, pt):
        """Walk towards an off-screen point until the camera shows it."""
        x, y = pt
        e = self.s.ego
        ex, ey = self.screen_of_room(e.x, e.y)
        self.log(f'  f{self.s.frame}: walking towards off-screen target at {x:.0f},{y:.0f}')
        if not self.s.sentence.strip().lower().startswith('walk to'):
            self.click_verb('Walk to')               # floor clicks only walk with Walk to
        top, bot = self.s.screen_top + 4, self.s.screen_top + self.s.screen_height - 4
        for tx in (tuple(range(312, 150, -16)) if x >= 320 else tuple(range(8, 170, 16))):
            ys = sorted(range(top, bot + 1, 8), key=lambda y: abs(y - ey))[:12]
            for ty in ys:
                self.move_to(tx, ty)
                self.tick(); self.tick()
                sent = self.s.sentence.strip().lower()
                if sent.startswith('walk to') and not any(w in sent for w in EXIT_WORDS):   # floor or scenery
                    ex, ey0, cam = self.s.ego.x, self.s.ego.y, self.s.camera_x
                    self.click()
                    self.wait_ready(timeout=60)
                    dx = self.s.ego.x - ex
                    if self.s.camera_x != cam or (dx >= 8 if x >= 320 else dx <= -8):
                        return                                    # got somewhere
            ey = self.screen_of_room(self.s.ego.x, self.s.ego.y)[1]
        raise Stuck(f'no free floor towards {x:.0f},{y:.0f}')

    def walk_screen(self, x, y):
        self.ensure_verb('Walk to')
        self.move_to(x, y)
        self.click()
        self.wait_ready(timeout=60)

    def walk(self, rx, ry):
        """Walk to room coordinates."""
        x, y = self.screen_of_room(rx, ry)
        if not self.on_screen(x, y):
            self.bring_on_screen((x, y))
        self.wait_camera()                          # aim with the camera where it will stay
        for _ in range(3):
            x, y = self.screen_of_room(rx, ry)
            self.move_to(x, y)
            if abs(self.screen_of_room(rx, ry)[0] - x) < 2:
                break                               # the camera didn't move while pointing
        self.click()
        self.wait_ready(timeout=60)

    def ensure_verb(self, verb):
        pass   # MI1 resets to Walk to after every sentence

    def click_verb(self, verb):
        v = self.verb_rect(verb)
        if not v:
            raise Stuck(f'verb {verb!r} not on screen')
        self.move_to((v.x + v.x2) / 2 + self.rng.uniform(-4, 4), (v.y + v.y2) / 2 + self.rng.uniform(-1, 1))
        self.pause(0.05, 0.2)
        self.click()
        self.tick()

    @staticmethod
    def inv_match(want, name):
        """'=mug' matches only an item called exactly 'mug'; otherwise a substring match."""
        n = clean(name).lower()
        if '|' in want:                       # any of several names (things that change name)
            return any(Player.inv_match(w, name) for w in want.split('|'))
        return n == want[1:] if want.startswith('=') else want in n

    def scroll_inventory_to(self, name):
        have = lambda: any(v.id in INV_SLOTS and self.inv_match(name.lower(), v.name) for v in self.s.verbs)
        for arrow_id in (ARROW_UP, ARROW_DOWN):
            for _ in range(40):
                if have():
                    return
                arrow = self.verb_rect(arrow_id)
                if not arrow:
                    break
                self.move_to((arrow.x + arrow.x2) / 2 + self.rng.uniform(-2, 2), (arrow.y + arrow.y2) / 2 + self.rng.uniform(-3, 3))
                self.click(); self.wait(0.3)
        if not any(v.id in INV_SLOTS and self.inv_match(name.lower(), v.name) for v in self.s.verbs):
            raise Stuck(f'{name!r} not in the inventory: {[clean(v.name) for v in self.s.verbs if v.id in INV_SLOTS]}')

    def point_at_actor(self, spec, ready=None, timeout=40):
        """Put the pointer on an actor that may be moving: aim where he'll be a couple of
        frames on (from how he has been moving), at several heights, until the sentence line
        names him (and ready(state), if given, holds). True when it does: click at once."""
        by_number = isinstance(spec, tuple)
        if isinstance(spec, str):
            spec = spec[6:]                        # 'actor:Name' -> 'Name'
        a = self.find_actor(spec)
        if not a:
            return False
        name = clean(a.name).lower()
        hist, k, walks = [], 0, 0
        heights = (18, 10, 26, 6, 34, 14, 22, 40)
        end = self.s.frame + timeout * 10
        while self.s.frame < end:
            a = self.find_actor(spec)
            if not a or a.room != self.s.room:
                self.idle_tick(); continue
            f = self.s.frame
            if not hist or hist[-1][0] != f:
                hist.append((f, a.x, a.y - a.elevation)); del hist[:-6]
            vx = vy = 0.0
            if len(hist) >= 3 and hist[-1][0] > hist[0][0]:
                n = hist[-1][0] - hist[0][0]
                vx, vy = (hist[-1][1] - hist[0][1]) / n, (hist[-1][2] - hist[0][2]) / n
            if ready and not ready(self.s):
                self.idle_tick(); continue
            sx, sy = self.screen_of_room(a.x + vx * 2, a.y - a.elevation + vy * 2)
            if not self.on_screen(sx, sy - 10):
                if walks < 6 and not vx and not vy:    # standing off screen: walk until he shows
                    walks += 1
                    self.bring_on_screen((sx, sy - 10))
                else:
                    self.idle_tick()
                continue
            self.move_to(sx + self.rng.uniform(-1, 1), sy - heights[k % len(heights)])
            k += 1
            self.tick()
            sent = clean(self.s.sentence).lower().strip()
            named = name in sent
            if by_number and sent and sent.split()[-1] not in PREPOSITIONS:
                named = True                       # by number: his name may have changed
            if named and (not ready or ready(self.s)):
                return True
        return False

    def pick(self, spec, verb=None):
        is_actor = isinstance(spec, tuple) or isinstance(spec, str) and spec.startswith('actor:')
        ready = getattr(self, 'actor_ready', None) if is_actor else None
        a = self.find_actor(spec[6:] if isinstance(spec, str) else spec) if is_actor else None
        if is_actor and (ready or (a and a.moving)):  # a moving target: track him
            if not self.point_at_actor(spec, ready):
                raise Stuck(f'could not point at {spec!r}: sentence {self.s.sentence!r}')
            self.click()                           # at once: he may be moving
            self.tick()
            return
        if isinstance(spec, str) and spec.startswith('inv:'):
            self.scroll_inventory_to(spec[4:])
        elif verb:
            pts, _ = self.target_points(spec)
            if pts and not any(self.on_screen(x, y) for x, y in pts):
                self.ensure_visible(spec)          # the camera moved: walk, then choose again
                self.click_verb(verb)
        if not self.hover(spec):
            raise Stuck(f'could not point at {spec!r}: sentence {self.s.sentence!r}')
        self.pause(0.08, 0.3)
        self.click()
        self.tick()

    DEFAULT_VERB = 182        # the verb the game highlights for what's under the pointer

    def sentence_verb_is(self, verb):
        """The sentence line already starts with this verb (e.g. Walk to, after an action)."""
        sent = clean(self.s.sentence).lower().strip()
        return sent == verb.lower() or sent.startswith(verb.lower() + ' ')

    def default_action(self, verb, spec):
        """If pointing at spec makes the game highlight `verb`, do it with a right click
        (as players do) and return True. Walk to is just a left click."""
        v = self.verb_rect(verb)
        if not v or verb.lower() == 'walk to':
            return False
        if isinstance(spec, str) and spec.startswith('inv:'):
            self.scroll_inventory_to(spec[4:])
        if not self.hover(spec):
            return False
        for _ in range(2):                          # the highlight follows a frame later
            if self.s.vars[self.DEFAULT_VERB] == v.id:
                break
            self.tick()
        if self.s.vars[self.DEFAULT_VERB] != v.id:
            return False                            # not the default: use the verb panel
        self.pause(0.08, 0.3)
        self.click(2)
        self.tick()
        return True

    def do(self, verb, a, b=None, wait=True):
        """One sentence: verb, object and optionally a second object."""
        self.log(f'f{self.s.frame} r{self.s.room}: {verb} {a}' + (f' / {b}' if b is not None else ''))
        self.ensure_visible(b if b is not None and not str(b).startswith('inv:') else a)
        self.ensure_visible(a)
        if b is None and self.default_action(verb, a):
            pass                                    # right-clicked: the game's default verb
        else:
            if not self.sentence_verb_is(verb):
                self.click_verb(verb)
            self.pick(a, verb)
        if b is not None:
            self.wait(0.15)
            self.pick(b)
        if wait:
            self.wait_ready()
        self.pause()

    def walk_to(self, spec, wait=True):
        self.do('Walk to', spec, wait=wait)

    def give(self, item, to):
        self.do('Give', 'inv:' + item, to)

    def use(self, a, b=None):
        self.do('Use', a, b)

    # ------------------------------------------------------------ dialogue
    def dialogue_options(self):
        return [v for v in self.visible_verbs() if v.id not in STD_VERBS and v.id not in INV_SLOTS
                and v.id not in (ARROW_UP, ARROW_DOWN, DLG_UP, DLG_DOWN, 100) and v.y >= 140]

    def wait_options(self, timeout=200):
        self.wait_until(lambda s: self.dialogue_options() and not (s.have_msg and s.talk_actor == s.vars[1]) and s.userput > 0 and s.cursor_state > 0, timeout, 'dialogue choices')
        self.wait(0.3)

    def dlg_scroll(self, arrow):
        """Click a dialogue scroll arrow if it's showing; True if it was."""
        v = self.verb_rect(arrow)
        if not v:
            return False
        self.move_to((v.x + v.x2) / 2 + self.rng.uniform(-2, 2), (v.y + v.y2) / 2)
        self.pause(0.1, 0.3)
        self.click()
        self.wait(0.25)
        return True

    def all_options(self):
        """Every dialogue line, scrolling through the list (leaves it scrolled down)."""
        seen = list(self.options_text())
        for _ in range(30):
            if not self.dlg_scroll(DLG_UP):
                break
            for o in self.options_text():
                if o not in seen:
                    seen.insert(0, o)
        for _ in range(30):
            if not self.dlg_scroll(DLG_DOWN):
                break
            for o in self.options_text():
                if o not in seen:
                    seen.append(o)
        return seen

    def say(self, *texts, timeout=200):
        """Pick the dialogue line that contains one of `texts` (case-insensitive), scrolling
        the list if it's longer than the screen."""
        self.wait_options(timeout)
        for attempt in range(3):          # a read can catch the list half-redrawn: look again
            if attempt:
                self.wait(1.0)
            for direction in (None, DLG_UP, DLG_DOWN):
                for _ in range(30 if direction else 1):
                    if direction and not self.dlg_scroll(direction):
                        break
                    r = self._say_visible(texts)
                    if r:
                        return r
        raise Stuck(f'none of {texts} in {self.options_text()}')

    def _say_visible(self, texts):
        opts = self.dialogue_options()
        for t in texts:
            for v in opts:
                if t.lower() in clean(v.name).lower():
                    self.log(f'  say: {clean(v.name)[:70]}')
                    self.said_norm = ''.join(c for c in clean(v.name).lower() if c.isalnum())
                    self.pause(0.6, 1.6)            # reading the choices
                    self.move_to(v.x + self.rng.uniform(8, 40), (v.y + v.y2) / 2)
                    self.pause(0.1, 0.3)
                    self.click()
                    self.tick()
                    # the choices go away while the line is said
                    before = self.options_text()
                    try:
                        self.wait_until(lambda s: not self.dialogue_options() or s.have_msg
                                        or self.options_text() != before, 5, 'choice taken')
                    except Stuck:
                        pass
                    return clean(v.name)
        return None

    def options_text(self):
        return [clean(v.name) for v in self.dialogue_options()]
