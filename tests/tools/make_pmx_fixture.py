"""Write a small original PMX 2.0 humanoid for the Windows host regression."""
from pathlib import Path
import struct
import sys


def build(path, materials=False, leg_ik=False, physics=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    data = bytearray()

    def pack(fmt, *items):
        data.extend(struct.pack('<' + fmt, *items))

    def string(value):
        encoded = value.encode('utf-8')
        pack('i', len(encoded))
        data.extend(encoded)

    bones = [('センター', -1, (0, 8, 0)), ('下半身', 0, (0, 8, 0)),
             ('上半身', 0, (0, 10, 0)), ('首', 2, (0, 14, 0)), ('頭', 3, (0, 15, 0))]
    for side, x in [('左', 1), ('右', -1)]:
        start = len(bones)
        bones.extend([(side+'腕', 2, (2*x, 13, 0)), (side+'ひじ', start, (4*x, 13, 0)),
                      (side+'手首', start+1, (6*x, 13, 0)), (side+'足', 1, (x, 8, 0)),
                      (side+'ひざ', start+3, (x, 4, -.1)), (side+'足首', start+4, (x, 0, 0)),
                      (side+'足ＩＫ', 0, (x, 0, 0))])
    if physics:
        # A free-hanging dynamic body proves resets return to the animation
        # pose instead of the previous simulation pose.
        bones.append(('スカート', 1, (1.2, 6, 0)))
    # A flat two-sided mesh makes readback independent of face winding.
    vertices, indices = [], []
    for joint, (name, _, (x, y, z)) in enumerate(bones):
        if name.endswith('ＩＫ'):
            continue
        w, h = (2, 2.5) if name == '上半身' else (.8, .95)
        i = len(vertices)
        vertices.extend((x+dx, y+dy, z, joint) for dx,dy in [(-w,-h),(-w,h),(w,h),(w,-h)])
        indices.extend((i, i+1, i+2, i, i+2, i+3))

    if materials:
        from fixture_geometry import box
        points, normals, uvs, joints, weights, faces = [], [], [], [], [], []
        box((0, 10, 0), (1.4, 2.2, 2.2), 2, points, normals, uvs, joints, weights, faces)
        offset = len(vertices)
        for i in range(len(points)//3):
            vertices.append((*points[i*3:i*3+3], 2, *normals[i*3:i*3+3], *uvs[i*2:i*2+2]))
        indices.extend(offset+i for i in faces)

    data.extend(b'PMX ')
    pack('fB8B', 2.0, 8, 1, 0, 1, 1, 1, 1, 1, 1)
    for value in ['Fixture', 'Fixture', '', '']:
        string(value)
    pack('i', len(vertices))
    for vertex in vertices:
        x,y,z,joint = vertex[:4]
        normal_uv = vertex[4:] if len(vertex)>4 else (0,0,-1,0,0)
        pack('8fBbf', x,y,z,*normal_uv,0,joint,1)
    pack('i', len(indices))
    data.extend(indices)
    from fixture_geometry import png
    pack('i', 2)
    for name, rgba in [('pmx-fixture-base.png', (140, 215, 245, 255)),
                       ('pmx-fixture-sphere.png', (245, 240, 250, 255))]:
        string(name)
        image = png(rgba)
        if materials and 'base' in name:
            import zlib
            def chunk(kind, body):
                return struct.pack('>I',len(body))+kind+body+struct.pack('>I',zlib.crc32(kind+body)&0xffffffff)
            pixels = bytearray()
            for y in range(128):
                pixels.append(0)
                for x in range(128):
                    pixels.extend((40+170*((x//3)%2), 70+160*((y//3)%2), 230, 255))
            image = b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',128,128,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(pixels))+chunk(b'IEND',b'')
        (path.parent / name).write_bytes(image)
    pack('i', 1)
    string('Fixture'); string('Fixture')
    pack('4f3ff3fB', .1, .72, .98, 1, 0, 0, 0, 1, .1, .72, .98, 31 if materials else 1)
    pack('4ffbbBBB', 0, 0, 0, 1, .35 if materials else 0, 0, 1, 1, 1, 0)
    string('')
    pack('ii', len(indices), len(bones))
    for joint, (name, parent, xyz) in enumerate(bones):
        string(name); string(name)
        ik = leg_ik and name.endswith('足ＩＫ')
        pack('3fbiH3f', *xyz, parent, 0, 0x3a if ik else 0x1a, 0, .25, 0)
        if ik:
            pack('bifi', joint-1, 40, 1., 2)
            pack('bB', joint-2, 0)
            pack('bB', joint-3, 0)
    # Visible lower-head deformation exercises actual native vowel morphs.
    pack('i', 6)
    for name, horizontal, down in [('あ', .4, .8), ('い', .6, .15), ('う', -.3, .3),
                                   ('え', .35, .5), ('お', .2, .9), ('ん', 0., -.2)]:
        string(name); string(name)
        pack('BBi', 3, 1, 2)  # mouth panel, vertex morph, two corners
        pack('B3f', 16, -horizontal, -down, 0.)
        pack('B3f', 19, horizontal, -down, 0.)
    pack('i', 0)  # display frames
    rigidbodies = []
    if physics:
        skirt = next(i for i, (name, _, _) in enumerate(bones) if name == 'スカート')
        rigidbodies.append((skirt, 1.2, 6, 0))
    pack('i', len(rigidbodies))
    for bone, x, y, z in rigidbodies:
        string('Skirt'); string('Skirt')
        pack('bB H', bone, 0, 0xffff)
        pack('B3f', 0, .4, .4, .4)  # sphere
        pack('3f', x, y, z)
        pack('3f', 0, 0, 0)
        pack('5fB', 1, .5, .5, 0, .5, 1)  # mass, dimmers, recoil, friction, dynamic
    pack('i', 0)  # joints
    path.write_bytes(data)


if __name__ == '__main__':
    build(Path(sys.argv[1]), materials='--materials' in sys.argv[2:], leg_ik='--leg-ik' in sys.argv[2:],
          physics='--physics' in sys.argv[2:])
