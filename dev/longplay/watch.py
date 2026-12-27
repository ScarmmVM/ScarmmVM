"""Read the engine state from outside the emulated machine (src/core/watch.h).

Once a frame the RISC OS build calls a SWI that the patched Arculator handles itself: it copies
the memory regions listed in the game's watch descriptor at that instant. Here the snapshot is
decoded into the same block the probe would have filled (src/core/probe.c: probe_update),
so the driver can't tell the two apart, and the A3020 does no work for it.

Strings the regions point at (object names in the room file, renamed objects, long verb names,
string resources) are read live with peek; they don't change during a frame.
"""
import struct
from probe import State, SIZE, OFF_VARS, OFF_MSG, OFF_SENT, OFF_ACT, OFF_VERB, OFF_OBJ, OFF_INV, OFF_SEQ2, NV, NO, NI

NUM_LOCAL_OBJECTS, NUM_ACTORS, NUM_VERBS, NUM_INVENTORY, NUM_NEWNAMES, NUM_GLOBAL_OBJECTS = 200, 13, 100, 80, 50, 1000
OWNER_ROOM = 0x0F
VAR_EGO, VAR_HAVE_MSG, VAR_VIRT_MOUSE_X, VAR_VIRT_MOUSE_Y = 1, 3, 20, 21


def str_len(b, i=0):
    """scumm_str_len: bytes in an escape-coded string from i, not counting the 0."""
    n = i
    while n < len(b) and b[n]:
        if b[n] == 0xFF:
            c = b[n + 1] if n + 1 < len(b) else 0
            n += 2 if c in (1, 2, 3, 8) else 4
        else:
            n += 1
    return n - i


def strip_escapes(b, size):
    """probe.c copy_conv's second half: escapes out, 1/3 (newline, wait) become a space."""
    out = bytearray()
    i = 0
    while i < len(b) and b[i] and len(out) < size - 1:
        if b[i] == 0xFF:
            c = b[i + 1] if i + 1 < len(b) else 0
            if not c:
                break
            if c in (1, 3):
                out.append(32)
            i += 2 + (2 if c > 3 and c != 8 else 0)
            continue
        out.append(b[i]); i += 1
    return bytes(out)


class Watch:
    def __init__(self, arc, addr):
        self.arc, self.addr = arc, addr
        d = self.peek(addr, 24)
        if d[:8] != b'SCMMWAT1':
            raise RuntimeError('no watch descriptor at %x' % addr)
        n, nf, rp, fp = struct.unpack_from('<4I', d, 8)
        regs = self.peek(rp, 12 * n)
        self.regions, off = {}, 0
        for i in range(n):
            name_p, a, ln = struct.unpack_from('<3I', regs, 12 * i)
            name = self.cstring(name_p)
            self.regions[name] = (off, ln, a)
            off += ln
        self.total = off
        flds = self.peek(fp, 8 * nf)
        self.f = {}
        for i in range(nf):
            name_p, v = struct.unpack_from('<2I', flds, 8 * i)
            self.f[self.cstring(name_p)] = v
        self.cache = {}

    # ------------------------------------------------------------ memory
    def peek(self, addr, n):
        out = b''
        while n > 0:                              # arcctl peek takes up to 64 KB at a time
            k = min(n, 65536)
            out += bytes.fromhex(self.arc.cmd(f'peek {addr:x} {k}'))
            addr += k; n -= k
        return out

    def cstring(self, addr, n=64):
        return self.peek(addr, n).split(b'\0', 1)[0].decode('latin-1')

    def scumm_string(self, addr, key=None):
        """An escape-coded string at addr (cached under key when it can't change)."""
        if not addr:
            return None
        if key is not None and key in self.cache:
            return self.cache[key]
        b = self.peek(addr, 96)
        while str_len(b) >= len(b) - 4 and len(b) < 1024:
            b += self.peek(addr + len(b), 96)
        s = b[:str_len(b)]
        if key is not None:
            self.cache[key] = s
        return s

    # ------------------------------------------------------------ snapshot
    @staticmethod
    def peek_seq(arc):
        r = arc.cmd('watch').split()
        return (int(r[0]) if r else 0), None

    def snapshot(self):
        r = self.arc.cmd('watch').split()
        seq = int(r[0]) if r else 0
        if not seq or len(r) < 2:
            return seq, None
        b = bytes.fromhex(r[1])
        if len(b) != self.total:
            return seq, None
        return seq, b

    def read(self):
        """The state as a probe State (None before the game's first watch call)."""
        seq, b = self.snapshot()
        if b is None:
            return None
        return State(self.build(seq, b))

    # ------------------------------------------------------------ probe_update, in Python
    def build(self, seq, b):
        R = self.regions
        def reg(name):
            o, n, _ = R[name]; return b[o:o + n]
        def i32(name, idx=0): return struct.unpack_from('<i', reg(name), 4 * idx)[0]
        def u32(name, idx=0): return struct.unpack_from('<I', reg(name), 4 * idx)[0]
        F = self.f
        self.vars = struct.unpack('<800h', reg('vars'))
        self.bitvars = reg('bitvars')
        self.class_data = struct.unpack(f'<{NUM_GLOBAL_OBJECTS}I', reg('class_data'))
        self.owner = reg('owner')
        self.room, self.room_data = i32('room'), u32('room_data')
        self.inventory = struct.unpack(f'<{NUM_INVENTORY}H', reg('inventory'))
        self.inventory_code = struct.unpack(f'<{NUM_INVENTORY}I', reg('inventory_code'))
        self.newname_obj = struct.unpack(f'<{NUM_NEWNAMES}H', reg('newname_obj'))
        self.newname = struct.unpack(f'<{NUM_NEWNAMES}I', reg('newname'))
        self.strings = struct.unpack(f'<{len(reg("strings")) // 4}I', reg('strings'))
        self.long_names = struct.unpack(f'<{NUM_VERBS}I', reg('verb_long_name'))
        # objects
        so, ob = F['sizeof.Object'], reg('objs')
        self.objs = []
        for i in range(NUM_LOCAL_OBJECTS):
            o = ob[i * so:(i + 1) * so]
            g = lambda f, fmt: struct.unpack_from(fmt, o, F['Object.' + f])[0]
            self.objs.append(dict(id=g('id', '<H'), x=g('x', '<h'), y=g('y', '<h'), w=g('width', '<h'),
                                  h=g('height', '<h'), walk_x=g('walk_x', '<h'), walk_y=g('walk_y', '<h'),
                                  parent=g('parent', '<B'), parentstate=g('parentstate', '<B'),
                                  state=g('state', '<B'), oc=g('oc', '<I')))
        # actors
        sa, ab = F['sizeof.Actor'], reg('actors')
        self.actors = []
        for i in range(NUM_ACTORS):
            a = ab[i * sa:(i + 1) * sa]
            g = lambda f, fmt: struct.unpack_from(fmt, a, F['Actor.' + f])[0]
            name = a[F['Actor.name']:F['Actor.name'] + 32].split(b'\0', 1)[0]
            self.actors.append(dict(x=g('x', '<h'), y=g('y', '<h'), elevation=g('elevation', '<h'),
                                    facing=g('facing', '<H'), costume=g('costume', '<H'), room=g('room', '<B'),
                                    visible=g('visible', '<B'), moving=g('moving', '<B'),
                                    talkColor=g('talkColor', '<B'), name=name))
        # verbs
        sv, vb = F['sizeof.Verb'], reg('verbs')
        self.verbs = []
        for i in range(NUM_VERBS):
            v = vb[i * sv:(i + 1) * sv]
            g = lambda f, fmt: struct.unpack_from(fmt, v, F['Verb.' + f])[0]
            name = v[F['Verb.name']:F['Verb.name'] + 64]
            self.verbs.append(dict(id=g('verbid', '<H'), x=g('x', '<h'), y=g('y', '<h'), x2=g('x2', '<h'),
                                   y2=g('y2', '<h'), curmode=g('curmode', '<B'), type=g('type', '<B'),
                                   saveid=g('saveid', '<B'), name=name[:str_len(name)]))

        out = bytearray(SIZE)
        out[:8] = b'SCMMPRB1'
        msg_raw = reg('msg')
        ta = i32('talking_actor')
        vx, vy = self.vars[VAR_VIRT_MOUSE_X], self.vars[VAR_VIRT_MOUSE_Y]
        frame = i32('frame')
        nverbs = sum(1 for v in self.verbs[1:] if v['id'])
        nverbs = min(nverbs, NV)
        live_objs = [o for o in self.objs[1:] if o['id']][:NO]
        inv = [o for o in self.inventory if o and self.get_owner(o) == self.vars[VAR_EGO]][:NI]
        struct.pack_into('<II', out, 8, seq & 0xFFFFFFFF, SIZE)
        struct.pack_into('<22h', out, 16,
                         self.room, i32('camera_x'), i32('screen_top'), i32('screen_height'),
                         i32('room_width'), i32('room_height'),
                         i32('mouse_x'), i32('mouse_y'), i32('buttons'), i32('userput'), i32('cursor_state'),
                         i32('cutscene_sp'), i32('sentence_num'), i32('talk_delay'),
                         self.vars[VAR_HAVE_MSG], _s16(ta), _s16(frame & 0xFFFF), _s16(frame >> 16),
                         nverbs, len(live_objs), len(inv),
                         self.find_object(vx, vy) if vx >= 0 else 0)
        struct.pack_into('<400h', out, OFF_VARS, *self.vars[:400])
        # the message: already converted by the engine; up to 255 bytes, escapes stripped
        m = msg_raw.split(b'\0', 1)[0][:255]
        out[OFF_MSG:OFF_MSG + 256] = _pad(strip_escapes(m, 1 << 30), 256)
        slot = self.verb_slot(100, 0)
        sent = self.conv(self.verb_name(slot)) if slot else b''
        out[OFF_SENT:OFF_SENT + 80] = _pad(strip_escapes(sent, 80), 80)
        for i, a in enumerate(self.actors):
            o = OFF_ACT + i * 34
            struct.pack_into('<4hH4B', out, o, a['x'], a['y'], a['elevation'], _s16(a['facing']),
                             a['costume'], a['room'], a['visible'], a['moving'], a['talkColor'])
            out[o + 14:o + 34] = _pad(a['name'][:19], 20)
        n = 0
        for i in range(1, NUM_VERBS):
            v = self.verbs[i]
            if not v['id']:
                continue
            if n >= NV:
                break
            o = OFF_VERB + n * 62
            struct.pack_into('<5H4B', out, o, v['id'], v['x'] & 0xFFFF, v['y'] & 0xFFFF, v['x2'] & 0xFFFF,
                             v['y2'] & 0xFFFF, v['curmode'], v['type'], v['saveid'], 0)
            out[o + 14:o + 62] = _pad(strip_escapes(self.conv(self.verb_name(i)), 48), 48)
            n += 1
        for n, ob in enumerate(live_objs):
            o = OFF_OBJ + n * 56
            struct.pack_into('<H6h4B2xI', out, o, ob['id'], ob['x'], ob['y'], ob['w'], ob['h'],
                             ob['walk_x'], ob['walk_y'], ob['state'], self.get_owner(ob['id']),
                             ob['parent'], ob['parentstate'], self.class_data[ob['id']] if ob['id'] < NUM_GLOBAL_OBJECTS else 0)
            nm = None
            for k in range(NUM_NEWNAMES):
                if self.newname_obj[k] == ob['id']:
                    nm = self.scumm_string(self.newname[k]); break
            if nm is None:
                oc = self.room_data + ob['oc']
                off = self.peek_cached_byte(oc + 18, ('ocname', self.room, self.room_data, ob['oc']))
                nm = self.scumm_string(oc + off, ('name', self.room, self.room_data, ob['oc']))
            out[o + 24:o + 56] = _pad(strip_escapes(self.conv(nm), 32), 32)
        struct.pack_into(f'<{len(inv)}H', out, OFF_INV, *inv)
        struct.pack_into('<I', out, OFF_SEQ2, seq & 0xFFFFFFFF)
        return bytes(out)

    def peek_cached_byte(self, addr, key):
        if key not in self.cache:
            self.cache[key] = self.peek(addr, 1)[0]
        return self.cache[key]

    # ------------------------------------------------------------ engine helpers, as in C
    def get_owner(self, obj):
        return self.owner[obj] if 0 <= obj < NUM_GLOBAL_OBJECTS else 0

    def get_class(self, obj, cls):
        cls = {32: 24, 31: 23, 30: 19, 29: 18}.get(cls & 0x7F, cls & 0x7F)
        if obj < 0 or obj >= NUM_GLOBAL_OBJECTS or cls < 1 or cls > 32:
            return 0
        return (self.class_data[obj] >> (cls - 1)) & 1

    def find_object(self, x, y):
        objs = self.objs
        for i in range(1, NUM_LOCAL_OBJECTS):
            o = objs[i]
            if o['id'] < 1 or self.get_class(o['id'], 32):
                continue
            bi = i
            for _ in range(NUM_LOCAL_OBJECTS):
                a = objs[bi]['parentstate']
                bi = objs[bi]['parent']
                if bi == 0:
                    if o['x'] <= x < o['w'] + o['x'] and o['y'] <= y < o['h'] + o['y']:
                        return o['id']
                    break
                if (objs[bi]['state'] & 0xF) != a:
                    break
        return 0

    def verb_slot(self, vid, saveid):
        for i in range(1, NUM_VERBS):
            if self.verbs[i]['id'] == vid and self.verbs[i]['saveid'] == saveid:
                return i
        return 0

    def verb_name(self, slot):
        p = self.long_names[slot]
        if p:
            return self.scumm_string(p)
        return self.verbs[slot]['name']

    def read_var(self, var):
        if not (var & 0xF000):
            return self.vars[var] if var < 800 else 0
        if var & 0x8000:
            var &= 0x7FFF
            return (self.bitvars[var >> 3] >> (var & 7)) & 1
        return 0                                   # locals: not meaningful outside a script

    def get_obcd(self, obj):
        if self.get_owner(obj) != OWNER_ROOM:
            for i in range(NUM_INVENTORY):
                if self.inventory[i] == obj:
                    return self.inventory_code[i]
        for i in range(NUM_LOCAL_OBJECTS - 1, 0, -1):
            if self.objs[i]['id'] == obj:
                return self.room_data + self.objs[i]['oc']
        return 0

    def obj_or_actor_name(self, obj):
        if 0 < obj < NUM_ACTORS:
            return self.actors[obj]['name']
        for k in range(NUM_NEWNAMES):
            if self.newname_obj[k] == obj:
                return self.scumm_string(self.newname[k])
        oc = self.get_obcd(obj)
        if not oc:
            return None
        off = self.peek(oc + 18, 1)[0]
        return self.scumm_string(oc + off)

    def conv(self, src, depth=0, size=512):
        """text_convert_message."""
        if not src:
            return b''
        d = bytearray()
        end = size - 16
        i = 0
        while i < len(src) and src[i] and len(d) < end:
            c = src[i]; i += 1
            if c != 0xFF:
                d.append(c); continue
            c = src[i] if i < len(src) else 0; i += 1
            if c in (1, 2, 3, 8):
                d += bytes((0xFF, c)); continue
            v = src[i] | src[i + 1] << 8 if i + 1 < len(src) else 0; i += 2
            room = end - len(d) + 16
            if c == 4:
                d += str(_s16(self.read_var(v))).encode()
            elif c == 5:
                vid = self.read_var(v)
                for k in range(1, NUM_VERBS):
                    if self.verbs[k]['id'] == vid and self.verbs[k]['saveid'] == 0:
                        d += self.put_converted(self.verb_name(k), room, depth); break
            elif c == 6:
                d += self.put_converted(self.obj_or_actor_name(self.read_var(v)), room, depth)
            elif c == 7:
                if 0 <= v < len(self.strings):
                    d += self.put_converted(self.scumm_string(self.strings[v]), room, depth)
            else:
                d += bytes((0xFF, c, v & 0xFF, v >> 8))
        return bytes(d)

    def put_converted(self, s, room, depth):
        if not s or room < 24:
            return b''
        if depth >= 3:
            return s.split(b'\0', 1)[0][:room - 1]
        return self.conv(s, depth + 1, room)


def _s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def _pad(b, n):
    b = bytes(b)[:n - 1]
    return b + b'\0' * (n - len(b))
