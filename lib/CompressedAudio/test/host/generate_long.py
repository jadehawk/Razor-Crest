"""Build real, decodable long AAC M4B fixtures by repeating seed packets.
Uses bounded file writes; never encodes hours of PCM.
"""
import argparse
import struct
from pathlib import Path
from array import array
import sys

def u32(x): return struct.pack(">I", x)
def u64(x): return struct.pack(">Q", x)
def get32(b, i=0): return struct.unpack_from(">I", b, i)[0]
def box(kind, payload): return u32(8 + len(payload)) + kind + payload
def boxes(data):
    pos = 0
    while pos < len(data):
        n, kind = struct.unpack_from(">I4s", data, pos)
        assert n >= 8 and pos + n <= len(data)
        yield kind, data[pos+8:pos+n]
        pos += n
def child(data, kind): return next(v for k,v in boxes(data) if k == kind)
def update32(data, offset, value):
    return data[:offset] + u32(value) + data[offset+4:]
def full(kind, data): return box(kind, b"\0"*4 + data)

def generate(seed, dest, hours):
    data = seed.read_bytes()
    ftyp = box(b"ftyp", child(data,b"ftyp"))
    moov = child(data,b"moov")
    trak = child(moov,b"trak")
    mdia = child(trak,b"mdia")
    minf = child(mdia,b"minf")
    stbl = child(minf,b"stbl")
    stsz = child(stbl,b"stsz")
    assert get32(stsz,4)==0 and get32(stsz,8)>=2
    sizes = [get32(stsz,12+i*4) for i in range(2)]
    first = get32(child(stbl,b"stco"),8)
    frames = [data[first:first+sizes[0]], data[first+sizes[0]:first+sum(sizes)]]
    assert all(len(x)==n for x,n in zip(frames,sizes))
    rate = get32(child(mdia,b"mdhd"),12)
    assert rate==44100
    count = (hours*3600*rate + 1023)//1024
    ticks = count*1024
    pairs, rem = divmod(count,2)
    mdat_len = pairs*sum(sizes) + rem*sizes[0]
    offset = len(ftyp)+8
    # 128 samples per chunk, variable sizes, 64-bit file offsets.
    per = 128
    chunks = (count+per-1)//per
    map_rows = [(1,per,1)]
    if count%per: map_rows.append((chunks,count%per,1))
    table = array("I", sizes)*pairs
    if rem: table.append(sizes[0])
    if sys.byteorder == "little": table.byteswap()
    offsets = b"".join(u64(offset + i*(per//2)*sum(sizes)) for i in range(chunks))
    new_stbl = box(b"stbl", box(b"stsd",child(stbl,b"stsd")) +
        full(b"stts",u32(1)+u32(count)+u32(1024)) +
        full(b"stsc",u32(len(map_rows))+b"".join(struct.pack(">III",*r) for r in map_rows)) +
        full(b"stsz",u32(0)+u32(count)+table.tobytes()) +
        full(b"co64",u32(chunks)+offsets))
    new_minf = box(b"minf", b"".join(new_stbl if k==b"stbl" else box(k,v) for k,v in boxes(minf)))
    new_mdia = box(b"mdia", b"".join(new_minf if k==b"minf" else box(k,update32(v,16,ticks) if k==b"mdhd" else v) for k,v in boxes(mdia)))
    mvhd=child(moov,b"mvhd")
    movie_ticks=(ticks*get32(mvhd,12)+rate-1)//rate
    new_trak = box(b"trak", b"".join(new_mdia if k==b"mdia" else box(k,update32(v,20,movie_ticks) if k==b"tkhd" else v) for k,v in boxes(trak) if k!=b"edts"))
    new_moov = box(b"moov", box(b"mvhd",update32(mvhd,16,movie_ticks))+new_trak)
    with dest.open("wb") as out:
        out.write(ftyp);out.write(u32(mdat_len+8)+b"mdat")
        pair=b"".join(frames)
        block=pair*16384
        blocks, tail=divmod(pairs,16384)
        for _ in range(blocks): out.write(block)
        out.write(pair*tail)
        if rem: out.write(frames[0])
        out.write(new_moov)
    print(f"{dest.name}: {count} AAC samples, {chunks} chunks, {dest.stat().st_size} bytes")

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("seed",type=Path);p.add_argument("output",type=Path);p.add_argument("hours",type=int,nargs="+")
    a=p.parse_args()
    for h in a.hours: generate(a.seed,a.output/f"audiobook-{h}h.m4b",h)
