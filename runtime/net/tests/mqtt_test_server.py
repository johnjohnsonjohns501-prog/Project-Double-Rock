"""The least of an MQTT server that the tests need, on this computer only. Keeps all it hears in a file."""
import socket, select, sys, time
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(sys.argv[1]))); s.listen(64)
log = open(sys.argv[2], "wb"); end = time.time() + float(sys.argv[3]); buf = {}; subs = {}
def drop(c): buf.pop(c, None); subs.pop(c, None); c.close()
while time.time() < end:
    for c in select.select([s] + list(buf), [], [], 0.2)[0]:
        if c is s: n, _ = s.accept(); n.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); buf[n] = b""; continue
        try: d = c.recv(4096)
        except OSError: d = b""
        if not d: drop(c); continue
        buf[c] += d
        while c in buf and len(buf[c]) >= 2:
            b = buf[c]; size = 0; h = 1; done = False
            while h < len(b) and not done:
                size |= (b[h] & 127) << (7 * (h - 1)); done = b[h] < 128; h += 1
            if not done: break
            if len(b) < h + size: break
            whole, body, buf[c] = b[:h + size], b[h:h + size], b[h + size:]; kind = b[0] >> 4
            if kind == 1: assert body[2:6] == b"MQTT" and len(body) == 12 + body[11]; c.sendall(b"\x20\x02\0\0")
            elif kind == 8: subs[c] = body[4:-1]; c.sendall(b"\x90\x03" + body[:2] + b"\0")
            elif kind == 12: c.sendall(b"\xd0\0")
            elif kind == 14: drop(c)
            elif kind == 3:
                log.write(whole); log.flush(); n = body[0] << 8 | body[1]; topic = body[2:2 + n]
                for o, t in list(subs.items()):
                    if t.endswith(b"+") and topic.startswith(t[:-1]):
                        try: o.sendall(whole)
                        except OSError: drop(o)
