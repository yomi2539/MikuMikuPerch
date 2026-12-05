# SPDX-License-Identifier: GPL-3.0-only
"""Generic texture and box helpers for synthetic PMX regressions."""
import struct
import zlib

def png(color):
    def chunk(kind,data):
        return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)
    rows=(b'\0'+bytes(color)*4)*4
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',4,4,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(rows))+chunk(b'IEND',b'')

def box(center,half,joint,positions,normals,uvs,joints,weights,indices):
    cx,cy,cz=center;hx,hy,hz=half
    points=[(cx-hx,cy-hy,cz-hz),(cx+hx,cy-hy,cz-hz),(cx+hx,cy+hy,cz-hz),(cx-hx,cy+hy,cz-hz),
            (cx-hx,cy-hy,cz+hz),(cx+hx,cy-hy,cz+hz),(cx+hx,cy+hy,cz+hz),(cx-hx,cy+hy,cz+hz)]
    faces=[((0,3,2,1),(0,0,-1)),((4,5,6,7),(0,0,1)),((0,4,7,3),(-1,0,0)),
           ((1,2,6,5),(1,0,0)),((0,1,5,4),(0,-1,0)),((3,7,6,2),(0,1,0))]
    for corners,normal in faces:
        start=len(positions)//3
        for corner,uv in zip(corners,((0,0),(1,0),(1,1),(0,1))):
            x,y,z=points[corner];positions.extend((-x,y,z));normals.extend((-normal[0],normal[1],normal[2]));uvs.extend(uv)
            joints.extend((joint,0,0,0));weights.extend((1,0,0,0))
        indices.extend((start,start+1,start+2,start,start+2,start+3))
