#!/usr/bin/env python3
"""cine_bones_capture.py install|dump|reduce|testdata: every bone matrix tru.exe's cutscene player writes for the characters (research only).

cine_capture.py records bones 0-5; this records all of them, with two detours:
  pre   0x454C73, in 0x454BD0 CinematicHandlerImpl::PoseInstance once the track is bound, before any bone is posed: the matrices as the previous frame
        left them after everything that ran after PoseInstance (the cloth solver's segments: docs/formats/ANIMATION.md "Hair"). The handler is the
        routine's [esp+0x14]; the rest as `pose`.
  pose  0x4550ED, in 0x454BD0 CinematicHandlerImpl::PoseInstance after both bone loops (the stream's bones, then the model's bones the stream does
        not animate). Only for tracks with at least MIN_TRACK_BONES bones (the characters), into 16 KiB records: the instance (ebx), its unique
        id (+0x58), the track record's intro id (+0) / instance (+0x34) / bones (+8), the handler's frame fields (as cine_capture.py), the origin
        (handler +0x80), the instance's model (0x453380 CinematicHandler_GetInstanceModel: instance +0x2E8 -> +0x14, else +0x280 -> +0x20), the
        model's bone count (+4) and its bone-table pointer (+0x68, 0x432430 Model_GetBoneCount uses its count when set), and the first
        min(that count, MAX_BONES) matrices of *(instance + 0x90).
play <unitId> <stream>: start any stream of a loaded unit in the game thread, as cine_frames.py (detour at 0x5E003F, the frame-counter increment
        at the end of 0x5DFFE0 GAMELOOP_Frame, calls 0x4ADB50 Cinematic_Play(create) on a `cinematic` member {index of <stream> in the unit's
        cinematic table (level data +0x1DC count, +0x288 names), no stream yet, unitId}); without the script's fades, HUD, control or warp.
Ring: RING_RECORDS records; dump it more than once while a long cutscene plays (records carry a running sequence number; reduce merges dumps).
dump <file>, reduce <out.json> <firstSeq> <raw>..., testdata <stream> <out.json> <every> <maxBones> <firstSeq> <holds 0|1> <commands> <raw>... (env OUTFIT: Lara's outfit when not the unit's; START_UNCOMPARED=1: see testdata) (reads the raw dumps; pose records only).
clothdata <stream> <out.json> <firstSeq> <intro,...> <commands> <raw>... (env OUTFIT: Lara's, as testdata): the chain cloth of those actors (bones
        from the track's bone count on; Lara -1) as
        tru.exe left it against the stream's rigid pose, for the tests (needs numpy). A prePose record holds the matrices of two game frames before
        (the buffer 0x5B8BA0 INSTANCE_SwapMatrixBuffers makes current again): game frame g's cloth is prePose(g + 2), its rigid pose pose(g).
"""
import json, os, struct, sys, time

import cine_capture as cc

RECORD_SHIFT, RING_RECORDS = 14, 4096  # 64 MiB
RECORD_BYTES = 1 << RECORD_SHIFT
MIN_TRACK_BONES, MAX_BONES = 50, 250  # 250 x 64 + 0x100 header <= 16 KiB (co_natla: 198)
HOOK_POSE_ALL, HOOK_PRE_POSE, HOOK_CLOTH_WIND = 4, 5, 6
STREAM_TRACKER, STREAM_ENTRIES, STREAM_ENTRY_BYTES = 0xDBAB40, 32, 0xD8  # +0 unit id, +4 state (2 loaded), +8 level (0x5C1B10)
CINEMATIC_PLAY = 0x4ADB50
# control block after the code: record index, then the play request
C_INDEX, C_PENDING, C_RESULT, C_SLOT, C_MEMBER, C_BYTES = 0x0, 0x4, 0x8, 0xC, 0x10, 0x20
PLAY_CALL = '''
    pushfd
    pushad
    cmp dword ptr ds:[%(pending)s], 1
    jne 9f
    mov ecx, %(slot)s
    push 1
    mov eax, %(play)s
    call eax
    movzx eax, al
    mov ds:[%(result)s], eax
    mov dword ptr ds:[%(pending)s], 0
9:
    popad
    popfd
'''

POSE_BODY = '''
    mov eax, [edi+8]
    cmp eax, %(min)d
    jb 9f
    mov edx, ds:[%(index)s]
    and edx, %(mask)s
    shl edx, %(shift)d
    add edx, %(ring)s
    mov dword ptr [edx], %(id)d
%(handler)s
    mov eax, ds:[0xe7f0ac]
    mov [edx+0x20], eax
    mov eax, ds:[0xe7f094]
    mov [edx+0x28], eax
    mov [edx+4], ebx
    mov eax, [ebx+0x58]
    mov [edx+8], eax
    mov eax, [edi]
    mov [edx+0xc], eax
    mov eax, [edi+0x34]
    mov [edx+0x2c], eax
    mov eax, [edi+8]
    mov [edx+0x30], eax
    mov eax, [edi+0x3c]
    mov [edx+0x34], eax
''' + cc.HANDLER_FIELDS + '''
    mov eax, [ebx+0x20]
    mov [edx+0x40], eax
    mov eax, [ebx+0x24]
    mov [edx+0x44], eax
    mov eax, [ebx+0x28]
    mov [edx+0x48], eax
    push esi
    lea esi, [esi+0x80]
    lea edi, [edx+0x60]
    mov ecx, 16
    rep movsd
    pop esi
    mov eax, [ebx+0x2e8]
    test eax, eax
    jz 1f
    mov eax, [eax+0x14]
    jmp 2f
1:  mov eax, [ebx+0x280]
    test eax, eax
    jz 2f
    mov eax, [eax+0x20]
2:  mov [edx+0x50], eax
    xor ecx, ecx
    test eax, eax
    jz 4f
    mov ecx, [eax+4]
    mov [edx+0x54], ecx
    mov ecx, [eax+0x68]
    mov [edx+0x58], ecx
    test ecx, ecx
    jz 3f
    mov ecx, [ecx]
    jmp 4f
3:  mov ecx, [eax+4]
4:  mov [edx+0x5c], ecx
    cmp ecx, %(max)d
    jbe 5f
    mov ecx, %(max)d
5:  shl ecx, 4
    mov esi, [ebx+0x90]
    lea edi, [edx+0x100]
    rep movsd
    inc dword ptr ds:[%(index)s]
9:
'''

# cloth 0x45D710, in 0x45D680 ChainCloth_Update right after its 0x53C9F0 Wind_GetAtPoint call (eax = the wind vector it wrote; esi = the chain cloth, [esi] its
# instance; [ebp+8] = the update's time step in 30 Hz frames): small records {instance, unique id, game frames, wind xyzw, step, mode (+0xC),
# simulate flag (+0x3C byte), instance flags (+0x14)}, only while a cutscene handler is current (0xE7F094 != 0 is not tested: every update).
CLOTH_BODY = '''
    mov ecx, eax
    mov edx, ds:[%(index)s]
    and edx, %(mask)s
    shl edx, %(shift)d
    add edx, %(ring)s
    mov dword ptr [edx], %(id)d
    mov eax, [esi]
    mov [edx+4], eax
    mov eax, [eax+0x58]
    mov [edx+8], eax
    mov eax, ds:[0xe7f0ac]
    mov [edx+0x20], eax
    mov eax, ds:[0xe7f094]
    mov [edx+0x28], eax
    mov eax, [ecx]
    mov [edx+0x40], eax
    mov eax, [ecx+4]
    mov [edx+0x44], eax
    mov eax, [ecx+8]
    mov [edx+0x48], eax
    mov eax, [ecx+0xc]
    mov [edx+0x4c], eax
    mov eax, [ebp+8]
    mov [edx+0x50], eax
    mov eax, [esi+0xc]
    mov [edx+0x54], eax
    movzx eax, byte ptr [esi+0x3c]
    mov [edx+0x58], eax
    mov eax, [esi]
    mov eax, [eax+0x14]
    mov [edx+0x5c], eax
    inc dword ptr ds:[%(index)s]
'''

# (id, address, stolen bytes as in the binary, how the body finds the handler in esi; pushfd + pushad put the hooked esp at esp + 0x24)
HOOKS = [(HOOK_PRE_POSE, 0x454C73, '814b1400020000', 'mov esi, [esp+0x24+0x14]'), (HOOK_POSE_ALL, 0x4550ED, '8b8390000000', ''),
         (HOOK_CLOTH_WIND, 0x45D710, '8b068b8890000000', None)]


def stub(hook_id, handler, index, ring):
    # edi (track record) / ebx (instance) keep the hooked code's values until the body uses them.
    if handler is None:
        return cc.assemble('pushfd\npushad\ncld\n' + CLOTH_BODY % {'index': hex(index), 'mask': hex(RING_RECORDS - 1), 'shift': RECORD_SHIFT,
                                                                      'ring': hex(ring), 'id': hook_id} + '\npopad\npopfd\n')
    return cc.assemble('pushfd\npushad\ncld\n' + POSE_BODY % {'index': hex(index), 'mask': hex(RING_RECORDS - 1), 'shift': RECORD_SHIFT,
                                                               'ring': hex(ring), 'id': hook_id, 'handler': handler, 'min': MIN_TRACK_BONES,
                                                               'max': MAX_BONES} + '\npopad\npopfd\n')


def install():
    cave = int(cc.wmem('alloc', str(cc.CODE_BYTES + C_BYTES + RING_RECORDS * RECORD_BYTES + 0x1000)).strip(), 16)
    index = cave + cc.CODE_BYTES
    ring = (index + C_BYTES + 0xFFF) & ~0xFFF
    code, patches = bytearray(), []
    for hook_id, addr, stolen_hex, handler in HOOKS:
        stolen = bytes.fromhex(stolen_hex)
        if cc.read(addr, len(stolen)) != stolen:
            sys.exit('unexpected bytes at %X (already hooked?)' % addr)
        start = cave + len(code)
        b = stub(hook_id, handler, index, ring) + stolen
        b += b'\xE9' + struct.pack('<i', addr + len(stolen) - (start + len(b) + 5))
        code += b
        patches.append((addr, len(stolen), start))
    frame_orig = bytes.fromhex('834624015ec3')  # add dword [esi+0x24], 1; pop esi; ret
    if cc.read(0x5E003F, len(frame_orig)) != frame_orig:
        sys.exit('unexpected bytes at 5E003F (already hooked?)')
    a = lambda off: hex(index + off)
    patches.append((0x5E003F, len(frame_orig), cave + len(code)))
    code += frame_orig[:4] + cc.assemble(PLAY_CALL % {'pending': a(C_PENDING), 'slot': a(C_SLOT), 'play': hex(CINEMATIC_PLAY), 'result': a(C_RESULT)}) + frame_orig[4:]
    assert len(code) <= cc.CODE_BYTES
    cc.write(cave, bytes(code))
    cc.write(index, b'\0' * C_BYTES)
    cc.write(index + C_SLOT, struct.pack('<I', index + C_MEMBER))
    for addr, n, start in patches:
        cc.write(addr, (b'\xE9' + struct.pack('<i', start - (addr + 5))).ljust(n, b'\x90'), suspended=True)
    open(cc.CAVE_FILE, 'w').write('%X %X %X\n' % (cave, index, ring))
    print('cave %X index %X ring %X' % (cave, index, ring))


def play(unit_id, stream):
    u32 = lambda addr: struct.unpack('<I', cc.read(addr, 4))[0]
    tracker = b''.join(cc.read(STREAM_TRACKER + o, min(0x1000, STREAM_ENTRIES * STREAM_ENTRY_BYTES - o))
                       for o in range(0, STREAM_ENTRIES * STREAM_ENTRY_BYTES, 0x1000))
    level, loaded = 0, []
    for e in range(STREAM_ENTRIES):
        uid, state, lvl = struct.unpack_from('<IBxxxI', tracker, e * STREAM_ENTRY_BYTES)
        if state:
            loaded.append((uid, state))
        if uid == unit_id and state == 2:
            level = lvl
    if not level:
        sys.exit('unit %d is not loaded (stream tracker: %s)' % (unit_id, loaded))
    data = u32(level + 0x70)
    count, table = u32(data + 0x1DC), u32(data + 0x288)
    names = [cc.read(u32(table + 4 * i), 96).split(b'\0')[0].decode('latin-1') for i in range(count)]
    hits = [i for i, n in enumerate(names) if n.replace('\\', '/').lower().rsplit('/', 1)[-1] == stream.lower()]
    if len(hits) != 1:
        sys.exit('stream %s not (uniquely) in the unit table %s' % (stream, names))
    _, index, _ = (int(x, 16) for x in open(cc.CAVE_FILE).read().split())
    cc.write(index + C_MEMBER, struct.pack('<III', hits[0], 0, unit_id))
    cc.write(index + C_PENDING, struct.pack('<I', 1))
    for _ in range(100):
        if u32(index + C_PENDING) == 0:
            print('Cinematic_Play(index %d, unit %d) -> %d' % (hits[0], unit_id, u32(index + C_RESULT)))
            return
        time.sleep(0.2)
    sys.exit('the game thread did not run the call')


def dump(path):
    cave, index, ring = (int(x, 16) for x in open(cc.CAVE_FILE).read().split())
    n = struct.unpack('<I', cc.read(index, 4))[0]
    out = cc.wmem('dump', '%X' % ring, str(RING_RECORDS * RECORD_BYTES), 'Z:' + path.replace('/', '\\'))
    open(path + '.count', 'w').write('%d\n' % n)
    print('records', n, out.strip())


def records(raws, first_seq=0, kinds=('pose', 'prePose')):  # 'clothWind' records: instance, uniqueId, gameFrame, wind, step, mode, simulate, flags
    """Yields every complete hook record numbered from `first_seq` in the raw ring dumps once, oldest first (dumps overlap; a record is taken from the
    first dump holding it). The ring is not cleared between cutscenes: `first_seq` is the record count before the wanted one started."""
    seen = first_seq - 1
    for total, raw_path in sorted((int(open(p + '.count').read()), p) for p in raws):
        raw = open(raw_path, 'rb').read()
        # The newest few records may still have been written while the ring was copied: keep those older than the last 8.
        for k in range(max(seen + 1, total - RING_RECORDS + 8), max(0, total - 8)):
            seen = k
            r = raw[(k % RING_RECORDS) * RECORD_BYTES:(k % RING_RECORDS + 1) * RECORD_BYTES]
            hook_id, inst, uid, intro = struct.unpack_from('<IIii', r, 0)
            kind = {HOOK_POSE_ALL: 'pose', HOOK_PRE_POSE: 'prePose', HOOK_CLOTH_WIND: 'clothWind'}.get(hook_id)
            if kind not in kinds:
                continue
            if kind == 'clothWind':
                game_frame, handler = struct.unpack_from('<II', r, 0x20)[0], struct.unpack_from('<I', r, 0x28)[0]
                step, mode, simulate, flags = struct.unpack_from('<fiII', r, 0x50)
                yield {'seq': k, 'kind': kind, 'instance': '%08x' % inst, 'uniqueId': uid, 'gameFrame': game_frame, 'handler': '%08x' % handler,
                       'wind': cc.floats(r, 0x40, 4), 'step': step, 'mode': mode, 'simulate': simulate, 'instanceFlags': '%08x' % flags}
                continue
            pos, frame, frac, cut, game_frame, active, player, track_instance, bones = struct.unpack_from('<fifIIIIII', r, 0x10)
            model, model_bones, bone_table, copied = struct.unpack_from('<IIII', r, 0x50)
            n = min(copied, MAX_BONES)
            cloth_reset_frame = struct.unpack_from('<i', r, 0x34)[0]  # track +0x3C (0x457100 sets it to the frame + 1 when a cut is ahead)
            yield {'seq': k, 'kind': kind, 'gameFrame': game_frame, 'framePosition': pos, 'currentFrame': frame, 'fraction': frac, 'cutHold': cut,
                      'clothResetFrame': cloth_reset_frame,
                      'instance': '%08x' % inst, 'playerInstance': '%08x' % player, 'trackInstance': '%08x' % track_instance,
                      'uniqueId': uid, 'trackIntro': intro, 'trackBones': bones, 'model': '%08x' % model, 'modelBones': model_bones,
                      'modelBoneTable': '%08x' % bone_table, 'boneCount': copied, 'origin': cc.floats(r, 0x60, 16),
                      'position': cc.floats(r, 0x40, 3), 'boneMatrices': [cc.floats(r, 0x100 + 0x40 * i, 16) for i in range(n)]}


def reduce(out_path, first_seq, raws):
    rs = list(records(raws, first_seq))
    json.dump({'records': rs}, open(out_path, 'w'))
    print('records', len(rs))


def testdata(stream, out_path, every, max_bones, first_seq, holds, commands, raws):
    """Every `every`-th game frame plus (holds != 0) the first frame of each run on which the exe holds a shot (cutHold): the origin and the first `max_bones` bone matrices of each
    recorded actor, as PoseInstance left them (before cloth)."""
    frames = {}
    for r in records(raws, first_seq, ('pose',)):
        frames.setdefault(r['gameFrame'], []).append(r)
    # env START_UNCOMPARED=1: the first captured frame is kept (the player must decode it first, as the exe did) but marked "compare": false. A
    # stream started by `play` first poses at a clock that ran on during the load (270_shp_escape: frame position 71.9), and that first
    # PoseInstance is up to 14.5 units off ours [U]; every later frame matches (open item, CINEMATICS.md).
    out, n, held, start_uncompared = [], 0, False, os.environ.get('START_UNCOMPARED') == '1'
    rnd = lambda v: [float('%.9g' % x) for x in v]  # 9 digits round-trip a float exactly
    for game_frame in sorted(frames):
        rs = frames[game_frame]
        n += 1
        first_held, held = rs[0]['cutHold'] and not held, bool(rs[0]['cutHold'])
        if (n - 1) % every and not (holds and first_held):
            continue
        out.append({'gameFrame': game_frame, 'framePosition': rs[0]['framePosition'], 'cutHold': rs[0]['cutHold'], 'origin': rnd(rs[0]['origin']),
                    **({'compare': False} if start_uncompared and n == 1 else {}),
                    'actors': [{'intro': p['trackIntro'], 'uniqueId': p['uniqueId'], 'isPlayer': p['instance'] == p['playerInstance'],
                                'trackBones': p['trackBones'], 'modelBones': p['modelBones'], 'boneCount': p['boneCount'],
                                'bones': [rnd(m) for m in p['boneMatrices'][:max_bones]]} for p in rs]})
    doc = {'stream': stream, 'capturedFrames': n, 'commands': commands, 'frames': out}
    if os.environ.get('OUTFIT'):  # Lara's outfit in the capture when it is not the stream unit's (a `goto` keeps the outfit worn before)
        doc['laraOutfit'] = os.environ['OUTFIT']
    json.dump(doc, open(out_path, 'w'), separators=(',', ':'))
    print(stream, 'frames', n, 'kept', len(out))


def clothdata(stream, out_path, first_seq, intros, commands, raws):
    import numpy as np
    pose, pre, pos, reset = {}, {}, {}, {}
    seen = first_seq - 1
    for total, raw_path in sorted((int(open(p + '.count').read()), p) for p in raws):
        raw = np.fromfile(raw_path, dtype=np.uint8)
        for k in range(max(seen + 1, total - RING_RECORDS + 8), max(0, total - 8)):
            seen = k
            r = raw[(k % RING_RECORDS) * RECORD_BYTES:(k % RING_RECORDS + 1) * RECORD_BYTES].tobytes()
            hook_id, intro = struct.unpack_from('<I', r, 0)[0], struct.unpack_from('<i', r, 0xC)[0]
            if hook_id not in (HOOK_POSE_ALL, HOOK_PRE_POSE) or intro not in intros:
                continue
            frame_pos, game_frame, bones = struct.unpack_from('<f', r, 0x10)[0], struct.unpack_from('<I', r, 0x20)[0], struct.unpack_from('<I', r, 0x30)[0]
            n = min(struct.unpack_from('<I', r, 0x5C)[0], MAX_BONES)
            m = np.frombuffer(r, dtype='<f4', count=16 * n, offset=0x100).reshape(n, 16)[:, 12:15].astype(np.float64)
            (pose if hook_id == HOOK_POSE_ALL else pre)[(intro, game_frame)] = (bones, m)
            if hook_id == HOOK_POSE_ALL:
                pos[game_frame] = frame_pos
                reset[(intro, game_frame)] = struct.unpack_from('<i', r, 0x34)[0]
    frames = sorted(pos)
    actors = []
    for intro in intros:
        first = next(pose[(intro, g)][0] for g in frames if (intro, g) in pose)
        pairs_of = lambda g: [(pose[(intro, g)][1][first:], pre[(intro, g + 2)][1][first:]) for _ in [0]
                              if (intro, g) in pose and (intro, g + 2) in pre and pos[g] >= 2][0:1]
        used = [(g, *pairs_of(g)[0]) for g in frames if pairs_of(g)]
        rigid0 = used[0][1]
        nb = len(rigid0)
        dist = np.linalg.norm(rigid0[:, None] - rigid0[None], axis=2) + np.eye(nb) * 1e9
        links = sorted({tuple(sorted((a, int(b)))) for a in range(nb) for b in np.argsort(dist[a])[:2]})
        off = np.array([np.linalg.norm(c - r, axis=1) for _, r, c in used])
        ratio = np.array([[np.linalg.norm(c[a] - c[b]) / np.linalg.norm(r[a] - r[b]) for a, b in links] for _, r, c in used])
        rnd = lambda v: float('%.4g' % v)
        # the game frames a reset ran on (decoded frame reached the armed one: the track disarms on the next record)
        resets = [g for g in frames if (intro, g) in pose and (intro, g + 1) in reset and reset[(intro, g)] > 0 and reset[(intro, g + 1)] != reset[(intro, g)]]
        after = [{'gameFrame': g, 'offsets': [rnd(v) for v in np.linalg.norm(pre[(intro, g + 2)][1][first:] - pose[(intro, g)][1][first:], axis=1)]}
                 for g in resets if (intro, g + 2) in pre]
        actors.append({'intro': intro, 'firstBone': first, 'comparedFrames': len(used),
                       'offset': [[rnd(np.median(off[:, b])), rnd(np.percentile(off[:, b], 90))] for b in range(nb)],
                       'links': [[first + a, first + b, rnd(np.linalg.norm(rigid0[a] - rigid0[b])), rnd(np.median(ratio[:, i])),
                                  rnd(np.percentile(ratio[:, i], 95))] for i, (a, b) in enumerate(links)],
                       'afterReset': after})
    doc = {'stream': stream, 'commands': commands, 'frames': [[g, float('%.9g' % pos[g])] for g in frames], 'actors': actors}
    if os.environ.get('OUTFIT'):
        doc['laraOutfit'] = os.environ['OUTFIT']
    json.dump(doc, open(out_path, 'w'), separators=(',', ':'))
    print(stream, 'game frames', len(frames), [(a['intro'], a['comparedFrames'], len(a['afterReset'])) for a in actors])


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'install': install()
    elif cmd == 'dump': dump(sys.argv[2])
    elif cmd == 'play': play(int(sys.argv[2]), sys.argv[3])
    elif cmd == 'reduce': reduce(sys.argv[2], int(sys.argv[3]), sys.argv[4:])
    elif cmd == 'testdata': testdata(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6]), int(sys.argv[7]), sys.argv[8], sys.argv[9:])
    elif cmd == 'clothdata': clothdata(sys.argv[2], sys.argv[3], int(sys.argv[4]), [int(i) for i in sys.argv[5].split(',')], sys.argv[6], sys.argv[7:])
    elif cmd == 'asmtest': print([len(stub(i, h, 0x12340000, 0x12350000)) for i, _, _, h in HOOKS])
    else: sys.exit(__doc__)
