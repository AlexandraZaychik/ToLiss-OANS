"""Build native resources from synthetic OBJ fragments. No aircraft files needed."""
import ctypes as c
import sys
from pathlib import Path

import efis_zoom as zoom


def templates():
    # Distinct sentinel offsets make the mesh relocatable in modified OBJs.
    header = 'POINT_COUNTS 1000000 0 0 2000000\nIDX 0\n'
    parts = {side: (0, '@tri', '@block' + side) for side in ('capt', 'fo')}
    yield 'panel', zoom.knobs('@blockcapt\n@blockfo', True, parts).replace('@blockcapt','@stock').replace('@blockfo','@stock')
    knobs = {s: (0, '@'+s, '') for s in parts}
    yield 'knob', zoom.knobs(header+'@capt\n@fo', False, knobs).replace('@capt','@stock').replace('@fo','@stock')
    yield 'lamp', zoom.lettering(header+'@dial', {'dial': (3000000,'@dial','')})
    previous = zoom.lettering(header+'@dial', {'dial': (3000000,'@dial','')}, previous=True)
    yield 'lampPrevious', previous[previous.index('ANIM_begin'):]
    for name in ('cockpit', 'int4', 'int5', 'a332_cockpit', 'a332_int4', 'a330_int4'):
        stock = ['ANIM_rotate_begin\t0\t0\t-1\tsim/cockpit2/EFIS/map_range'+suffix+'\nTRIS 0 3'
                 for suffix in ('','_copilot')]
        result = zoom.a330_patch(name+'.obj', (header if name.endswith('int4') else '')+'\n'.join(stock)+'\n',
                                 calibra=name.startswith('a332_'), previous=name!='a330_int4')
        for block in stock:
            result = result.replace(block, '@stock')
        yield name, result.rstrip('\n').replace('TRIS 0 3','@tri')


def pack(data):
    api = c.WinDLL('cabinet', use_last_error=True)
    handle = c.c_void_p()
    if not api.CreateCompressor(5, None, c.byref(handle)):  # LZMS
        raise c.WinError(c.get_last_error())
    try:
        buf = c.create_string_buffer(len(data)*2+4096)
        size = c.c_size_t()
        if not api.Compress(handle, data, c.c_size_t(len(data)), buf, c.c_size_t(len(buf)), c.byref(size)):
            raise c.WinError(c.get_last_error())
        return buf.raw[:size.value]
    finally:
        api.CloseCompressor(handle)


def generate(out, mac=False):
    records = []
    for key, text in templates():
        if text.startswith('POINT_COUNTS'):
            counts, text = text.split('\n',1)
            vt, text = text.split('\nIDX 0\n',1)
            idx, text = text.split('\nANIM_',1)
            text = 'ANIM_'+text
            records.extend([(key+'V',vt),(key+'I',idx),(key+'C',counts)])
        commands = [text]
        if key not in ('lamp', 'lampPrevious'):
            prefix = 'ANIM_rotate_begin' if key in ('panel','knob') else 'ANIM_begin'
            boundary = text.rindex('\n'+prefix,0,text.rindex('@stock'))
            commands = [text[:boundary],text[boundary+1:]]
            assert all(cmd.count('@stock')==1 for cmd in commands)
        records.extend((key+str(i),cmd) for i,cmd in enumerate(commands))
    records.append(('a332RotatedZoom',zoom.CALIBRA_ROTATED_ZOOM))
    records.append(('a332RotatedOriginal',zoom.A330['calibra-a332'][1]))
    for path,(size,depth,sigs) in zoom.TARGETS.items():
        for side,h in sigs.items():
            records.append((path+side,h.upper()))
    raw = ''.join(k+'\0'+v+'\0' for k,v in records).encode('ascii')
    if mac:
        import zlib
        (out/'zoom.bin').write_bytes(len(raw).to_bytes(4,'little') + zlib.compress(raw, 9))
        return
    (out/'zoom.bin').write_bytes(len(raw).to_bytes(4,'little')+pack(raw))
    (out/'zoom.rc').write_text('101 RCDATA "zoom.bin"\n',encoding='ascii')


if __name__ == '__main__':
    generate(Path(sys.argv[1]), '--mac' in sys.argv[2:])
