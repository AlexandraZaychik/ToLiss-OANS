"""Local, reversible ToLiss and LR/Calibra A330 EFIS ZOOM prototype. Run with X-Plane closed."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PLUGIN = 'plugins/00_ToLissOANS/64/win.xpl'
ORIGINAL = {
    'cockpit_INN.obj': '0D5E5E5039ADA3E3384DC07C87E6630BB1B6D5250619F4594896DAD7E4D2B383',
    'objects/knobs.obj': 'A3E3F0942861FE137B99F0025858644FBC77B5B3DD5ACDC45B6CDCA6F5FD918E',
    'objects/lamps.obj': '54F3ED4FF923BC4184229A6995BD2D8C7D3DD2402E05FCEDAAB7C2F282D372E9',
}
READY = 'calibra/efis/ready'


def digest(data):
    return hashlib.sha256(data).hexdigest().upper()


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'Unexpected OBJ structure: {old}')
    return text.replace(old, new)


# SHA-256 over preceding commands and the ordered, dereferenced VT rows.
# This stays stable when another add-on inserts unrelated vertices or indices.
TARGETS = {
    'cockpit_INN.obj': (33, 12, {
        'capt': '46a845dc98b9d2f70da675c298bd7b965df60f874d4c2a21359012b86bc97b3d',
        'fo': '2e8945cc89c0bcec655f8604bb8f8de624b4c4f551ad1b095908b7c3b4627884'}),
    'objects/knobs.obj': (969, 10, {
        'capt': '546bb672771f755be91e8d10386c7126486065d9f142a914e229d609f364a7de',
        'fo': '2f628ae3ae2fc2375e565188bf2b209121acde679a1ea6c92e991fc7224140fd'}),
    'objects/lamps.obj': (390, 1, {
        'dial': 'c31f3d4176285fea53ecbeacf6e0eeb921fa595e15556ad358dcec0a1ffad80d'}),
}


def targets(path, text):
    size, depth, signatures = TARGETS[path]
    vertices, indices, previous, found = [], [], [], {}
    lines = text.split('\n')
    for number, line in enumerate(lines):
        row = line.partition('#')[0].split()
        if not row:
            continue
        if row[0] == 'VT':
            vertices.append(' '.join(row))
        elif row[0] in ('IDX', 'IDX10'):
            indices.extend(map(int, row[1:]))
        elif row[0] == 'TRIS' and int(row[2]) == size:
            start = int(row[1])
            data = previous + [vertices[k] for k in indices[start:start+size]]
            signature = hashlib.sha256('\n'.join(data).encode('latin1')).hexdigest()
            for name, expected in signatures.items():
                if signature != expected:
                    continue
                if name in found or '#' in line:
                    raise ValueError(f'Ambiguous EFIS target: {path} {name}')
                block = line.lstrip()
                if path == 'cockpit_INN.obj':
                    if not lines[number-1].lstrip().startswith('ATTR_manip_drag_axis'):
                        raise ValueError('Unexpected range manipulator layout')
                    block = lines[number-1].lstrip() + '\n' + line
                found[name] = start, line.lstrip(), block
        else:
            previous.append(' '.join(row))
            previous = previous[-depth:]
    if found.keys() != signatures.keys():
        raise ValueError(f'Changed or missing EFIS geometry/commands: {path} {signatures.keys()-found.keys()}')
    return found


def knobs(text, cockpit, parts):
    if not cockpit:
        text, grip = cylinder(text)
    for side in ('capt', 'fo'):
        _, tri, block = parts[side]
        ref = 'calibra/efis/range_' + side
        # Native rotation stops at 10 NM. Continue both mesh and manipulator
        # one detent per OANS scale, retaining the shared ZOOM lamp.
        keys = '\n'.join(f'ANIM_rotate_key {step} {45*step}' for step in range(-5, 1))
        offset = f"""ANIM_rotate_begin 0 0 1 {ref}
{keys}
ANIM_rotate_key 5 0
ANIM_rotate_end"""
        if cockpit:
            text = once(text, block, f"""{offset}
ANIM_begin
ANIM_hide 0.5 1.5 {READY}
{block}
ANIM_end
ANIM_begin
ANIM_hide -0.5 0.5 {READY}
ATTR_manip_drag_axis rotate_medium 0.100000 0 0 -5 5 {ref}
ATTR_manip_wheel 1
{tri}
ANIM_end""")
        else:
            text = once(text, tri, f"""{offset}
ANIM_begin
ANIM_hide 0.5 1.5 {READY}
{tri}
ANIM_end
ANIM_begin
ANIM_hide -0.5 0.5 {READY}
{grip}
ANIM_end""")
    return text


class Geometry:
    @classmethod
    def from_obj(cls, text):
        counts, = re.findall(r'(?m)^POINT_COUNTS[ \t]+(\d+)[ \t]+0[ \t]+0[ \t]+(\d+)[ \t]*$', text)
        return cls(*map(int, counts))

    def __init__(self, nv, ni):
        self.nv, self.ni = nv, ni
        self.vertices, self.indices = [], []

    def vertex(self, xyz, normal, uv):
        index = self.nv + len(self.vertices)
        self.vertices.append('VT ' + ' '.join(f'{v:.9f}' for v in (*xyz, *normal, *uv)))
        return index

    def add(self, text):
        counts = re.search(r'(?m)^POINT_COUNTS[ \t].*$', text)[0]
        text = once(text, counts, f'POINT_COUNTS\t{self.nv+len(self.vertices)}\t0\t0\t{self.ni+len(self.indices)}')
        rows = re.finditer(r'\n[ \t]*IDX(?:10)?[ \t].*', text)
        first = next(rows)
        start, end = first.start(), first.end()
        for row in rows:
            end = row.end()
        return (text[:start]+'\n'+'\n'.join(self.vertices)+text[start:end]
                + ''.join(f'\nIDX {i}' for i in self.indices)+text[end:])


def cylinder(text, geometry=None, *, calibra=False):
    # Local knob axis points out along -Z. Profile in mm, with rounded
    # shoulders and a smaller cylindrical grip above the wide skirt.
    g = geometry or Geometry.from_obj(text)
    a330 = geometry is not None
    # The A330 panel lip is 2.47 mm above the pivot, with an 11.46 mm bore.
    skirt = 11.25 if a330 else 9.5
    # Match the A320 grip/skirt ratio while retaining the A332 bore and cap depth.
    grip_scale = skirt / 9.5 if calibra else 1
    flutes = 14
    segments = flutes*8
    lower = None

    def ring(radius, depth, tilt, surface, groove=0, offset=0):
        nonlocal lower
        if surface != 'base' or radius <= 6.7:
            radius *= grip_scale
            groove *= grip_scale
            offset *= grip_scale
        row = []
        # Duplicate the seam so no triangle interpolates across the whole strip.
        wall = surface == 'wall'
        for j in range(segments + int(wall)):
            a = math.tau*j/segments
            x,y = math.cos(a),math.sin(a)
            # Shallow longitudinal scallops fade out before the cap bevel.
            phase = flutes*a
            r = radius-groove*(1-math.cos(phase))
            slope = -groove*flutes*math.sin(phase)/r
            az = a-math.atan(slope)
            t = math.radians(tilt)
            normal = (math.cos(az)*math.cos(t),math.sin(az)*math.cos(t),-math.sin(t))
            px,py = offset+r*x,r*y
            # Neutral, unlit plastic shared by both A330 atlases (2048 UV
            # reference). Keep a margin for mip filtering on the A320 as well.
            if calibra:
                # Blue-grey plastic, clear of markings in both diffuse and LIT.
                cx,cy,span = 1888,636,18
            elif a330:
                cx,cy,span = 1576,319,26
            elif surface=='base':
                cx,cy,span = 1538,1003,23
            elif wall:
                cx,cy,span = 1531,883,18
            else:
                cx,cy,span = 253,1390,15
            if wall:
                u = cx+span*(2*j/segments-1)
                v = cy+span*(depth-7.6)/12
            else:
                scale = span/(skirt if surface=='base' else 6.25*grip_scale)
                u,v = cx+scale*px,cy+scale*py
            # Keep the cap at the same depth as the cockpit manipulator.
            lift = 2.47*min(1,max(0,(12.5-depth)/(12.5-2.71))) if a330 else 0
            row.append(g.vertex((px/1000,py/1000,-(depth+lift)/1000),normal,(u/2048,1-v/2048)))
        if lower:
            for j in range(int(wall),segments+int(wall)):
                g.indices.extend([lower[j-1],lower[j],row[j],lower[j-1],row[j],row[j-1]])
        lower = row

    for r,d,t in [(skirt,0,0),(skirt,1.45,0),(skirt-.11,1.86,30),(skirt-.4,2.15,60),
                  (skirt-.8,2.26,90),(6.7,2.26,90),(6.39,2.39,45),(6.25,2.71,0)]:
        ring(r,d,t,'base')
    lower = None  # split UV seam at the foot of the grip
    ring(6.25,2.71,0,'wall')
    for d,gap in [(3.15,0),(3.8,.065),(4.3,.095),(11.6,.095),(12.1,.065),(12.5,0)]:
        ring(6.25,d,0,'wall',gap)
    lower = None
    for r,d,t in [(6.25,12.5,0),(6.15,12.875,30),(5.875,13.15,60),(5.5,13.25,90)]:
        ring(r,d,t,'cap')
    # Shallow moulded rim and a matte recessed face.
    for r,d,t in [(5.18,13.25,90),(5.03,13.20,125),(4.9,13.04,130),(4.72,12.99,90)]:
        ring(r,d,t,'cap')
    for r,d,t in [(.85,12.99,90),(.69,12.93,120),(.51,12.73,135),(.3,12.64,90)]:
        ring(r,d,t,'cap',offset=3.45)
    for j in range(2,segments):
        g.indices.extend([lower[0],lower[j-1],lower[j]])
    grip = f'TRIS {g.ni} {len(g.indices)}'
    return grip if geometry is not None else (g.add(text), grip)


def lettering(text, parts, *, previous=False):
    g = Geometry.from_obj(text)
    start, tri, _ = parts['dial']
    centers = {'capt': -.47075, 'fo': -.14041}
    # Digit bounding boxes in the inverted stock 4096 atlas, excluding ticks.
    numbers = [(3911,3663,3930,3686),(3895,3719,3917,3741),
               (3844,3743,3866,3765),(3790,3719,3812,3741),
               (3770,3663,3798,3686),(3782,3609,3813,3630)]
    def face(cx, points, material='legend', pixels=None):
        if pixels is None:
            pixels = [{'legend': (3903.5,3672.5), 'black': (3492.5,2253.5),
                       'green': (3321.5,385.5)}[material]]*len(points)
        height = .00645 if material=='green' else .00630
        ids = [g.vertex((cx+x/1000,height,-.03878+z/1000),(0,1,0),(u/4096,1-v/4096))
               for (x,z),(u,v) in zip(points,pixels)]
        # OBJ8 front faces are clockwise as viewed from the pilot.
        for j in range(2,len(ids)):
            a,b,c = points[0],points[j-1],points[j]
            area = (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])
            g.indices.extend([ids[0],ids[j-1],ids[j]] if area>0 else [ids[0],ids[j],ids[j-1]])

    def indicator(cx, slot, material):
        if slot == -1:
            face(cx,[(-11,7.7),(-8.4,7.7),(-8.4,10.3),(-11,10.3)],material)
        else:
            a = math.radians(slot*36)
            x,z = -math.cos(a),-math.sin(a)
            face(cx,[(x*r-z*t,z*r+x*t) for r,t in [(10.75,-1.34),(13.55,0),(10.75,1.34)]],material)

    def zoom(cx):
        # Reuse Z, O and M from the inverted ZONE TEMP legend, including
        # its alpha edges and matching backlight in text_LIT.
        x = -25.4
        for left,right in [(3305.5,3323),(3287.5,3305.5),(3287.5,3305.5),(3189,3210.5)]:
            end = x+(right-left)*.18
            face(cx,[(x,8.9),(end,8.9),(end,12.7),(x,12.7)],
                 pixels=[(right,3356),(left,3356),(left,3334),(right,3334)])
            x = end+.15

    for cx in centers.values():
        zoom(cx)
        for slot in range(-1,6):
            indicator(cx,slot,'black')
        for slot,(l,t,r,b) in enumerate(numbers):
            a = math.radians(slot*36)
            x,z = -(18.1 if slot>=4 else 16.9)*math.cos(a),-16.35*math.sin(a)
            w,h = (r-l)*.111,(b-t)*.094
            face(cx,[(x-w,z-h),(x+w,z-h),(x+w,z+h),(x-w,z+h)],
                 pixels=[(r,b),(l,b),(l,t),(r,t)])
    base_count = len(g.indices)
    lights = []
    bus = 'sim/cockpit2/electrical/bus_volts'
    for side,cx in centers.items():
        ref = 'calibra/efis/range_'+side
        lamps = []
        for slot in range(-1,6):
            first = g.ni+len(g.indices)
            indicator(cx,slot,'green')
            low = -5.5 if slot==-1 else slot-.5
            lamps.append(f"""ANIM_begin
ANIM_hide -1000 {low} {ref}
ANIM_hide {slot+.5} 1000 {ref}
TRIS {first} {g.ni+len(g.indices)-first}
ANIM_end""")
        # ToLiss can report 28 V on both simulator buses with the FCU off.
        gates = ['ANIM_hide -0.5 0.5 AirbusFBW/FCUAvail']
        if previous:  # Reproduce unmarked installs for byte-exact migration.
            gates = [f'ANIM_hide -1000 19.999998 {bus}[0]',
                     f'ANIM_hide 20 1000 {bus}[0]\nANIM_hide -1000 19.999998 {bus}[1]']
        for gate in gates:
            lights.extend(['ANIM_begin',gate,*lamps,'ANIM_end'])
    text = g.add(text)
    # Omit both stock dial decals and the separate white arcs when active.
    return once(text, tri, f"""ANIM_begin
ANIM_hide 0.5 1.5 {READY}
TRIS {start} 390
ANIM_end
ANIM_begin
ANIM_hide -0.5 0.5 {READY}
TRIS {start} 126
TRIS {start+132} 162
TRIS {start+330} 60
TRIS {g.ni} {base_count}
ATTR_light_level 0 1 {READY} 1500
{chr(10).join(lights)}
ATTR_light_level 0 1 ckpt/brt/fcu 1500
ANIM_end""")


def validate_obj(text):
    vertices = count = depth = 0
    for line in text.splitlines():
        row = line.partition('#')[0].split()
        if not row:
            continue
        tag = row[0]
        if tag == 'POINT_COUNTS':
            nv, _, _, ni = map(int,row[1:])
        elif tag == 'VT':
            if len(row) != 9:
                raise ValueError('Invalid vertex')
            vertices += 1
        elif tag in ('IDX', 'IDX10'):
            if len(row) != (2 if tag=='IDX' else 11) or any(
                    not 0 <= int(i) < nv for i in row[1:]):
                raise ValueError('Invalid indices')
            count += len(row)-1
        elif tag == 'TRIS':
            start, size = map(int,row[1:])
            if start < 0 or size % 3 or start + size > ni:
                raise ValueError('Invalid triangle range')
        elif tag == 'ANIM_begin':
            depth += 1
        elif tag == 'ANIM_end':
            depth -= 1
            if depth < 0:
                raise ValueError('Unexpected animation end')
    if depth or (vertices,count) != (nv,ni):
        raise ValueError('Invalid OBJ counts or animation nesting')


A330_DIR = 'objects/cockpit/A330_'
CALIBRA_ROTATED_ZOOM = 'AC8C2050E2D32073BFD6E1B08D27F23326221D0E013A6EC7ACEA2FD6A574DB23'
A330_INT5 = '05CA7706AA1C10063B6F012D37AA6BDDDF924D36A24177315FB6849099D239AD'
A330 = {
    'lr-a333': ('94FF983F591BBEAAB6CB34470284C55AA4392CA6CA0A69A95AD48C3BD358C0D3',
                '8223BF7E5BE02C8A16E50A4977716FD58F45010E398505C36508C3E9E672C9DD'),
    'calibra-a332': ('107BE88A8A9FAA6B137271D0DB902D184B33D7CF0A4116319D0621784F191C29',
                     'C5BA6774DDA56E398185CA9CFEA094FF77B5D323D524033E9E4BFFCFDB5D1D7F'),
}


def calibra_legends(g):
    # Cover the baked ticks and digits only while the replacement is visible.
    # Sample a blank vertical strip beside the dial to retain the panel gradient.
    def quad(points, pixels, depth):
        ids = [g.vertex((x*.001,y*.001,-depth),(0,0,-1),(u/2048,1-v/2048))
               for (x,y),(u,v) in zip(points,pixels)]
        g.indices.extend([ids[0],ids[1],ids[2],ids[0],ids[2],ids[3]])

    # Leave the selector number immediately below the skirt uncovered.
    outline = [(-21,-5),(-18,-16),(-6,-20),(6,-20),(18,-16),(22,-5),
               (22,5),(18,16),(9,16),(4,13),(-4,13),(-17,11),(-21,5)]
    def inner(x,y):
        k = 11/math.hypot(x,y)
        return x*k,y*k
    for a,b in zip(outline,outline[1:]+outline[:1]):
        points = [a,b,inner(*b),inner(*a)]
        quad(points,[(613+x*.12,1473.65+y*3.02) for x,y in points],.00265)

    # int4 diffuse and LIT share these glyph bounds at 2048 reference size.
    digits = [(622,1467,636,1480),(633,1431,649,1444),(670,1417,686,1430),
              (709,1431,725,1444),(722,1467,744,1480),(709,1504,731,1517)]
    for slot,(l,t,r,b) in enumerate(digits):
        a = math.radians(slot*36)
        radius = 20.8 if slot>=4 else 19.1
        x,y = -radius*math.cos(a),-radius*math.sin(a)
        w,h = (r-l)*.16,(b-t)*.16
        quad([(x-w,y-h),(x+w,y-h),(x+w,y+h),(x-w,y+h)],
             [(l,t),(r,t),(r,b),(l,b)],.00282)


def a330_dial(g, ref, calibra=True, *, previous=False):
    # Local +Y points down.
    def polygon(points, pixel, depth):
        ids = [g.vertex((x*.001,y*.001,-depth),(0,0,-1),
                        ((pixel[0]+.5)/2048,1-(pixel[1]+.5)/2048)) for x,y in points]
        for j in range(2,len(ids)):
            g.indices.extend([ids[0],ids[j-1],ids[j]])

    def mark(slot, lit):
        depth = (.00285 if calibra else .0027) + (.00025 if lit else 0)
        pixel = (767,61) if lit else (1899,0)
        if not previous and slot < 0:
            # Align the square beside ZOOM, clear of the skirt and selector ID.
            polygon([(-13.5,7.5),(-10.5,7.5),(-10.5,10.5),(-13.5,10.5)], pixel, depth)
            return
        if calibra and slot < 0:
            # Scale the A320 square with the skirt, keeping its edges panel-aligned.
            k = 11.25 / 9.5
            polygon([(x*k,y*k) for x,y in [(-11,7.7),(-8.4,7.7),(-8.4,10.3),(-11,10.3)]],
                    pixel, depth)
            return
        a = math.radians(slot*(36 if calibra else 45))
        c,s = -math.cos(a),-math.sin(a)
        shape = [(11.6,-1.25),(14.1,-1.25),(14.1,1.25),(11.6,1.25)] if slot<0 else [
            (11.6,-1.3),(14.25,0),(11.6,1.3)]
        if calibra:
            shape = [(r+1,t*1.12) for r,t in shape]
        polygon([(c*r-s*t,s*r+c*t) for r,t in shape],pixel,depth)

    start = g.ni+len(g.indices)
    if calibra:
        calibra_legends(g)
    for slot in range(-1,6):
        mark(slot,False)
    left,top = (-24.25,7.5) if not previous else ((-24.5,9.4) if calibra else (-16,11.6))
    for i,letter in enumerate('ZOOM'):
        strokes = {'Z':[0,1,2,3], 'O':[0,1,3,2,0], 'M':[2,0,4,1,3]}[letter]
        points = [(0,0),(2.1,0),(0,3),(2.1,3),(1.05,1.8)]
        for j,k in zip(strokes,strokes[1:]):
            x,y = points[j]
            u,v = points[k]
            scale = .21/math.hypot(u-x,v-y)
            dx,dy = (y-v)*scale,(u-x)*scale
            polygon([((a+i*3)*(1 if previous else .85)+left,b+top) for a,b in
                     [(x-dx,y-dy),(u-dx,v-dy),(u+dx,v+dy),(x+dx,y+dy)]],(44,1351),.00285 if calibra else .0027)
    lines = [f'TRIS {start} {g.ni+len(g.indices)-start}',f'ATTR_light_level 0 1 {READY} 1500']
    lamps = []
    for slot in range(-1,6):
        first = g.ni+len(g.indices)
        mark(slot,True)
        low = -5.5 if slot<0 else slot-.5
        lamps.extend(['ANIM_begin',f'ANIM_hide -1000 {low} {ref}',f'ANIM_hide {slot+.5} 1000 {ref}',
                      f'TRIS {first} {g.ni+len(g.indices)-first}','ANIM_end'])
    bus = 'sim/cockpit2/electrical/bus_volts'
    for gate in [f'ANIM_hide -1000 19.999998 {bus}[0]',
                 f'ANIM_hide 20 1000 {bus}[0]\nANIM_hide -1000 19.999998 {bus}[1]']:
        lines.extend(['ANIM_begin',gate,*lamps,'ANIM_end'])
    lines.append('ATTR_light_level 0 1 sim/cockpit2/electrical/instrument_brightness_ratio_manual[14] 500')
    return '\n'.join(lines)


def a330_patch(path, text, *, calibra=False, previous=False):
    # Both aircraft share the 36-degree dial. Reproduce older meshes for migration.
    calibra = not previous or calibra
    body = path.endswith('int4.obj')
    cockpit = path.endswith('cockpit.obj')
    if body:
        counts = next(l.split() for l in text.splitlines() if l.startswith('POINT_COUNTS'))
        g = Geometry(int(counts[1]),int(counts[4]))
        grip = cylinder(text,g,calibra=calibra)
    for side,suffix in [('capt',''),('fo','_copilot')]:
        ref = 'calibra/efis/range_'+side
        start = text.index('ANIM_rotate_begin\t0\t0\t-1\tsim/cockpit2/EFIS/map_range'+suffix+'\n')
        end = text.index('\n',text.index('TRIS',start))
        stock = text[start:end]
        active = []
        if body:
            active.append(a330_dial(g,ref,calibra,previous=previous))
        if cockpit or body:
            sweep = 180 if calibra else 225
            active.extend([f'ANIM_rotate_begin 0 0 -1 {ref}', f'ANIM_rotate_key -5 {sweep}',
                           'ANIM_rotate_key 0 0',f'ANIM_rotate_key 5 -{sweep}','ANIM_rotate_end'])
            if cockpit:
                active.extend([f'ATTR_manip_drag_axis rotate_large 0.100000 0 0 -5 5 {ref}',
                               'ATTR_manip_wheel 1',stock[stock.index('TRIS'):]])
            else:
                active.append(grip)
        replacement = ['ANIM_begin',f'ANIM_hide 0.5 1.5 {READY}',stock,'ANIM_end']
        if active:
            replacement.extend(['ANIM_begin',f'ANIM_hide -0.5 0.5 {READY}',*active,'ANIM_end'])
        text = text[:start]+'\n'.join(replacement)+text[end:]
    return g.add(text) if body else text



# Cockpit-only profiles keep the original visible mesh and use X-Plane's
# manipulator hit test, including the aircraft's visibility conditions.
TOLISS_COCKPITS = {
    'a320-std': ('cockpit_INN.obj', 'D30080F6EB170DB4271A2463882A5A0003567F924B754927D697C87C926A9684'),
    'a321': ('cockpit_INN.obj', '41ACE0FB5C9A1EA0CE43818A154219FCDE215BCD6C79F75173379BC743F33C0F'),
    'a339': ('A330-900_cockpit_INN.obj', 'A2FE31B1E8CAAE1D22C67BC98C72F8A251A2B14B703A2BE4C21D3304E49C7B10'),
    'a346': ('A340-600_cockpit_INN.obj', '6162FDB29A9E6047E6BE9B3BC367872C916720B66FA44C3349D74AC1FB4D8E62'),
}
MARKER = '# OANS EFIS cockpit-only '


def toliss_cockpit(text, model):
    for native, side in [('Capt','capt'), ('FO','fo')]:
        # Only replace the 0..5 branch. A339 also has a stock -3..5 OANS branch.
        pattern = (r'(?m)^[ \t]*ATTR_manip_drag_axis[ \t]+(rotate_\w+)[ \t]+([0-9.]+)'
                   r'[ \t]+0[.0]*[ \t]+0[.0]*[ \t]+0[.0]*[ \t]+5[.0]*[ \t]+AirbusFBW/NDrange'
                   + native + r'[ \t]*\n(?:[ \t]*ATTR_manip_wheel[^\n]*\n)?([ \t]*TRIS[^\n]*)')
        match, = re.finditer(pattern, text)
        cursor, distance, tri = match.groups()
        text = once(text, match[0], f"""{MARKER}{model}
ANIM_begin
ANIM_hide 0.5 1.5 {READY}
{match[0]}
ANIM_end
ANIM_begin
ANIM_hide -0.5 0.5 {READY}
ATTR_manip_drag_axis {cursor} {2*float(distance):.6f} 0 0 -5 5 calibra/efis/range_{side}
ATTR_manip_wheel 1
{tri}
ANIM_end""")
    return text


def profile(root):
    if (root/'A330-200.acf').is_file():
        model = 'calibra-a332'
    elif (root/'A330.acf').is_file():
        model = 'lr-a333'
    else:
        for model, (path, expected) in TOLISS_COCKPITS.items():
            if not (root/path).is_file():
                continue
            data = (root/path).read_bytes()
            if digest(data) == expected or (MARKER+model).encode() in data:
                return model, {path:expected}
        return 'a320', ORIGINAL
    cockpit, body = A330[model]
    return model, {A330_DIR+'cockpit.obj':cockpit, A330_DIR+'int4.obj':body,
                   A330_DIR+'int5.obj':A330_INT5}


def patched(path, source, expected, *, legacy=False, previous=False):
    full_a320 = ORIGINAL.get(path) == expected
    if not full_a320 and digest(source) != expected:
        raise ValueError(f'Unsupported or modified aircraft file: {path}')
    model = next((m for m, pair in TOLISS_COCKPITS.items() if pair == (path, expected)), None)
    encoding = 'latin1' if model or full_a320 else 'ascii'
    text = source.decode(encoding).replace('\r\n','\n')
    if model:
        result = toliss_cockpit(text, model)
    elif path.startswith(A330_DIR):
        result = a330_patch(path,text,calibra=not legacy and expected in A330['calibra-a332'], previous=previous or legacy)
    else:
        if 'calibra/efis/' in text or (b'\r\n' in source and '\n' in source.decode(encoding).replace('\r\n','')):
            raise ValueError(f'Already patched or mixed line endings: {path}')
        validate_obj(text)
        parts = targets(path, text)
        result = lettering(text, parts, previous=previous) if path.endswith('lamps.obj') else knobs(text, path=='cockpit_INN.obj', parts)
    validate_obj(result)
    return result.replace('\n','\r\n' if b'\r\n' in source else '\n').encode(encoding)


def replace(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        temp = Path(f.name)
        f.write(data)
    try:
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def save_originals(aircraft, originals):
    copies = {aircraft/(p+'.oans_backup'): data for p,data in originals.items() if p != PLUGIN}
    for path, data in copies.items():
        if path.exists() and path.read_bytes() != data:
            raise ValueError(f'Existing backup differs, refusing to overwrite: {path}')
    for path, data in copies.items():
        if not path.exists():
            with path.open('xb') as f:
                f.write(data)
        if path.read_bytes() != data:
            raise IOError(path)


def apply(aircraft, backup, files, restore=False, obj_only=False):
    paths = list(files) if obj_only else [*files, PLUGIN]
    old = {p:(aircraft/p).read_bytes() for p in paths}
    manifest = backup/'efis.json'
    if obj_only:
        originals = {}
        for p in paths:
            local = aircraft/(p+'.oans_backup')
            if local.exists() or restore:
                originals[p] = local.read_bytes()
            elif b'calibra/efis/' in old[p]:
                # Migrate an existing installation only if it can be reproduced.
                originals[p] = (backup/p).read_bytes()
            else:
                originals[p] = old[p]
        generated = {p:patched(p, originals[p], files[p]) for p in paths}
        for p in paths:
            if old[p] not in (originals[p], generated[p]):
                if files[p] == A330['calibra-a332'][1] and digest(old[p]) == CALIBRA_ROTATED_ZOOM:
                    continue
                if (p.startswith(A330_DIR) or p=='objects/lamps.obj') and old[p] == patched(p, originals[p], files[p], previous=True):
                    continue
                if files[p] in A330['calibra-a332'] and old[p] == patched(p, originals[p], files[p], legacy=True):
                    continue
                raise ValueError(f'OBJ changed since backup, refusing to overwrite: {p}')
        if not restore:
            save_originals(aircraft, originals)
        new = originals if restore else generated
    elif restore:
        record = json.loads(manifest.read_text(encoding='utf8'))
        if str(aircraft.resolve()) != record['aircraft']:
            raise ValueError('Backup belongs to a different aircraft')
        new = {p:(backup/p).read_bytes() for p in paths}
        for p in paths:
            if digest(new[p]) != record['before'][p] or digest(old[p]) not in (
                    record['after'][p],record['before'][p]):
                raise ValueError(f'Backup damaged or file changed since install: {p}')
    else:
        new = {p:patched(p,old[p],h) for p,h in files.items()}
        new[PLUGIN] = (ROOT/'dist/ToLissOANS/64/win.xpl').read_bytes()
        if b'calibra/efis/ready' not in new[PLUGIN]:
            raise ValueError('Build the EFIS release plugin first')
        if len(files)==1 and b'A340-600_cockpit_INN.obj' not in new[PLUGIN]:
            raise ValueError('Rebuild the release plugin with ToLiss cockpit-only support first')
        if A330_DIR+'cockpit.obj' in files and b'objects/cockpit/A330_cockpit.obj' not in new[PLUGIN]:
            raise ValueError('Rebuild the release plugin with A330 EFIS support first')
        save_originals(aircraft, old)
        backup.mkdir(parents=True, exist_ok=False)
        for p in paths:
            (backup/p).parent.mkdir(parents=True, exist_ok=True)
            (backup/p).write_bytes(old[p])
        manifest.write_text(json.dumps(dict(aircraft=str(aircraft.resolve()),
            before={p:digest(old[p]) for p in paths},after={p:digest(new[p]) for p in paths}),
            indent=2), encoding='utf8')
    changed = []
    try:
        for p in paths:
            if (aircraft/p).read_bytes() != old[p]:
                raise ValueError(f'File changed during patch: {p}')
            if old[p] == new[p]:
                continue
            replace(aircraft/p,new[p])
            changed.append(p)
            if (aircraft/p).read_bytes()!=new[p]:
                raise IOError(p)
    except BaseException:
        for p in reversed(changed):
            replace(aircraft/p,old[p])
        raise
    print('Restored' if restore else 'Installed', aircraft, 'backup:', '*.obj.oans_backup' if obj_only else backup)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['inspect','check','install','restore','obj-install','obj-restore'])
    parser.add_argument('aircraft', type=Path)
    parser.add_argument('--backup', type=Path)
    args = parser.parse_args()
    model,files = profile(args.aircraft)
    backup = args.backup or ROOT/'backups'/('efis-'+model)
    if args.action == 'inspect':
        for path, expected in files.items():
            patched(path, (args.aircraft/path).read_bytes(), expected)
        print(model, 'OBJ patch validated in memory')
    elif args.action == 'check':
        with tempfile.TemporaryDirectory() as work:
            target = Path(work)/'aircraft'
            for file in [*files, PLUGIN]:
                (target/file).parent.mkdir(parents=True,exist_ok=True)
                shutil.copyfile(args.aircraft/file,target/file)
            apply(target,Path(work)/'backup',files)
            apply(target,Path(work)/'backup',files,True)
            for file in [*files, PLUGIN]:
                if (target/file).read_bytes() != (args.aircraft/file).read_bytes():
                    raise ValueError('Round trip failed: '+file)
            print('Byte-identical round trip OK')
    else:
        apply(args.aircraft,backup,files,args.action.endswith('restore'),args.action.startswith('obj-'))
