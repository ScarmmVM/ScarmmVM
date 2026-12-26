#!/usr/bin/env python3
"""Send commands to the patched Arculator's control socket.

  arcctl.py screenshot /tmp/a.png
  arcctl.py type '*Cat\\n'
  arcctl.py - < script.txt        (one command per line)

Commands: key, keydown, keyup, combo, type, mouserel, mouse, calib, click, button,
screenshot, reset, wait, disc, eject, mousemove, peek (see dev/arculator/patches/arcctl.c).
The socket is $ARCULATOR_SOCK, default ../../../emu/arculator/arculator.sock from this file.
"""
import os, socket, sys

SOCK = os.environ.get('ARCULATOR_SOCK') or os.path.join(
    os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'emu', 'arculator', 'arculator.sock')

def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    lines = [l.rstrip('\n') for l in sys.stdin] if sys.argv[1] == '-' else [' '.join(sys.argv[1:])]
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(SOCK)
    f = s.makefile('rw')
    status = 0
    for line in lines:
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        f.write(line + '\n'); f.flush()
        reply = f.readline().strip()
        if reply.startswith('ok '):
            print(reply[3:])
        elif reply != 'ok':
            print(f'{line}: {reply}', file=sys.stderr)
            status = 1
    sys.exit(status)

main()
