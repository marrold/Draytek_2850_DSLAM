#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Build Metanoia DSP get/set frames (8 bytes): [port<<6|set<<5|mode<<3|seq][addr hi][addr lo][d0 d1 d2][~fcs lo][~fcs hi].
usage: dspframe.py get ADDR [SEQ]   |   dspframe.py set ADDR VALUE24 [SEQ]   |   dspframe.py check HEXBYTES"""
import sys
def fcs(bs):
    f=0xffff
    for b in bs:
        f^=b
        for _ in range(8): f=(f>>1)^0x8408 if f&1 else f>>1
    f=~f&0xffff
    return bytes([f&0xff,f>>8])
def frame(addr,val=None,seq=0,port=0,mode=0):
    b0=(port<<6)|(mode<<3)|(seq&7)|(0x20 if val is not None else 0)
    d=(val or 0).to_bytes(3,'big')
    body=bytes([b0,addr>>8&0xff,addr&0xff])+d
    return body+fcs(body)
if sys.argv[1]=='get': print(frame(int(sys.argv[2],0),None,int(sys.argv[3]) if len(sys.argv)>3 else 0).hex(' '))
elif sys.argv[1]=='set': print(frame(int(sys.argv[2],0),int(sys.argv[3],0),int(sys.argv[4]) if len(sys.argv)>4 else 0).hex(' '))
else:
    b=bytes.fromhex(''.join(sys.argv[2:])); print('fcs', 'OK' if fcs(b[:6])==b[6:8] else 'BAD', 'value %06x'%int.from_bytes(b[3:6],'big'))
