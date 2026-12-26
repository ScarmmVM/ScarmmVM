"""Parse the engine's probe block (src/core/probe.h)."""
import struct

SIZE = 12180
OFF_VARS, OFF_MSG, OFF_SENT, OFF_ACT, OFF_VERB, OFF_OBJ, OFF_INV, OFF_SEQ2 = 60, 860, 1116, 1196, 1638, 5360, 12080, 12176
NV, NO, NI = 60, 120, 48

def cstr(b):
    b = b.split(b'\0', 1)[0]
    return b.decode('latin-1')

class Verb:
    def __init__(s, id, x, y, x2, y2, mode, typ, saveid, name):
        s.id, s.x, s.y, s.x2, s.y2, s.mode, s.type, s.saveid, s.name = id, x, y, x2, y2, mode, typ, saveid, name
    def __repr__(s): return f'Verb({s.id} {s.name!r} @{s.x},{s.y}-{s.x2},{s.y2} m{s.mode})'

class Obj:
    def __init__(s, *a):
        (s.id, s.x, s.y, s.w, s.h, s.walk_x, s.walk_y, s.state, s.owner, s.parent, s.parentstate, s.cls, s.name) = a
    def __repr__(s): return f'Obj({s.id} {s.name!r} @{s.x},{s.y} {s.w}x{s.h} st{s.state} own{s.owner} cls{s.cls:x})'

class Actor:
    def __init__(s, n, *a):
        s.n = n
        (s.x, s.y, s.elevation, s.facing, s.costume, s.room, s.visible, s.moving, s.talkColor, s.name) = a
    def __repr__(s): return f'Actor({s.n} {s.name!r} r{s.room} @{s.x},{s.y} vis{s.visible} mov{s.moving})'

class State:
    def __init__(s, b):
        assert len(b) == SIZE and b[:8] == b'SCMMPRB1', 'bad probe block'
        s.raw = b
        s.seq, size = struct.unpack_from('<II', b, 8)
        assert size == SIZE, f'probe size {size}, expected {SIZE}'
        (s.room, s.camera_x, s.screen_top, s.screen_height, s.room_width, s.room_height,
         s.mouse_x, s.mouse_y, s.buttons, s.userput, s.cursor_state, s.cutscene_sp,
         s.sentence_num, s.talk_delay, s.have_msg, s.talk_actor, flo, fhi,
         nverbs, nobjs, ninv, s.under_mouse) = struct.unpack_from('<22h', b, 16)
        s.frame = (flo & 0xFFFF) | (fhi << 16)
        s.vars = struct.unpack_from('<400h', b, OFF_VARS)
        s.msg = cstr(b[OFF_MSG:OFF_MSG + 256])
        s.sentence = cstr(b[OFF_SENT:OFF_SENT + 80])
        s.actors = []
        for i in range(13):
            o = OFF_ACT + i * 34
            f = struct.unpack_from('<4hH4B', b, o)
            s.actors.append(Actor(i, *f, cstr(b[o + 14:o + 34])))
        s.verbs = []
        for i in range(nverbs):
            o = OFF_VERB + i * 62
            f = struct.unpack_from('<5H4B', b, o)
            s.verbs.append(Verb(*f[:8], cstr(b[o + 14:o + 62])))
        s.objs = []
        for i in range(nobjs):
            o = OFF_OBJ + i * 56
            f = struct.unpack_from('<H6h4B2xI', b, o)      # u32 cls is aligned: 2 bytes of padding
            s.objs.append(Obj(*f, cstr(b[o + 24:o + 56])))
        s.inv = list(struct.unpack_from(f'<{ninv}H', b, OFF_INV))
        s.whole = struct.unpack_from('<I', b, OFF_SEQ2)[0] == s.seq
    @property
    def ego(s): return s.actors[s.vars[1]]
    def summary(s):
        return (f'f{s.frame} room {s.room} cam {s.camera_x} ego {s.ego.x},{s.ego.y} mov{s.ego.moving} '
                f'userput {s.userput} cursor {s.cursor_state} cut {s.cutscene_sp} msg {s.have_msg} '
                f'sent {s.sentence!r} talk {s.msg[:60]!r}')
