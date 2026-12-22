#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Log a serial console to a file; send bytes appended to a tx file.

usage: serlog.py PORT BAUD LOGFILE TXFILE
Anything appended to TXFILE is sent to the port (escape \\r, \\n, \\x03 allowed).
"""
import os, sys, time, serial

port, baud, logf, txf = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
s = serial.Serial(port, baud, timeout=0.05)
open(txf, "a").close()
txpos = os.path.getsize(txf)
with open(logf, "ab", buffering=0) as log:
    log.write(f"\n=== open {port} {baud} {time.strftime('%F %T')} ===\n".encode())
    while True:
        d = s.read(4096)
        if d:
            log.write(d)
        size = os.path.getsize(txf)
        if size > txpos:
            with open(txf, "rb") as f:
                f.seek(txpos)
                out = f.read().decode("utf-8", "replace")
            txpos = size
            out = out.encode().decode("unicode_escape").encode("latin-1")
            s.write(out)
            log.write(b"\n<<TX " + repr(out).encode() + b">>\n")
