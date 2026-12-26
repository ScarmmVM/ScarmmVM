"""Minimal OBS WebSocket (protocol v5) client, standard library only.

  python3 obsws.py RequestType ['{"json": "data"}']     one request, prints the reply
  OBS_PASSWORD=... for a server with authentication.

  from obsws import OBS; o = OBS(); o.req('GetVersion')
"""
import base64, hashlib, json, os, socket, struct, sys, uuid


class OBS:
    def __init__(self, host='127.0.0.1', port=4455, password=None):
        self.s = socket.create_connection((host, port), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f'GET / HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\n'
                        f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n'
                        'Sec-WebSocket-Protocol: obswebsocket.json\r\n'
                        'Sec-WebSocket-Version: 13\r\n\r\n').encode())
        head = b''
        while b'\r\n\r\n' not in head:
            c = self.s.recv(1)
            if not c: raise ConnectionError('OBS closed the connection')
            head += c
        if b' 101 ' not in head.split(b'\r\n')[0]:
            raise ConnectionError(head.decode(errors='replace'))
        hello = self._recv()
        ident = {'rpcVersion': 1, 'eventSubscriptions': 0}
        auth = hello['d'].get('authentication')
        if auth:
            pw = password if password is not None else os.environ.get('OBS_PASSWORD', '')
            secret = base64.b64encode(hashlib.sha256((pw + auth['salt']).encode()).digest()).decode()
            ident['authentication'] = base64.b64encode(
                hashlib.sha256((secret + auth['challenge']).encode()).digest()).decode()
        self._send({'op': 1, 'd': ident})
        msg = self._recv()
        if msg.get('op') != 2:
            raise ConnectionError(f'not identified: {msg}')

    # ---------------------------------------------------------------- frames
    def _send(self, obj):
        data = json.dumps(obj).encode()
        mask = os.urandom(4)
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else
                                bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536 else
                                bytes([0x80 | 127]) + struct.pack('>Q', n))
        self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def _read(self, n):
        b = b''
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c: raise ConnectionError('OBS closed the connection')
            b += c
        return b

    def _recv(self):
        data = b''
        while True:
            b0, b1 = self._read(2)
            n = b1 & 0x7F
            if n == 126: n, = struct.unpack('>H', self._read(2))
            elif n == 127: n, = struct.unpack('>Q', self._read(8))
            mask = self._read(4) if b1 & 0x80 else None
            payload = self._read(n)
            if mask: payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
            op = b0 & 0x0F
            if op == 9:                                   # ping -> pong
                self.s.sendall(bytes([0x8A, 0x80 | len(payload)]) + b'\0\0\0\0' + payload)
                continue
            if op == 8:
                code = struct.unpack('>H', payload[:2])[0] if len(payload) >= 2 else None
                raise ConnectionError(f'OBS closed the connection: {code} {payload[2:].decode(errors="replace")}')
            data += payload
            if b0 & 0x80:
                return json.loads(data)

    # ---------------------------------------------------------------- requests
    def req(self, rtype, data=None):
        rid = str(uuid.uuid4())
        self._send({'op': 6, 'd': {'requestType': rtype, 'requestId': rid, 'requestData': data or {}}})
        while True:
            msg = self._recv()
            if msg.get('op') == 7 and msg['d'].get('requestId') == rid:
                st = msg['d']['requestStatus']
                if not st.get('result'):
                    raise RuntimeError(f'{rtype}: {st.get("code")} {st.get("comment", "")}')
                return msg['d'].get('responseData', {})

    def close(self):
        try: self.s.close()
        except Exception: pass


if __name__ == '__main__':
    o = OBS()
    print(json.dumps(o.req(sys.argv[1], json.loads(sys.argv[2]) if len(sys.argv) > 2 else None), indent=1))
