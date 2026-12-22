#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""DrayOS 3.8.8.2 (Vigor 2850) helper: decompressed image drayos-3882.bin, base 0x8000E57C.
usage: osdis.py xref ADDR...      code locations that build ADDR with lui+addiu/ori/lw/sw
       osdis.py dis START END     disassemble with lui-pair + string annotations"""
import sys,struct,capstone
BASE=0x8000E57C
d=open(sys.argv[0].rsplit('/',2)[0]+'/drayos-3882.bin','rb').read()
END=BASE+len(d)
W=struct.unpack('>%dI'%(len(d)//4),d[:len(d)//4*4])
def s16(x): return x-0x10000 if x&0x8000 else x
def cstr(a):
    if not BASE<=a<END: return None
    o=a-BASE; e=d.find(b'\0',o,o+120)
    if e<0: return None
    s=d[o:e]
    return s.decode('latin1').encode('unicode_escape').decode() if len(s)>=3 and all(32<=c<127 or c in(9,10,13) for c in s) else None
def xref(targets):
    T=set(targets)
    for i,w in enumerate(W):
        if (w>>26)==0x0f:
            rt=(w>>16)&31; hi=(w&0xffff)<<16
            for j in range(i+1,min(i+10,len(W))):
                x=W[j]; op=x>>26; rs=(x>>21)&31
                if rs!=rt: continue
                if op in (0x09,0x23,0x2b,0x20,0x24,0x28,0x29,0x21,0x25): a=(hi+s16(x&0xffff))&0xffffffff
                elif op==0x0d: a=hi|(x&0xffff)
                else: continue
                if a in T: print('%08x: ref %08x %s'%(BASE+4*j,a,cstr(a) or ''))
md=capstone.Cs(capstone.CS_ARCH_MIPS,capstone.CS_MODE_MIPS32|capstone.CS_MODE_BIG_ENDIAN); md.skipdata=True
def dis(a,b):
    regs={}
    for ins in md.disasm(d[a-BASE:b-BASE],a):
        note=''
        ops=ins.op_str.replace('$','').split(', ')
        if ins.mnemonic=='lui': regs[ops[0]]=int(ops[1],0)<<16; note='=%08x'%regs[ops[0]]
        elif ins.mnemonic in('addiu','ori') and len(ops)==3 and ops[1] in regs:
            v=int(ops[2],0); r=(regs[ops[1]]+v)&0xffffffff if ins.mnemonic=='addiu' else regs[ops[1]]|v
            note='=%08x %s'%(r,cstr(r) or ''); regs[ops[0]]=r
        elif ins.mnemonic in('lw','sw','lbu','sb','lhu','sh','lb') and '(' in ins.op_str:
            off,rg=ops[1].rstrip(')').split('(')
            if rg in regs: note='[%08x]'%((regs[rg]+int(off or '0',0))&0xffffffff)
        elif ins.mnemonic=='jal': note=''
        if ins.mnemonic in('jal','jalr','jr','b','beq','bne') : pass
        print('%08x: %-8s %-30s %s'%(ins.address,ins.mnemonic,ins.op_str,note))
        if ins.mnemonic in ('jal','jalr'): regs={k:v for k,v in regs.items() if k in('s0','s1','s2','s3','s4','s5','s6','s7','gp','sp','fp')}
if sys.argv[1]=='xref': xref([int(x,0) for x in sys.argv[2:]])
else: dis(int(sys.argv[2],0),int(sys.argv[3],0))
