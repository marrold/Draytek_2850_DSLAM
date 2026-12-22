#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Minimal RADIUS server for bench-testing the Vigor 2850 PPPoE server.

Auth (1812): PAP and CHAP for users given on the command line; replies
Access-Accept / Access-Reject.  Accounting (1813): logs and acks every record.
Not for production: no dictionary, no proxying, one shared secret.

usage: minirad.py SECRET user:pass [user:pass ...]   (env AUTH_PORT/ACCT_PORT)
"""
import hashlib, os, select, socket, struct, sys, time

SECRET = sys.argv[1].encode()
USERS = dict(a.split(':', 1) for a in sys.argv[2:])
AUTH_PORT = int(os.environ.get('AUTH_PORT', 1812))
ACCT_PORT = int(os.environ.get('ACCT_PORT', 1813))
NAMES = {1: 'User-Name', 2: 'User-Password', 3: 'CHAP-Password', 4: 'NAS-IP-Address',
         5: 'NAS-Port', 6: 'Service-Type', 7: 'Framed-Protocol', 8: 'Framed-IP-Address',
         31: 'Calling-Station-Id', 32: 'NAS-Identifier', 40: 'Acct-Status-Type',
         42: 'Acct-Input-Octets', 43: 'Acct-Output-Octets', 44: 'Acct-Session-Id',
         46: 'Acct-Session-Time', 49: 'Acct-Terminate-Cause', 60: 'CHAP-Challenge',
         61: 'NAS-Port-Type'}


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def parse(pkt):
    code, ident, length = struct.unpack('!BBH', pkt[:4])
    auth = pkt[4:20]
    attrs, i = [], 20
    while i + 2 <= length:
        t, l = pkt[i], pkt[i + 1]
        if l < 2:
            break
        attrs.append((t, pkt[i + 2:i + l]))
        i += l
    return code, ident, auth, attrs


def show(t, v):
    if t in (4, 8) and len(v) == 4:
        return socket.inet_ntoa(v)
    if t in (5, 6, 7, 40, 42, 43, 46, 49, 61) and len(v) == 4:
        return str(struct.unpack('!I', v)[0])
    if t in (2, 3, 60):
        return v.hex()
    try:
        return v.decode()
    except UnicodeDecodeError:
        return v.hex()


def reply(code, ident, req_auth, attrs=b''):
    length = 20 + len(attrs)
    hdr = struct.pack('!BBH', code, ident, length)
    ra = hashlib.md5(hdr + req_auth + attrs + SECRET).digest()
    return hdr + ra + attrs


def pap_ok(enc, req_auth, password):
    out, last = b'', req_auth
    for i in range(0, len(enc), 16):
        b = hashlib.md5(SECRET + last).digest()
        out += bytes(x ^ y for x, y in zip(enc[i:i + 16], b))
        last = enc[i:i + 16]
    return out.rstrip(b'\0') == password.encode()


def chap_ok(chap, challenge, password):
    ident, resp = chap[:1], chap[1:]
    return hashlib.md5(ident + password.encode() + challenge).digest() == resp


def handle_auth(pkt):
    code, ident, auth, attrs = parse(pkt)
    a = {t: v for t, v in attrs}
    user = a.get(1, b'').decode(errors='replace')
    log('Access-Request', ', '.join('%s=%s' % (NAMES.get(t, t), show(t, v)) for t, v in attrs))
    pw = USERS.get(user)
    ok = False
    if pw is not None:
        if 2 in a:
            ok = pap_ok(a[2], auth, pw)
        elif 3 in a:
            ok = chap_ok(a[3], a.get(60, auth), pw)
    log('  ->', 'Access-Accept' if ok else 'Access-Reject', 'for', user)
    return reply(2 if ok else 3, ident, auth)


def handle_acct(pkt):
    code, ident, auth, attrs = parse(pkt)
    log('Accounting-Request', ', '.join('%s=%s' % (NAMES.get(t, t), show(t, v)) for t, v in attrs))
    return reply(5, ident, auth)


def main():
    sa = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sa.bind(('0.0.0.0', AUTH_PORT))
    sc = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sc.bind(('0.0.0.0', ACCT_PORT))
    log('minirad listening on', AUTH_PORT, ACCT_PORT, 'users', ', '.join(USERS))
    while True:
        for s in select.select([sa, sc], [], [])[0]:
            pkt, peer = s.recvfrom(4096)
            try:
                out = handle_auth(pkt) if s is sa else handle_acct(pkt)
                s.sendto(out, peer)
            except Exception as e:      # malformed packet: log and carry on
                log('error from', peer, e)


if __name__ == '__main__':
    main()
