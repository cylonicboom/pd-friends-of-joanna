#!/usr/bin/env python3
# deck-shortcut.py NAME EXE STARTDIR [USERDATA_ID]
# Adds (or updates, matched by AppName) a non-Steam shortcut in shortcuts.vdf.
# Backs the file up first. Prints the unsigned appid (grid art is named after it).
import sys, os, zlib, struct, shutil, time, glob
name, exe, startdir = sys.argv[1:4]
ud = sys.argv[4] if len(sys.argv) > 4 else None
base = os.path.expanduser('~/.local/share/Steam/userdata')
uds = [ud] if ud else [d for d in os.listdir(base) if d.isdigit() and d != '0']
def rd(b, i):
    out = {}; order = []
    while True:
        t = b[i]; i += 1
        if t == 8: return out, order, i
        j = b.index(b'\0', i); k = b[i:j].decode('utf-8', 'surrogateescape'); i = j + 1
        if t == 0: v, o, i = rd(b, i); out[k] = (0, v, o)
        elif t == 1: j = b.index(b'\0', i); out[k] = (1, b[i:j]); i = j + 1
        elif t == 2: out[k] = (2, struct.unpack('<i', b[i:i+4])[0]); i += 4
        else: raise SystemExit(f'unknown vdf type {t} at {i}')
        order.append(k)
def wr(d, order):
    o = b''
    for k in order:
        v = d[k]; kb = k.encode('utf-8', 'surrogateescape') + b'\0'
        if v[0] == 0: o += b'\0' + kb + wr(v[1], v[2])
        elif v[0] == 1: o += b'\1' + kb + v[1] + b'\0'
        else: o += b'\2' + kb + struct.pack('<i', v[1])
    return o + b'\x08'
qexe = f'"{exe}"'
appid = (zlib.crc32((qexe + name).encode()) & 0xffffffff) | 0x80000000
for u in uds:
    p = f'{base}/{u}/config/shortcuts.vdf'
    if os.path.exists(p):
        b = open(p, 'rb').read()
        shutil.copy2(p, p + time.strftime('.bak-%Y%m%d-%H%M%S'))
        root, ro, _ = rd(b, 0)
        sc = root['shortcuts']; ents, eo = sc[1], sc[2]
    else:
        root, ro, ents, eo = {}, ['shortcuts'], {}, []
    key = next((k for k in eo if ents[k][1].get('AppName', (1, b''))[1].decode() == name), None)
    if key is None:
        key = str(max([int(k) for k in eo] + [-1]) + 1); eo.append(key)
    s = lambda x: (1, x.encode())
    fields = [('appid', (2, struct.unpack('<i', struct.pack('<I', appid))[0])),
        ('AppName', s(name)), ('Exe', s(qexe)), ('StartDir', s(f'"{startdir}"')),
        ('icon', s('')), ('ShortcutPath', s('')), ('LaunchOptions', s('')),
        ('IsHidden', (2, 0)), ('AllowDesktopConfig', (2, 1)), ('AllowOverlay', (2, 1)),
        ('OpenVR', (2, 0)), ('Devkit', (2, 0)), ('DevkitGameID', s('')),
        ('DevkitOverrideAppID', (2, 0)), ('LastPlayTime', (2, 0)), ('FlatpakAppID', s('')),
        ('tags', (0, {}, []))]
    ents[key] = (0, dict(fields), [k for k, _ in fields])
    root['shortcuts'] = (0, ents, eo)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'wb').write(b'\0shortcuts\0' + wr(ents, eo) + b'\x08')
    print(u, key, appid)
