#!/usr/bin/env python3
"""cine_frames.py: play any cutscene stream in tru.exe and capture chosen stream frames (research only; sessions/cine_frames.sh).

  install                  detours (below) into a code cave; the cave addresses go to $OU_WREF_DIR/cineframes_cave.txt
  step on|off              tru.exe's own cutscene step mode, gameTracker debug flags 0xE7F0A4 bit 2 [O static]: 0x5DA230
                           GAMELOOP_UpdateTime takes a fixed 33 333 us step, 0x5800C0 MultiplexStreamImpl::GetCurrentTime and
                           0x5901A0 MultiplexStream_Update run the stream clock on game time instead of the sound channel, and
                           0x457100 CinematicHandlerImpl::DecodeFrames (test at 0x457258) decodes exactly one frame per update with
                           fraction (+0xD8) 0: every drawn frame is one whole stream frame, world time 1/30 s per frame.
  arm F,F,...              stream frames to stop at, as ou-game numbers them (--cine-frames): frame F is on screen
                           while the handler's current frame (+0x2C, the next frame to decode) is F + 1 [O Wine
                           001_pro_corridor, step mode: the camera at current frame k equals stream frame k - 1 to 3e-7 per
                           rotation element; the cut between frames 69 and 70 shows between current frames 70 and 71], so
                           the bitmap holds F + 1
  play <unitId> <stream>   in the game thread (detour at 0x5E003F, the frame-counter increment at the end of 0x5DFFE0
                           GAMELOOP_Frame): 0x4ADB50 Cinematic_Play(create) on a `cinematic` member {index of <stream> in the
                           loaded unit's cinematic table (level data +0x1DC count, +0x288 names), no stream yet, unitId} -- what
                           the cinematic_object script's StartCinematic does after its fades (CINEMATICS.md "Game loop during a
                           stream"), without the script's fades, HUD, control or warp.
  unit-outfit              clear the game state's outfit override (*0xC59264 +0x20C / +0x210, written by every checkpoint
                           save) so the next level load dresses Lara in the unit's own outfit (0x5DE2B0
                           LEVEL_SelectPlayerOutfit: no override -> level data +0x294; GAMEPLAY.md "Outfits") instead of
                           the prologue's sweater a `goto` otherwise keeps
  serve <outdir> [timeout] while the stream plays: when the present detour holds a frame, screenshot the window
                           (shotc.sh, the compositor's picture; shot.sh's Xwayland one as frame_<F>.x.png) to <outdir>/frame_<F>.png (F = current frame - 1) and release it; ends when every armed frame is taken or the
                           stream ends (handler 0xE7F1C0 back to 0)
  dump <raw>               the record ring into a Linux file (+ .count)
  reduce <raw> <out.json> <stream> <shotdir>   one JSON entry per captured frame (below)

Detours (each writes a 512-byte record into a ring, cine_capture.py's layout and decoder for kinds 1-3):
  1 camera   0x455AFD in 0x455910 CinematicHandlerImpl::UpdateCamera (cine_capture.py); also remembers the handler's current
             frame (+0x2C) and the game frame (0xE7F0AC) of the last camera update.
  2 pose     0x4550ED in 0x454BD0 PoseInstance (cine_capture.py).
  3 fov      0x455D49 after 0x5EA1D0 Camera_SetCinematicParamIfMode7 (cine_capture.py).
  4 proj     0x512A6D, the end of 0x5129D0 Matrix_PerspectiveFovLH(out, fovY, aspect, near, far) [O disassembly: m00 =
             1 / (tan(fovY * c) * aspect), m11 = 1 / tan(fovY * c), m22 = far / (far - near), m23 = 1, m32 = near * far /
             (near - far); c = double 0x8413C0]: caller, arguments, the 16 floats written; when called from the scene
             constructor 0x513BE0 cdc::PCScene::PCScene (return 0x513E30, ebx = the scene) also the scene's +0x38 near,
             +0x3C far, +0x40 fov, +0x44 aspect, +0x48 / +0x4C ortho size, +0x50 camera matrix and +0x100 its inverse
             (0x513BE0 computes +0x100 = OrthonormalInverse(+0x50)).
  5 present  0x524F5C in 0x524F20 cdc::PCRenderContext::Present after the swap chain's Present (vtable +0xC) succeeded: the
             last camera update's current frame; if that frame is armed (and not yet taken) the game thread spins here
             (pause loop, ~20 s cap) until `serve` has the screenshot, so the window shows exactly that presented frame.
"""
import json, os, shutil, struct, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cine_capture as cc

D = os.environ.get('OU_WREF_DIR', '.')
WREF_SRC = os.environ.get('WREF_SRC', os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CAVE_FILE = D + '/cineframes_cave.txt'
CODE_BYTES = 0x2000
MAX_FRAMES = 8192  # bitmap bits; the longest stream (300_hel_mother) has 5 405 frames

GAME_FRAME_COUNTER = 0xE7F0AC  # gameTracker +0x24
DEBUG_FLAGS = 0xE7F0A4  # gameTracker +0x1C g_GameTrackerDebugFlags; bit 2 = cutscene step mode (module doc)
CURRENT_HANDLER = 0xE7F1C0  # currentCinematicHandler
GAME_STATE = 0xC59264  # pointer to the game-state buffer: +0x20C current outfit, +0x210 the alternative (LEVEL_SelectPlayerOutfit)
DEVICE_MANAGER = 0xAD75E4  # g_pcDeviceManager: +0x170 aspect x 10000, +0x208 D3DPRESENT_PARAMETERS (BackBufferWidth, Height)
STREAM_TRACKER, STREAM_ENTRIES, STREAM_ENTRY_BYTES = 0xDBAB40, 32, 0xD8  # +0 unit id, +4 state (2 loaded), +8 level (0x5C1B10)
CINEMATIC_PLAY = 0x4ADB50
SCENE_PROJECTION_RETURN = 0x513E30  # PCScene::PCScene's perspective call returns here

HOOK_PROJ, HOOK_PRESENT = 4, 5
# control block offsets (after the code)
C_INDEX, C_PENDING, C_RESULT, C_SLOT, C_MEMBER = 0x0, 0x4, 0x8, 0xC, 0x10
C_LASTCAM, C_LATCH, C_ACK, C_STEPMASK, C_LASTCAM_GF, C_HANDLER, C_TAKEN, C_TIMEOUTS = 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C
C_BITMAP = 0x100


def u32(addr):
    return struct.unpack('<I', cc.read(addr, 4))[0]


def i32(addr):
    return struct.unpack('<i', cc.read(addr, 4))[0]


def w32(addr, v):
    cc.write(addr, struct.pack('<I', v & 0xFFFFFFFF))


def cave():
    c, ctrl, ring = (int(x, 16) for x in open(CAVE_FILE).read().split())
    return c, ctrl, ring


def install():
    alloc = int(cc.wmem('alloc', str(CODE_BYTES + 0x1000 + cc.RING_RECORDS * cc.RECORD_BYTES + 0x1000)).strip(), 16)
    ctrl = alloc + CODE_BYTES
    ring = (ctrl + 0x500 + 0xFFF) & ~0xFFF
    a = lambda off: hex(ctrl + off)
    cam_id, cam_addr, cam_stolen, cam_body = cc.HOOKS[0]
    remember = '''
    mov eax, [esi+0x2c]
    mov ds:[%s], eax
    mov eax, ds:[0xe7f0ac]
    mov ds:[%s], eax
''' % (a(C_LASTCAM), a(C_LASTCAM_GF))
    proj_body = '''
    mov eax, [ebp+4]
    mov [edx+4], eax
    mov [edx+8], ebx
    mov eax, ds:[0xe7f1c0]
    mov [edx+0xc], eax
    mov eax, [ebp+0xc]
    mov [edx+0x40], eax
    mov eax, [ebp+0x10]
    mov [edx+0x44], eax
    mov eax, [ebp+0x14]
    mov [edx+0x48], eax
    mov eax, [ebp+0x18]
    mov [edx+0x4c], eax
    mov esi, [ebp+8]
    lea edi, [edx+0x80]
    mov ecx, 16
    rep movsd
    cmp dword ptr [ebp+4], %(ret)s
    jne 1f
    lea esi, [ebx+0x38]
    lea edi, [edx+0xc0]
    mov ecx, 6
    rep movsd
    lea esi, [ebx+0x50]
    lea edi, [edx+0x100]
    mov ecx, 16
    rep movsd
    lea esi, [ebx+0x100]
    lea edi, [edx+0x140]
    mov ecx, 16
    rep movsd
1:
''' % {'ret': hex(SCENE_PROJECTION_RETURN)}
    present_body = '''
    mov eax, ds:[0xe7f1c0]
    mov [edx+8], eax
    mov ds:[%(handler)s], eax
    mov ecx, ds:[%(lastgf)s]
    mov [edx+0x10], ecx
    mov eax, ds:[%(last)s]
    mov [edx+4], eax
    mov dword ptr [edx+0xc], 0
    cmp eax, 0
    jl 9f
    cmp eax, %(max)d
    jge 9f
    btr dword ptr ds:[%(bitmap)s], eax
    jnc 9f
    mov dword ptr [edx+0xc], 1
    mov dword ptr ds:[%(ack)s], -1
    mov ds:[%(latch)s], eax
    mov ecx, 0x40000000
1:
    pause
    cmp ds:[%(ack)s], eax
    je 2f
    dec ecx
    jnz 1b
    mov dword ptr [edx+0xc], 2
    inc dword ptr ds:[%(timeouts)s]
2:
    inc dword ptr ds:[%(taken)s]
    mov dword ptr ds:[%(latch)s], -1
9:
''' % {'handler': a(C_HANDLER), 'lastgf': a(C_LASTCAM_GF), 'last': a(C_LASTCAM), 'max': MAX_FRAMES, 'bitmap': a(C_BITMAP),
       'ack': a(C_ACK), 'latch': a(C_LATCH), 'taken': a(C_TAKEN), 'timeouts': a(C_TIMEOUTS)}
    call_src = '''
    pushfd
    pushad
    cmp dword ptr ds:[%(pending)s], 1
    jne 9f
    mov eax, ds:[%(stepmask)s]
    or ds:[0xe7f0a4], eax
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
''' % {'pending': a(C_PENDING), 'stepmask': a(C_STEPMASK), 'slot': a(C_SLOT), 'play': hex(CINEMATIC_PLAY), 'result': a(C_RESULT)}
    index = ctrl + C_INDEX
    # (patch address, original bytes, cave code; the cave code ends by jumping back or returning itself)
    hooks = []
    for hook_id, addr, stolen_hex, body in cc.HOOKS:
        hooks.append((addr, bytes.fromhex(stolen_hex), cc.stub(hook_id, (remember if hook_id == cam_id else '') + body, index, ring) + bytes.fromhex(stolen_hex), True))
    proj_orig = bytes.fromhex('d9583c8be55dc3')  # fstp [eax+0x3c]; mov esp, ebp; pop ebp; ret
    hooks.append((0x512A6D, proj_orig, proj_orig[:3] + cc.stub(HOOK_PROJ, proj_body, index, ring) + proj_orig[3:], False))
    present_orig = bytes.fromhex('b801000000c20c00')  # mov eax, 1; ret 0xc
    hooks.append((0x524F5C, present_orig[:5], cc.stub(HOOK_PRESENT, present_body, index, ring) + present_orig, False))
    frame_orig = bytes.fromhex('834624015ec3')  # add dword [esi+0x24], 1; pop esi; ret
    hooks.append((0x5E003F, frame_orig, frame_orig[:4] + cc.assemble(call_src) + frame_orig[4:], False))
    code, patches = bytearray(), []
    for addr, orig, body, jump_back in hooks:
        if cc.read(addr, len(orig)) != orig:
            sys.exit('unexpected bytes at %X (already hooked?)' % addr)
        start = alloc + len(code)
        b = body
        if jump_back:
            b += b'\xE9' + struct.pack('<i', addr + len(orig) - (start + len(b) + 5))
        code += b
        patches.append((addr, len(orig), start))
    assert len(code) <= CODE_BYTES, len(code)
    cc.write(alloc, bytes(code))
    cc.write(ctrl, b'\0' * C_BITMAP)
    cc.write(ctrl + C_BITMAP, b'\0' * (MAX_FRAMES // 8))
    for off in (C_LASTCAM, C_LATCH, C_ACK):
        w32(ctrl + off, -1)
    w32(ctrl + C_SLOT, ctrl + C_MEMBER)
    for addr, n, start in patches:
        cc.write(addr, (b'\xE9' + struct.pack('<i', start - (addr + 5))).ljust(n, b'\x90'), suspended=True)
    open(CAVE_FILE, 'w').write('%X %X %X\n' % (alloc, ctrl, ring))
    print('cave %X control %X ring %X code %d bytes' % (alloc, ctrl, ring, len(code)))


def unit_outfit():
    state = u32(GAME_STATE)
    before = struct.unpack('<HH', cc.read(state + 0x20C, 2) + cc.read(state + 0x210, 2))
    cc.write(state + 0x20C, b'\0\0')
    cc.write(state + 0x210, b'\0\0')
    print('outfit override %d / %d -> 0' % before)


def step(on):
    v = u32(DEBUG_FLAGS)
    w32(DEBUG_FLAGS, (v | 4) if on else (v & ~4))
    _, ctrl, _ = cave()
    w32(ctrl + C_STEPMASK, 4 if on else 0)
    print('debug flags %08x -> %08x' % (v, u32(DEBUG_FLAGS)))


def arm(frames):
    _, ctrl, _ = cave()
    bits = bytearray(cc.read(ctrl + C_BITMAP, MAX_FRAMES // 8))
    for f in frames:
        if not 0 <= f < MAX_FRAMES - 1:
            sys.exit('frame %d out of range' % f)
        f += 1  # the handler's current frame while stream frame f is drawn
        bits[f >> 3] |= 1 << (f & 7)
    cc.write(ctrl + C_BITMAP, bytes(bits))
    print('armed', len(frames), 'frames')


def cstring(addr, n=96):
    return cc.read(addr, n).split(b'\0')[0].decode('latin-1')


def play(unit_id, stream):
    tracker = b''.join(cc.read(STREAM_TRACKER + o, min(0x1000, STREAM_ENTRIES * STREAM_ENTRY_BYTES - o))
                       for o in range(0, STREAM_ENTRIES * STREAM_ENTRY_BYTES, 0x1000))
    def table_of(lvl):
        data = u32(lvl + 0x70)
        count, table = u32(data + 0x1DC), u32(data + 0x288)
        return [cstring(u32(table + 4 * i)) for i in range(count)]
    loaded = []
    for e in range(STREAM_ENTRIES):
        uid, state, lvl = struct.unpack_from('<IBxxxI', tracker, e * STREAM_ENTRY_BYTES)
        if state == 2 and lvl:
            loaded.append((uid, lvl))
    if not any(uid == unit_id for uid, _ in loaded):
        sys.exit('unit %d is not loaded' % unit_id)
    # the stream's own unit first; else any loaded unit whose table names it (310_hel_saved: in l7_yggdrasil_hall01/02's
    # tables, its marker in l7_yggdrasil)
    for uid, lvl in sorted(loaded, key=lambda t: t[0] != unit_id):
        names = table_of(lvl)
        hits = [i for i, n in enumerate(names) if n.replace('\\', '/').lower().rsplit('/', 1)[-1] == stream.lower()]
        if uid == unit_id or len(hits) == 1:
            print('unit %d level %08x cinematics %s' % (uid, lvl, names))
        if len(hits) == 1 or (uid == unit_id and os.environ.get('CINE_INDEX')):
            unit_id = uid
            break
    if os.environ.get('CINE_INDEX'):  # l2_maproom: index 1 (100_tha_thor in the table) plays 095_tha_powerup [O run]
        hits = [int(os.environ['CINE_INDEX'])]
    if len(hits) != 1:
        sys.exit('stream %s not (uniquely) in a loaded unit table' % stream)
    _, ctrl, _ = cave()
    cc.write(ctrl + C_MEMBER, struct.pack('<III', hits[0], 0, unit_id))
    w32(ctrl + C_PENDING, 1)
    for _ in range(100):
        if u32(ctrl + C_PENDING) == 0:
            print('Cinematic_Play(index %d, unit %d) -> %d' % (hits[0], unit_id, u32(ctrl + C_RESULT)))
            return
        time.sleep(0.2)
    sys.exit('the game thread did not run the call')


def png_size(path):
    with open(path, 'rb') as f:
        h = f.read(24)
    return struct.unpack('>II', h[16:24]) if h[:8] == b'\x89PNG\r\n\x1a\n' else None


def blank(path):
    """True when the image is all black (ImageMagick's max channel value is 0)."""
    out = subprocess.run(['magick', path, '-format', '%[max]', 'info:'], capture_output=True, text=True).stdout.strip()
    return out == '0' if out else None


PLAYER_INSTANCE = 0xE7F094  # g_PlayerInstance; instance +0xE0 = its unit id (the one 0x457100 compares the markers with)


def anchor(handler):
    """0x457100 CinematicHandlerImpl::DecodeFrames (cmp at 0x457671) applies a marker's origin only when the marker's unit id
    (handler +0x3C list of 12-byte {unit id, intro id, channel base}, +0x38 count) is the player's (*0xE7F094 +0xE0);
    with no match the stream plays at raw coordinates (handler +0x80 origin stays identity)."""
    player_unit = u32(u32(PLAYER_INSTANCE) + 0xE0)
    markers = []
    lst = u32(handler + 0x3C)
    for i in range(min(u32(handler + 0x38), 8)):
        unit, intro, channel = struct.unpack('<III', cc.read(lst + 12 * i, 12))
        markers.append({'unitId': unit, 'intro': intro, 'channel': channel})
    origin = struct.unpack('<16f', cc.read(handler + 0x80, 64))
    return {'handler': '%08x' % handler, 'playerUnitId': player_unit, 'markers': markers,
            'anchored': any(m['unitId'] == player_unit for m in markers), 'originTranslation': [round(v, 2) for v in origin[12:15]]}


def serve(outdir, timeout):
    os.makedirs(outdir, exist_ok=True)
    _, ctrl, _ = cave()
    settle = float(os.environ.get('SETTLE', '0.5'))
    start, seen_handler, taken, last_handler = time.time(), False, 0, 0
    log = open(outdir + '/serve.log', 'a')
    while time.time() - start < timeout:
        blk = cc.read(ctrl, C_BITMAP + MAX_FRAMES // 8)
        latch, handler = struct.unpack_from('<i', blk, C_LATCH)[0], struct.unpack_from('<I', blk, C_HANDLER)[0]
        if handler and handler != last_handler:  # the stream's start: record whether its marker origin applies
            last_handler = handler
            time.sleep(0.2)  # let the first DecodeFrames run
            try:
                info = anchor(handler)
            except (struct.error, OSError) as e:  # the handler can be gone already (a stream that ends after 2 frames)
                info = None
                print('anchor: handler %08x unreadable (%s)' % (handler, e), file=log, flush=True)
            if info:
                json.dump(info, open('%s/anchor-%s.json' % (outdir, info['handler']), 'w'), indent=1)
                print('anchor:', json.dumps(info), file=log, flush=True)
                print('anchor: player unit %s, marker units %s, %s' % (info['playerUnitId'], [m['unitId'] for m in info['markers']],
                                                                       'anchored' if info['anchored'] else 'NOT ANCHORED (raw coordinates)'), flush=True)
        seen_handler |= handler != 0
        if latch >= 0:
            time.sleep(settle)  # DXVK hands the presented image to the compositor on its own thread
            png = '%s/frame_%04d.png' % (outdir, latch - 1)
            # the compositor's picture (shotc.sh); the Xwayland window's (shot.sh) can be an older frame, kept as .x.png
            subprocess.run([WREF_SRC + '/shotc.sh', png], check=False)
            for _ in range(3):  # a compositor grab was all black now and then (220 frame 717, 060 frame 403; a re-run showed the picture)
                if not os.path.exists(png) or blank(png) is False:
                    break
                time.sleep(1)
                subprocess.run([WREF_SRC + '/shotc.sh', png], check=False)
            subprocess.run([WREF_SRC + '/shot.sh', png[:-4] + '.x.png'], check=False)
            if not os.path.exists(png):
                shutil.copy(png[:-4] + '.x.png', png)
            w32(ctrl + C_ACK, latch)
            taken += 1
            print('frame', latch - 1, png, png_size(png) if os.path.exists(png) else 'no shot', file=log, flush=True)
            print('frame', latch - 1, flush=True)
            continue
        if not any(blk[C_BITMAP:]):
            time.sleep(0.3)  # the present detour clears the bit a few instructions before it sets the latch
            if struct.unpack('<i', cc.read(ctrl + C_LATCH, 4))[0] >= 0:
                continue
            print('all armed frames taken', file=log, flush=True)
            break
        if seen_handler and handler == 0 and not os.environ.get('SERVE_KEEP'):  # SERVE_KEEP=1: a unit chains streams (l2_maproom: 095 before 100)
            left = [i - 1 for i in range(MAX_FRAMES) if blk[C_BITMAP + (i >> 3)] >> (i & 7) & 1]
            print('stream ended; not reached:', left, file=log, flush=True)
            print('stream ended; not reached:', left)
            break
        time.sleep(0.05)
    blk = cc.read(ctrl, 0x40)
    print('taken %d, hook count %d, timeouts %d' % (taken, struct.unpack_from('<I', blk, C_TAKEN)[0],
                                                               struct.unpack_from('<I', blk, C_TIMEOUTS)[0]))


def dump(path):
    _, ctrl, ring = cave()
    cc.dump_ring(path, ctrl + C_INDEX, ring)


def decode(r, k):
    rec = cc.decode(r, k)
    if rec:
        return rec
    hook_id, a, b, c = struct.unpack_from('<IIII', r, 0)
    game_frame = struct.unpack_from('<I', r, 0x20)[0]
    if hook_id == HOOK_PROJ:
        rec = {'seq': k, 'gameFrame': game_frame, 'kind': 'proj', 'caller': '%08x' % a, 'handler': '%08x' % c,
               'fov': cc.floats(r, 0x40, 1)[0], 'aspect': cc.floats(r, 0x44, 1)[0], 'near': cc.floats(r, 0x48, 1)[0],
               'far': cc.floats(r, 0x4C, 1)[0], 'matrix': cc.floats(r, 0x80, 16)}
        if a == SCENE_PROJECTION_RETURN:
            n, f, fov, asp, ow, oh = cc.floats(r, 0xC0, 6)
            rec['scene'] = {'address': '%08x' % b, 'near': n, 'far': f, 'fov': fov, 'aspect': asp, 'orthoWidth': ow, 'orthoHeight': oh,
                            'cameraMatrix': cc.floats(r, 0x100, 16), 'viewMatrix': cc.floats(r, 0x140, 16)}
        return rec
    if hook_id == HOOK_PRESENT:
        return {'seq': k, 'gameFrame': game_frame, 'kind': 'present', 'lastCameraFrame': struct.unpack('<i', struct.pack('<I', a))[0],
                'handler': '%08x' % b, 'held': c, 'lastCameraGameFrame': struct.unpack_from('<I', r, 0x10)[0]}
    return None


def rnd(v):
    return [float('%.9g' % x) for x in v]


def reduce(raw_path, out_path, stream, shotdir):
    recs, total = cc.records(raw_path, decode)
    frames, last = [], {}
    window = []  # records since the previous present
    for r in recs:
        if r['kind'] != 'present':
            last[r['kind']] = r
            window.append(r)
            continue
        if r['held'] and 'camera' in last:
            cam, fov = last['camera'], last.get('fov')
            world = cam['world']
            projs = [p for p in window if p['kind'] == 'proj']
            png = '%s/frame_%04d.png' % (shotdir, r['lastCameraFrame'] - 1)
            frames.append({
                # the stream position on screen: current frame - 1, plus the fraction unless the frame is held (cutHold)
                'frame': r['lastCameraFrame'] - 1,
                'shownPosition': r['lastCameraFrame'] - 1 + (0 if cam['cutHold'] else cam['fraction']), 'png': os.path.basename(png) if os.path.exists(png) else None,
                'pngSize': png_size(png) if os.path.exists(png) else None, 'heldOk': r['held'] == 1,
                'presentGameFrame': r['gameFrame'], 'cameraGameFrame': cam['gameFrame'],
                'framePosition': cam['framePosition'], 'currentFrame': cam['currentFrame'], 'fraction': cam['fraction'],
                'cutHold': cam['cutHold'], 'activeCameraChannel': cam['activeCameraChannel'],
                'origin': rnd(cam['origin']), 'streamTransform': rnd(cam['streamTransform']), 'world': rnd(world),
                'cameraPosition': rnd(world[12:15]), 'forward': rnd(world[4:7]), 'up': rnd(world[8:11]),
                'horizontalFov': fov and fov['horizontalFov'], 'verticalFov': fov and fov['verticalFov'],
                'deviceAspect': fov and fov['aspectTimes10000'] / 10000,
                # main: scenes drawn with the cinematic vertical FOV (several per frame); others [I]: a monitor view (fov 30° in 080)
                'sceneProjections': [{'main': bool(fov) and abs(p['fov'] - fov['verticalFov']) < 1e-6, 'caller': p['caller'], 'fov': p['fov'], 'aspect': p['aspect'], 'near': p['near'], 'far': p['far'],
                                      'projection': rnd(p['matrix']), 'scene': p.get('scene')} for p in projs if 'scene' in p],
                'otherProjections': [{'caller': p['caller'], 'fov': p['fov'], 'aspect': p['aspect'], 'near': p['near'], 'far': p['far']}
                                     for p in projs if 'scene' not in p],
                'actors': [{'uniqueId': p['uniqueId'], 'intro': p['trackIntro'], 'bone0': rnd(p['boneMatrices'][0])}
                           for p in window if p['kind'] == 'pose'],
            })
        window = []
    info = {}
    if os.path.exists(shotdir + '/device.json'):
        info = json.load(open(shotdir + '/device.json'))
    json.dump({'stream': stream, 'records': total, 'device': info, 'frames': frames}, open(out_path, 'w'), indent=1)
    print(stream, 'frames', len(frames), [f['frame'] for f in frames])


def device(out):
    dm = u32(DEVICE_MANAGER)
    w, h = struct.unpack('<II', cc.read(dm + 0x208, 8))
    info = {'backBufferWidth': w, 'backBufferHeight': h, 'aspectTimes10000': i32(dm + 0x170), 'debugFlags': '%08x' % u32(DEBUG_FLAGS)}
    json.dump(info, open(out, 'w'))
    print(info)


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'install': install()
    elif cmd == 'step': step(sys.argv[2] == 'on')
    elif cmd == 'unit-outfit': unit_outfit()
    elif cmd == 'arm': arm([int(x) for x in sys.argv[2].split(',') if x])
    elif cmd == 'play': play(int(sys.argv[2]), sys.argv[3])
    elif cmd == 'serve': serve(sys.argv[2], float(sys.argv[3]) if len(sys.argv) > 3 else 900)
    elif cmd == 'dump': dump(sys.argv[2])
    elif cmd == 'device': device(sys.argv[2])
    elif cmd == 'reduce': reduce(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5])
    else: sys.exit(__doc__)
