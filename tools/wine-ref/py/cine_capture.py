#!/usr/bin/env python3
"""cine_capture.py install|dump|reduce: record what tru.exe's cutscene player computes, per frame (research only).

install: three detours into a ring of 512-byte records in a code cave (assembled with i686-w64-mingw32-as):
  camera   0x455AFD, in 0x455910 CinematicHandlerImpl::UpdateCamera right after 0x49CE80: the handler's frame position (+0xD4),
           current frame (+0x2C), fraction (+0xD8), cut flag (+0xDC), active camera channel (+0x6C), the origin (+0x80) and
           0x180 bytes of the stack from esp+0x60, which hold the Rx(-90) matrix, the stream camera transform M, M * Rx and
           world = origin * M * Rx (offsets in `reduce`).
  pose     0x4550ED, in 0x454BD0 CinematicHandlerImpl::PoseInstance after the bone loop: the instance (ebx), its unique id (+0x58),
           the track record's intro id (+0) / instance (+0x34) / bones (+8), the handler's frame fields, the instance position as it was before
           0x455104 sets it to bone 0's translation (+0x20; not this frame's) and its first 6 bone matrices (*(instance + 0x90), 0x40 bytes each).
  fov      0x455D49, in UpdateCamera after 0x5EA1D0 Camera_SetCinematicParamIfMode7: the vertical FOV argument, the handler's
           horizontal FOV (+0x7C) and the device aspect x 10000 (*(0xAD75E4) + 0x170).
Every record also holds the game frame counter (0xE7F0AC) and the player instance (*0xE7F094 g_PlayerInstance).
dump <file>: the ring (raw) into a Linux path. reduce <raw> <out.json> [stream]: decode the records into JSON.
"""
import json, os, struct, subprocess, sys, tempfile

W = os.environ.get('W', '')
D = os.environ.get('OU_WREF_DIR', '.')
CAVE_FILE = D + '/cinecap_cave.txt'
RING_RECORDS, RECORD_BYTES = 131072, 0x200  # 64 MiB: 030_med_yacht at 60 Hz with 13 records a frame fits
CODE_BYTES = 0x1000  # code page, then the index dword, then the ring

HOOK_CAMERA, HOOK_POSE, HOOK_FOV = 1, 2, 3
# (id, address, stolen bytes as in the binary, body)
HANDLER_FIELDS = '''
    mov eax, [esi+0xd4]
    mov [edx+0x10], eax
    mov eax, [esi+0x2c]
    mov [edx+0x14], eax
    mov eax, [esi+0xd8]
    mov [edx+0x18], eax
    movzx eax, byte ptr [esi+0xdc]
    mov [edx+0x1c], eax
    mov eax, [esi+0x6c]
    mov [edx+0x24], eax
'''
HOOKS = [
    (HOOK_CAMERA, 0x455AFD, 'f30f10051c118400', HANDLER_FIELDS + '''
    mov [edx+4], esi
    lea esi, [esi+0x80]
    lea edi, [edx+0x40]
    mov ecx, 16
    rep movsd
    lea esi, [esp+0x24+0x60]
    mov ecx, 0x60
    rep movsd
'''),
    (HOOK_POSE, 0x4550ED, '8b8390000000', '''
    mov [edx+4], ebx
    mov eax, [ebx+0x58]
    mov [edx+8], eax
    mov eax, [edi]
    mov [edx+0xc], eax
    mov eax, [edi+0x34]
    mov [edx+0x2c], eax
    mov eax, [edi+8]
    mov [edx+0x30], eax
''' + HANDLER_FIELDS + '''
    mov eax, [ebx+0x20]
    mov [edx+0x40], eax
    mov eax, [ebx+0x24]
    mov [edx+0x44], eax
    mov eax, [ebx+0x28]
    mov [edx+0x48], eax
    mov esi, [ebx+0x90]
    lea edi, [edx+0x80]
    mov ecx, 0x60
    rep movsd
'''),
    (HOOK_FOV, 0x455D49, '83c404807c242e00', HANDLER_FIELDS + '''
    mov [edx+4], esi
    mov eax, [esp+0x24]
    mov [edx+0x40], eax
    mov eax, [esi+0x7c]
    mov [edx+0x44], eax
    mov eax, ds:[0xad75e4]
    mov eax, [eax+0x170]
    mov [edx+0x48], eax
'''),
]


def wmem(*a):
    return subprocess.run([W, 'wmem', *a], capture_output=True, text=True).stdout


def read(addr, n):
    return bytes.fromhex(''.join(wmem('rd', '%X' % addr, str(n)).split()))


def write(addr, data, suspended=False):
    for i in range(0, len(data), 60):
        out = wmem('wbs' if suspended else 'wb', '%X' % (addr + i), data[i:i + 60].hex())
        if 'ok' not in out:
            sys.exit('write failed at %X: %s' % (addr + i, out))


def assemble(src):
    with tempfile.TemporaryDirectory() as t:
        open(t + '/s.s', 'w').write('.intel_syntax noprefix\n.text\n' + src + '\n')
        subprocess.run(['i686-w64-mingw32-as', '-o', t + '/s.o', t + '/s.s'], check=True)
        subprocess.run(['i686-w64-mingw32-objcopy', '-O', 'binary', '-j', '.text', t + '/s.o', t + '/s.bin'], check=True)
        return open(t + '/s.bin', 'rb').read()


def stub(hook_id, body, index, ring):
    # pushfd + pushad: the hooked code's esp is esp + 0x24; esi / edi / ebx keep the hooked code's values until the body uses them.
    return assemble('''
    pushfd
    pushad
    cld
    mov edx, ds:[%(index)s]
    and edx, %(mask)s
    shl edx, 9
    add edx, %(ring)s
    mov dword ptr [edx], %(id)s
    mov eax, ds:[0xe7f0ac]
    mov [edx+0x20], eax
    mov eax, ds:[0xe7f094]
    mov [edx+0x28], eax
%(body)s
    inc dword ptr ds:[%(index)s]
    popad
    popfd
''' % {'index': hex(index), 'mask': hex(RING_RECORDS - 1), 'ring': hex(ring), 'id': hook_id, 'body': body})


def install():
    cave = int(wmem('alloc', str(CODE_BYTES + 0x10 + RING_RECORDS * RECORD_BYTES + 0x1000)).strip(), 16)
    index = cave + CODE_BYTES
    ring = (index + 0x10 + 0xFFF) & ~0xFFF
    code, patches = bytearray(), []
    for hook_id, addr, stolen_hex, body in HOOKS:
        stolen = bytes.fromhex(stolen_hex)
        if read(addr, len(stolen)) != stolen:
            sys.exit('unexpected bytes at %X (already hooked?)' % addr)
        start = cave + len(code)
        b = stub(hook_id, body, index, ring) + stolen
        b += b'\xE9' + struct.pack('<i', addr + len(stolen) - (start + len(b) + 5))
        code += b
        patches.append((addr, len(stolen), start))
    assert len(code) <= CODE_BYTES
    write(cave, bytes(code))
    write(index, b'\0' * 4)
    for addr, n, start in patches:
        write(addr, (b'\xE9' + struct.pack('<i', start - (addr + 5))).ljust(n, b'\x90'), suspended=True)
    open(CAVE_FILE, 'w').write('%X %X %X\n' % (cave, index, ring))
    print('cave %X index %X ring %X' % (cave, index, ring))


def dump_ring(path, index, ring):
    n = struct.unpack('<I', read(index, 4))[0]
    out = wmem('dump', '%X' % ring, str(RING_RECORDS * RECORD_BYTES), 'Z:' + path.replace('/', '\\'))
    open(path + '.count', 'w').write('%d\n' % n)
    print('records', n, out.strip())


def dump(path):
    cave, index, ring = (int(x, 16) for x in open(CAVE_FILE).read().split())
    dump_ring(path, index, ring)


def floats(b, off, n):
    return list(struct.unpack_from('<%df' % n, b, off))


def decode(r, k):
    """One ring record (RECORD_BYTES) of a camera / pose / fov detour as a dict, None for other kinds."""
    hook_id, a, uid, intro = struct.unpack_from('<IIiI', r, 0)
    pos, frame, frac, cut, game_frame, active, player = struct.unpack_from('<fifIIII', r, 0x10)
    rec = {'seq': k, 'gameFrame': game_frame, 'framePosition': pos, 'currentFrame': frame, 'fraction': frac, 'cutHold': cut,
           'playerInstance': '%08x' % player}
    if hook_id == HOOK_CAMERA:
        # Stack offsets from the hooked esp + 0x60 (see the module doc; derived from the pushes before 0x455AFD): the routine's frame base E =
        # hooked esp + 0x24, so E + 0x70 (Rx) = data + 0x34, E + 0xB0 (world) = data + 0x74, E + 0xF0 (M) = data + 0xB4, E + 0x130 (M * Rx) = data + 0xF4.
        data = r[0x80:0x200]
        rec.update(kind='camera', handler='%08x' % a, activeCameraChannel=active, origin=floats(r, 0x40, 16),
                   rotateXMinus90=floats(data, 0x34, 16), world=floats(data, 0x74, 16), streamTransform=floats(data, 0xB4, 16),
                   transformTimesRotate=floats(data, 0xF4, 16))
    elif hook_id == HOOK_POSE:
        track_instance, bones = struct.unpack_from('<II', r, 0x2C)
        rec.update(kind='pose', instance='%08x' % a, uniqueId=uid, trackIntro=struct.unpack('<i', struct.pack('<I', intro))[0],
                   trackInstance='%08x' % track_instance, trackBones=bones, position=floats(r, 0x40, 3),
                   boneMatrices=[floats(r, 0x80 + 0x40 * i, 16) for i in range(6)])
    elif hook_id == HOOK_FOV:
        vfov, hfov = struct.unpack_from('<ff', r, 0x40)
        rec.update(kind='fov', handler='%08x' % a, verticalFov=vfov, horizontalFov=hfov, aspectTimes10000=struct.unpack_from('<i', r, 0x48)[0])
    else:
        return None
    return rec


def records(raw_path, decoder=decode):
    """The decoded records still in the ring, oldest first."""
    raw = open(raw_path, 'rb').read()
    total = int(open(raw_path + '.count').read())
    out = []
    for k in range(max(0, total - RING_RECORDS), total):
        rec = decoder(raw[(k % RING_RECORDS) * RECORD_BYTES:(k % RING_RECORDS + 1) * RECORD_BYTES], k)
        if rec:
            out.append(rec)
    return out, total


def reduce(raw_path, out_path):
    records_, total = records(raw_path)
    json.dump({'records': records_, 'total': total}, open(out_path, 'w'))
    kinds = {}
    for r in records_:
        kinds[r['kind']] = kinds.get(r['kind'], 0) + 1
    print('records', len(records_), kinds)


def testdata(reduced_path, stream, out_path, every, from_seq, commands):
    """Per game frame (the camera, fov and pose records of one frame share its frame position): every `every`-th frame plus
    every frame on which the exe holds a shot (cutHold), the first 3 bone matrices per actor. Input from `reduce`."""
    frames = {}
    for r in json.load(open(reduced_path))['records']:
        if r['seq'] >= from_seq:
            frames.setdefault(r['gameFrame'], []).append(r)
    out, n = [], 0
    rnd = lambda v: [float('%.9g' % x) for x in v]  # 9 digits round-trip a float exactly
    for game_frame in sorted(frames):
        rs = frames[game_frame]
        cam = next((r for r in rs if r['kind'] == 'camera'), None)
        fov = next((r for r in rs if r['kind'] == 'fov'), None)
        if not cam or not fov:
            continue
        n += 1
        if (n - 1) % every and not cam['cutHold']:
            continue
        out.append({'gameFrame': game_frame, 'framePosition': cam['framePosition'], 'currentFrame': cam['currentFrame'],
                    'fraction': cam['fraction'], 'cutHold': cam['cutHold'], 'activeCameraChannel': cam['activeCameraChannel'],
                    'origin': rnd(cam['origin']), 'streamTransform': rnd(cam['streamTransform']), 'world': rnd(cam['world']),
                    'horizontalFov': fov['horizontalFov'], 'verticalFov': fov['verticalFov'], 'aspect': fov['aspectTimes10000'] / 10000,
                    'actors': [{'intro': p['trackIntro'], 'uniqueId': p['uniqueId'], 'isPlayer': p['instance'] == p['playerInstance'],
                                'trackHoldsInstance': p['instance'] == p['trackInstance'],
                                'bones': [rnd(m) for m in p['boneMatrices'][:min(3, p['trackBones'])]]}
                               for p in rs if p['kind'] == 'pose']})
    json.dump({'stream': stream, 'capturedFrames': n, 'commands': commands, 'frames': out}, open(out_path, 'w'), separators=(',', ':'))
    print(stream, 'frames', n, 'kept', len(out))


if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'install': install()
    elif cmd == 'dump': dump(sys.argv[2])
    elif cmd == 'reduce': reduce(sys.argv[2], sys.argv[3])
    elif cmd == 'testdata':  # testdata <reduced.json> <stream> <out.json> <every> <fromSeq> <commands>
        testdata(sys.argv[2], sys.argv[3], sys.argv[4], int(sys.argv[5]), int(sys.argv[6]), sys.argv[7])
    elif cmd == 'asmtest':
        for hook_id, addr, stolen, body in HOOKS:
            print(hook_id, len(stub(hook_id, body, 0x12340000, 0x12350000)))
    else: sys.exit(__doc__)
