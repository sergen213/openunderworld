# Audio formats: IMA ADPCM, FSB4, DRM Wave sections, `.mul` MultiplexStream, music

Labels: **[V-data]** observed in the retail GOG data; **[V-exe]** read in the tru.exe decompilation;
**[S]** from a third-party source; **[I]** inference; **[U]** unknown.
Code: `src/audio/Audio.{hpp,cpp}` (decoders), `src/audio/Mus.cpp` (`.mus` parser + stem-gain
sequencer), `src/audio/Mixer.{hpp,cpp}` (SDL3 mixer) and `tools/ou-audio` (CLI).

**Endianness:** little-endian for FSB4, Wave sections, `.mul` headers/packets and the `.mus` header / tables [V-data];
exceptions: `.mus` event delta times are MIDI-style variable-length quantities (7 bits per byte, most significant group
first), and the loop-break target is a 24-bit little-endian offset (§5.2).

## 0. Where audio lives

| Container | Count | Content |
|---|---|---|
| DRM section type 6 (Wave) | 41 243 sections in 1060 DRMs | Sound effects and short speech. Each section is a 16-byte header plus a one-sample FSB4 bank (§2, §3) |
| `.mul` bigfile records | 5835 | MultiplexStream (§4). Voice lines are 1029 names × language dubs. Also music stems, cinematic audio and long event sounds |
| `.sam` bigfile records (`FSB4` magic) | 75 | Music sample banks. In every retail record the bank holds a 64-sample placeholder, `temp.wav` (§5) |
| `.mus` bigfile records (`Mus!` magic) | 75 | Music scripts (§5) |
| `!WAR` | 270 | Not audio: cdc RAW images such as loading screens ([CONTAINERS](CONTAINERS.md)) |

`ou-audio scan` decodes every one of these without failure:

| Kind | Decoded | Failed | Decoded length |
|---|---|---|---|
| MUL | 5835 | 0 | 39 446 s |
| FSB4 | 75 | 0 | 0.1 s |
| Wave | 41 243 | 0 | 48 396 s |

Counts are [V-data], from `ou-audio scan "<game>"` (bigfile.000 + patch.000).

## 1. IMA ADPCM blocks

All TRU PC audio is mono 4-bit IMA ADPCM in 36-byte blocks of 64 samples [V-data]:

```
s16 sample      // first output sample
u8  stepIndex   // 0..88
u8  reserved    // 0
u8  nibbles[32] // low nibble first
```

The two decoders in TRU differ:

- **`.mul` streams: tru.exe's own decoder** [V-exe]. Table setup is at `0x595670` Audio_InitMulDecoderTables and the MMX
  decoder at `0x5957A0` MUL_DecodeAdpcmBlock.
  - Output 0 is the header sample.
  - Nibble 0 is skipped: it is masked out and does not move the step index.
  - Nibbles 1–63 produce outputs 1–63.
  - The step table is the standard 89-entry IMA table (`0x8A9588` kImaStepTable), clamped to 0x1FFF and multiplied by 4.
  - `delta = pmulhw(step*4, op[nibble])`, i.e. `(step*4*op) >> 16`, with
    `op = (bit0 ? 0x1800 : 0x800) + (bit1 ? 0x2000 : 0) + (bit2 ? 0x4000 : 0)`, negated when bit3 is set.
  - Samples are summed with saturating adds (`paddsw`). The step index moves by the standard IMA
    index table (`0x8A9548` kImaIndexTable) and is clamped to 0..88.
  - vgmstream's `decode_cd_ima` describes the same thing [S].
- **FSB4 samples: FMOD Xbox-IMA layout** [I].
  - Output 0 is the header sample. Nibbles 0–62 then expand with the standard IMA arithmetic; nibble 63 is unused.
  - Basis: FMOD Ex is linked into the exe (`FMOD::DSPCodecADPCM` RTTI), and vgmstream decodes FSB4 IMA this way [S].
  - We did not trace the statically linked FMOD decoder itself [U].

Evidence that the decoders are right [V-data]:

- Decoded voice shows clean speech spectrograms (§7).
- Across the 64-sample block boundaries the mean |Δsample| is the same as inside blocks: 0.0076 vs
  0.0075 for `sc_04_01_answer`. The header resets the state at every block, so a wrong variant would
  show steps at the boundaries.
- There is no low-frequency drift: the energy below 20 Hz is 0.00 in the voice lines and in the music.

## 2. FSB4 bank (FMOD Ex)

```
0x00 "FSB4"
0x04 s32 numSamples
0x08 s32 sampleHeadersSize
0x0C s32 dataSize
0x10 u32 version             // 0x40000 everywhere [V-data]
0x14 u32 mode                // 0x22 everywhere: BASICHEADERS (0x2) | 0x20 (vgmstream: MPEG_PADDED; meaning here [U])
0x18 u8  zero[8]
0x20 u8  hash[16]
0x30 sample headers, then sample data (each sample's dataSize bytes follow the previous one's)
```

Sample header, 0x50 bytes in every retail bank (the u16 `size` allows more) [V-data]:

```
0x00 u16 size; char name[30]
0x20 u32 numSamples, dataSize, loopStart, loopEnd, mode
0x34 s32 defaultRate; u16 defVol, defPan, defPri, numChannels
0x40 f32 minDistance (1.0), maxDistance (10000.0); s32 varFreq; u16 varVol; s16 varPan
```

- With BASICHEADERS, samples after the first have only an 8-byte header
  `{numSamples, dataSize}` [S]. The parser supports this, but every retail bank has one sample.
- `dataSize` is rounded up to 16 bytes. For example, 49 536 samples = 774 blocks = 27 864 bytes,
  stored as 27 872 [V-data].
- Mode flags: 0x400020 (IMA ADPCM | MONO) in 41 101 Waves and all 75 `.sam`. 0x80404020 adds
  0x4000 and 0x80000000 (FSOUND sync-point flags per vgmstream [S]) in 142 Waves [V-data].
- Those 142 decode like the rest, and their data starts with a normal IMA block header. No sync-point
  data is visible in the 0x50-byte header [V-data]. Where any sync points are stored is [U].
- `defaultRate` is 44100, 48000, 32000 or 8000, and often disagrees with the Wave header rate.
  tru.exe plays the Wave at `defaultRate`, not the header rate (§3) [V-exe].

## 3. DRM Wave section (type 6)

```
0x00 u32 sampleRate   // e.g. 22050, 28000, 32000, 44100, 44098 ... (11025–48000)
0x04 u32 loopStart    // frames
0x08 u32 loopEnd      // frames, exclusive [I]; 0 = no loop points
0x0C u32 unknown      // 10 or 100 in every section; tru.exe keeps only the low byte
0x10 FSB4 bank with exactly one sample
```

tru.exe evidence [V-exe]:

- The `cdc::WaveSection` loader (`0x592A50` cdc::WaveSection::LoadData) first collects the 16-byte header. It stores the size
  minus 16, `loopStart`, `loopEnd` and `sampleRate` in the new wave object. A rate of 0 is replaced
  by a default (`0xCC9F90` g_DefaultSampleRate).
- It copies byte 0x0C into the wave slot at +0x0C byte0C.
- `Wave_Find` (`0x584300`) indexes the slots by section id, below `CDC_MAX_WAVES` = 0x1400. A sound
  id is therefore the Wave section id.

The header `sampleRate` is **not** the playback rate [V-exe]. `0x586A20` passes it as
`defaultfrequency` in the FMOD `createSound` extended info, but FMOD ignores that for an FSB4 bank.
`0x58BFC0` (play a Wave) and `FMOD::Channel::setFrequency` (`0x7B9C8E`) were logged under Wine while
Lara jumped and hung. `B_LARA_JMS_10` (header 22050, FSB 44100) was set to 45 184 Hz and
`B_LARA_JMS_05` to 45 133 Hz, which is 44100 with the ±0.5 semitone variance. `gea_rattle` and
`grn_rattle` (header 32000, FSB 48000) were set to 46–54 kHz. A 22050 playback rate would have shown
about 22 kHz. So every Wave plays at its FSB `defaultRate` times 2^(semitones/12). The 220 Waves whose
header says 22050 but whose FSB says 44100 are Lara's voice efforts (`B_LARA_HWR_S`, `B_LARA_LWR_S`,
`B_LARA_JMS`, `B_LARA_JMS_land`, `B_LARA_JMM`, `B_LARA_JMM_land`, `B_L_GRUNT_B`, `B_L_GRUNT_D`,
`IMP_grunt`), the scuba breaths and `SWO_low_a`. Playing them at the header rate put them one octave
low (deep, masculine voice) and twice as long.

Loop points [V-data]:

- 1072 sections have `loopEnd != 0`.
- In all 1072, `loopStart < loopEnd <= numSamples`, and the values are 64-sample block multiples.
- Example: `lara.drm` 0x43 `UI_binoc_zoom_01` 11072..19840 of 27328.

## 4. `.mul` MultiplexStream

The language variant is chosen by spec mask like any other record ([CONTAINERS §1](CONTAINERS.md)).
Each language variant has its own rate, length and subtitle block [V-data].

### 4.1 Header (0x800 bytes, little-endian)

| Offset | Type | Field | Notes |
|---|---|---|---|
| 0x00 | u32 | sampleRate | 31874–48011; voice lines are odd values (e.g. 44020, 44053) [V-data] |
| 0x04 | s32 | loopStart | frame; −1 = no loop (5739 records); 0 for music stems |
| 0x08 | u32 | numSamples | frames per channel; 20 records hold 256 fewer (§4.4) |
| 0x0C | u32 | channels | 1 (5260), 2 (524), 4 (40), 6 (11) |
| 0x10–0x1C | | 0 | |
| 0x20 | u32 | hasCinematic | 1 in 205 cinstream records |
| 0x24 | u32 | hasSubtitles | 1 in 2485 voice lines + 193 cinematics |
| 0x2C | u32 | loopStartFileOffset | file offset of the packet holding loopStart (0x800 for music; 0x15000 in `naga_combat_loop_with_intro(1)`) |
| 0x30 | u32 | ? | 3 in the naga loop file, 0 elsewhere seen [U] |
| 0x34 | u32 | ? | 0 [U] |
| 0x38 | f32 | mediaLength | length in 30 Hz frames: 3923 for 5 767 168 samples at 44.1 kHz [V-data] |
| 0x3C | f32[12] | volLeft | mono: [1]; stereo: [1,0]; 4 ch: [1,0,1,0]; 6 ch: [1,0,1,0,1,0] |
| 0x6C | f32[12] | volRight | mono: [1]; stereo: [0,1]; 4 ch: [0,1,0,1] |
| 0x9C | u32[12] | loopStartSamplesToSkip? | name from the TR7 `STRHEADER` [S]; not checked |

This is TR7's `STRHEADER` (cdcEngine `game/pc/snd/MultiplexStream.h`) with one extra u32 at 0x34.
That shifts `mediaLength` to 0x38 and the volume arrays to 0x3C / 0x6C [V-data, S]. vgmstream `mul.c`
reads the same four leading fields [S].

### 4.2 Packets

From 0x800 to the end of the file:

```
u32 type   // 0 sound, 1 cinematic, 2 / 3 padding
u32 size   // payload bytes after this 16-byte header
u32 startSample   // sound packets: first frame (per channel) of this packet
u32 0
```

- **Sound (0).** The payload is `{u32 dataSize, 12 bytes 0}` followed by `dataSize` bytes of IMA
  blocks: `dataSize / channels` bytes for channel 0, then channel 1, and so on.
  - Packets alternate between 20 and 24 blocks (1280/1536 frames), about one 30 Hz frame each.
  - Packet `startSample` always equals the running frame count. `decodeMul` checks this.
  - TR7 has the same packet framing (`ProcessStream`) [S]. tru.exe streams `"%s%s.mul"` (`0x58AA40` MultiplexStream_OpenMulDrm)
    through `cdc::MultiplexStreamImpl` [V-exe].
- **Cinematic (1).** The concatenated payloads form the CINE stream. The first one starts with:
  - bytes `"ENIC"`, then `u32 version` = 9, `u32 headerSize`, then the header;
  - frames follow from offset `8 + headerSize`.
  - Frame layout: `{u32 size, u32 frameIndex, …}`.
  - Voice lines have `headerSize` = 0x60 with an all-zero header and frames
    `{u32 size, u32 frameIndex, u32 textLength, text, padding}`. Padding makes `4 + size` a multiple
    of 16.
  - Frame 0 carries the text. Every later frame is `{12, n, 0, 0}`, one per 30 Hz frame [V-data,
    all 2485].
  - cinstream files carry scene channels in their frames. `ou_audio` flags them (`sceneFrames`) and
    leaves them to `src/cine` ([CINEMATICS.md](CINEMATICS.md)).
- **Padding.** Type 3 appears once: 1456 bytes in `naga_combat_loop_with_intro(1).mul`, ending
  exactly at the 0x15000 loop packet. Type 2 is TR7's `kPaddingPacket` [S]; it is not seen in TRU.

### 4.3 Subtitles (voice lines)

The text is `"<lang>\r<line>\r<lang>\r<line>\r…"`.

- Language numbers are tru.exe language indices (`locale::Language`): 0 EN, 1 FR, 2 DE, 3 IT, 4 ES,
  7 PL, 9 RU, 10 CS, 11 NL, 12 HU [V-data].
- Every one of the 2485 blocks parses as number/text pairs [V-data].
- Cross-check: the English line of `pc-w\audio\streams\vo\lara\sc_04_01_answer.mul`,
  `"I need to find an ancient Mayan Ball Court."` (quotes included), is a NUL-terminated string in
  the English `locals.bin` [V-data]. The test `AudioReal.SubtitleMatchesLocals` checks this.

### 4.4 Length quirk

20 records end 256 frames (4 blocks) short of `numSamples`, and the file ends exactly at the last
packet [V-data]. Examples:

- `vo\enemy\merc\b_m10_gat_g_0{1,2,4,6,7}.mul`
- some language variants of `sc_02_11_answer`, `sc_03_08_answer`

`decodeMul` returns the frames that are present. A packet that runs past the end of the file still
throws.

## 5. Music: `.mus` + `.sam` + `.mul`

`0x58BD50` MusicPlayer_LoadTrackFiles builds `<music dir>\<name>\<name>` + `.mus`, `.sam` and `.mul`. It requires all three,
otherwise it reports "Cannot load music files for the '%s' music! Please rebuild music." [V-exe].

- **`.mul`**: the music audio.
  - 4 or 6 channels form stereo stem pairs. volLeft/volRight route even channels left and odd channels
    right [V-data].
  - Music stems loop from frame 0 (`loopStart = 0`, `loopStartFileOffset = 0x800`).
  - `l4_pool_mus_01` has 4 channels, 5 767 168 frames (130.8 s) and two stems of similar level
    (RMS 0.30 and 0.33 over the first 30 s).
- **`.sam`**: an FSB4 bank. In all 75 retail records it holds one 64-sample silent `temp.wav` [V-data].
  It is apparently the instrument sample bank of a build where no instrument samples were used [I].
- **`.mus` (`Mus!`)**: an AAD-style (Crystal Dynamics' sequencer lineage [I]) instrument bank plus
  one MIDI-like sequence whose meta events set the `.mul` stem gains from global music variables.
  `parseMus` / `MusSequencer` (§6). Survey of all 75 retail files below.

### 5.1 `.mus` layout [V-data, V-exe]

All offsets are file offsets; slot load `0x580E20` Music_LoadMusIntoSlot relocates them in place.

| Offset | Type | Field |
|---|---|---|
| 0x00 | char[4] | `"Mus!"` |
| 0x04 | u32 | 0x2560 in all 75 = first sequence offset − 8 [I]; unused by `0x580E20` Music_LoadMusIntoSlot |
| 0x08 | u32 | version. `0x580E20` Music_LoadMusIntoSlot only warns "The musicfile %s has an incorrect version! (rebuild music)" if ≠ 0x114; all 75 are 0x114. `parseMus` throws on other values |
| 0x0C–0x17 | u32×3 | 0 in all 75 [U] |
| 0x18 | u32 | sequence count (1 in all 75) |
| 0x1C | u32 | stem count (1–3; 137 in total) |
| 0x20 | u32 | BPM of the stream clock (§5.3): 120 in all 75 (= the stems' 500 ms/beat; the sequence tempo says 100) |
| 0x24 | u32 | offset of the stem records (0x58 bytes each) |
| 0x28 / 0x2C | u32 | label count (11–20) / offset of the label table (u32 track offsets) |
| 0x30 / 0x34 / 0x38 | u32 | sample / tone / program counts (4 / 52 / 50 in all 75) |
| 0x3C | {u32 id, u32 offset}×n | sequence table (id 0 in all 75) |
| then | u32×tones, u32×programs | tone and program offsets; the 0x34-byte sample records follow |

- **Instrument bank** (used by the note-on path `0x5930A0` Music_ChannelNoteOnPlay):
  - Sample (0x34): `name[0x14]` (NUL optional, uninitialised bytes after it), +0x14 offset and
    +0x1C size in the `.sam` bank (loaded by `0x588DF0` Music_LoadSamBankSamples), +0x30 runtimePtr runtime pointer.
  - Tone (0x18 + 0x68·n): `name[0x14]`, u32 layer count, layers of 0x68 bytes; layer +0x40
    `{keyLo, keyHi, velLo, velHi}`, +0x44 sampleIndex sample index. The other layer bytes are envelope/pitch
    floats [U].
  - Program (0x20 + 0xC·n): `name[0x14]`, +0x14 bank, +0x18 program, +0x1C zoneCount zone count; zone =
    `{s32 (−1 in all 75) [U], keyLo, keyHi, velLo, velHi, u32 tone index}`. Channel bank/program
    (channel bytes 0x111/0x110) select the program.
  - The bank bytes (0x3C–0x2568) are identical in all 75 files, and no file has a channel
    (note) event, so the bank is unused in retail [V-data]; this matches the placeholder `.sam`.
- **Stem** (0x58, one per `.mul` channel group): +0x00 sampleRate sample rate, +0x08 channels, +0x10 frames,
  +0x14 smallId small id (10–24) [U], +0x18 msPerBeat milliseconds per beat (fade time unit), +0x1C volume, +0x20
  fade gain, +0x24 fadeTarget/+0x28 fadeRate/+0x2C fadeSecondsLeft/+0x30 fadeActive fade target/rate/seconds left/active, +0x34 muteGain mute gain, +0x38
  mute ramp step, +0x3C pan, +0x40 panFade–+0x4C pan fade, +0x50 runtimeChannel runtime channel pointer. +0x04 and +0x0C
  hold uninitialised build-tool bytes in a few files.
  - In all 137 stems: channels 2, 500 ms/beat, volume = fade = mute = 1.0, pan 0.5.
  - In 74 of 75 files Σ stem channels = `.mul` channels and frames/rate equal the `.mul`
    numSamples/rate. `l1_intro` says 2 513 664 frames against 2 514 944 in the `.mul`.
  - The `.mus` encodes no stream loop points. The `.mul` loops from frame 0 (§4); no retail script
    uses the loop meta commands.
- **Sequence** (`0x588F10` Music_StartSequence): `"QSMa"`, u32 tempo (µs per quarter note), u16 PPQN, u16 [U], u16
  track count, u16, u32 track offsets relative to the sequence. All 75: tempo 600 000 (100 BPM),
  480 PPQN, +0x0A format = 0x0106, one track.
- **Track events** (`0x594520` MusicSeq_ProcessTracks): VLQ delta ticks, optional status byte (running status), then
  - 0x8n/0x9n/0xAn/0xBn/0xEn: 2 data bytes; 0xCn/0xDn: 1. The usual MIDI channel messages
    (note off/on → `0x580450` MusicSeq_NoteOff/`0x593C40` MusicSeq_NoteOn, program → channel byte 0x110, pitch bend, ...).
  - 0xF0: VLQ length + data, skipped.
  - 0xFF: `{u8 cmd, u8 len, data}` dispatched through the 256-entry table at `0x8A7B10` kMusMetaHandlerTable
    (`0x580F80` MusSeq_DispatchMeta). Any other 0xF1–0xFE status makes the exe parse garbage; `parseMus` throws.
  - A track ends at meta 0x44. Labels and jumps address byte offsets from the track start.

### 5.2 Meta commands [V-exe; names of slot/channel commands [I]]

Operands `a0 a1 a2 …`; `var[x]` = global music variable byte array at `0xCCB560` g_MusicVariables (256 bytes).
A taken jump sets track flag 4, which ends that track's processing for the frame, so the polling
loops in the scripts re-evaluate their variables once per frame.

| Cmd | Handler | Meaning |
|---|---|---|
| 0x00 / 0x01 / 0x02 | 0x5810D0 / 0x5810F0 / 0x591E10 | select channel (a0 − 1) / select slot (0x7F = own) / assign sequence |
| 0x05 / 0x06 / 0x07 | 0x581120 / 0x581170 MusicMeta_SetSlotTempoFromSequence / 0x5811C0 | slot ms/beat = 24-bit µs / 1000 / tempo of sequence id a0 / ms/beat × 100 / a0 |
| 0x08, 0x0B / 0x09 / 0x0A | 0x581210 / 0x591E60 / 0x5811F0 | start / stop / pause slot [I] |
| 0x0E / 0x0F | 0x581250 / 0x581290 | slot volume / pan = a0 / 127 |
| 0x10 / 0x11 | 0x5812C0 / 0x5812F0 | channel volume / pan byte |
| 0x12–0x15, 0x4B–0x4D | 0x581300 … 0x5813F0, 0x581CE0 … 0x581DC0 MusicMeta_ApplyDeferredMuteMask | channel mute/unmute (single, 16-bit mask, deferred mask) |
| 0x16–0x19 | 0x581510 … 0x5815A0 | channel / slot volume or pan fade |
| 0x1A, 0x1C–0x1E | 0x5815D0 … 0x581620 | channel byte 0x80, 0x88, flag 2 set/clear |
| 0x22–0x29, 0x2C | 0x581630 … 0x581860 | copy slot/channel state into `var[a0]` |
| 0x2E / 0x2F / 0x30 | 0x5818B0 / 0x581930 / 0x581970 | loop start: push {position after it, a0 passes; 0 = forever} on the track's loop stack (+0x28 loopDepth depth, +0x2C loopStack {pos, count} pairs) / loop end: count down; the last pass pops and falls through, otherwise jump back / break: pop and jump to the 24-bit little-endian track offset a0 a1 a2. The jumps set track flag 4 |
| 0x31 | none | define label a0: no-op at run time; the label table holds its offset (571 uses) |
| 0x32, 0x48 | 0x5819B0 | goto label a0 |
| 0x33 / 0x34 | 0x5819E0 / 0x581A00 | `var[a1] = a0` / `var[a1] = var[a0]` |
| 0x35 / 0x36 / 0x50 / 0x51 | 0x581A20 / 0x581A40 / 0x581F70 / 0x581F90 | `var[a1]` += / −= / ×= / ÷= a0 |
| 0x37 / 0x38 | 0x581A60 / 0x581A80 | `var[a1]` \|= a0 / &= ~a0 |
| 0x39–0x3E | 0x581AA0 … 0x581BE0 | if `var[a0]` ==, ≠, <, >, ≤, ≥ a1 (unsigned): goto label a2 |
| 0x3F / 0x40 | 0x581C20 / 0x581C60 | if `var[a0] & a1` ≠ 0 / = 0: goto label a2 |
| 0x41 / 0x42 / 0x43 | 0x581CA0 … 0x581CC0 | set track flag 0x1000 / 0x2000 / 0x4000: `0x580F80` MusSeq_DispatchMeta replaces operand 0/1/2 of the next meta that has a handler with `var[operand]` (on its operand copy) and clears the flag |
| 0x44 | 0x581CD0 | end of track |
| 0x4E / 0x4F | 0x581E90 MusicMeta_ClearChannelFlagMask / 0x581F00 MusicMeta_SetChannelFlagMask | per-channel flag 0xAC = 0 / 1 for a 16-bit mask |
| 0x60 | 0x5865A0 | stem a0 volume (+0x1C) = a1 / 127; cancels the fade |
| 0x61 | 0x5865F0 | stem a0 pan (+0x3C) = a1 / 127 (0.5 if a2 = 0x40) |
| 0x62 / 0x66 | 0x5866B0 / 0x586720 | stem a0 fade (+0x20 fadeGain) to a2 / 127 over a1 beats (0x66: a1 / 32 beats), seconds = a1 × ms/beat × 0.001. Below 1 ms the gain is set at once (`0x586650` MusStem_SetFade) |
| 0x63 / 0x67 | 0x581FC0 MusicMeta_StemPanFade / 0x582040 MusMeta_StemPanFadeShort | stem a0 pan fade, same timing |
| 0x64 / 0x65 | 0x5820C0 MusMeta_StemSetTempo / 0x582110 | stem a0 ms/beat = 24-bit µs / 1000, or tempo of sequence id a1 / 1000 |
| 0x68 / 0x69 | 0x582160 / 0x582180 | stem a0 mute ramp −0.2 / +0.2 per update, clamped to 0..1 (`0x5891B0` MusSequencer_UpdateStemFades) |
| 0xF0 / 0xF1 | 0x6457A0 DEBUG_PrintfStub (`ret`) | source path text (`…\<name>Ctl.txt`) / 4-byte sequential marker: no-ops |

Used in retail (8462 events): 0xF1 4936, 0x62 1353, 0x31 571, 0x3C 495, 0x3B 494, 0x33 228,
0x60 137, 0x32 79, 0xF0 75, 0x44 75, 0x39 13, 0x3A 6 [V-data].

### 5.3 Run time [V-exe unless tagged]

- Each frame `0x5950A0` MusSequencer_Tick advances the slot clock and runs every track (`0x594520` MusicSeq_ProcessTracks). `0x5891B0` MusSequencer_UpdateStemFades
  ramps stem fade and mute by the frame time. `0x5864E0` MusSlot_ApplyStemVolumes then sets each stem's stream volume to
  `fade × volume × mute × slot master (slot +0x38)`; pan goes to the stream only for mono stems.
- Clock: with the `.mul` stream attached (normal play: loader `0x58BD50` MusicPlayer_LoadTrackFiles → `0x593B70` MusSlot_AttachStream stores the stream at slot
  +0x10), `0x595250` Music_UpdateStreamClock reads the stream's play position (`0x595E00` MusStream_GetPlayPosition: channel 0 sample counter minus half the
  buffer), converts it to whole milliseconds at stem 0's sample rate (slot +0x18 clockMs, u64; the ms delta × 0.001 is
  the frame time slot +0x30 frameTime that fades use) and then to 8.8 fixed-point beats at the file's BPM (header 0x20):
  slot +0x20 = `(ms << 16) / (60000 × 256 / BPM)`. `0x5950A0` MusSequencer_Tick makes ticks = `slot +0x20 × PPQN >> 8`. So the
  scripts run on 120 BPM beats of played music, not on the sequence tempo (100 BPM). A position that went
  backwards leaves the clock and frame time unchanged. Without a stream, beats += dt × 1000 / (tempo / 1000),
  ticks = beats × PPQN. The frame time (+0x30) is zeroed after every update (0x595250 Music_UpdateStreamClock's tail), and the whole update is
  skipped while 0xCCDE88 g_SoundWorldPaused is set (the pause, 0x5874B0 SOUND_PauseWorldSound / 0x5874D0 Sound_UnpauseWorld): clocks, fades and scripts hold.
  - **The counter runs on through the `.mul` loop** [O, Wine 2026-11-09, `openunderworld-work/musicwine`]: new game →
    l3_main_bedroom, player slot 0 = `l3_bedroom_mus_01` (88.002 s, 6 ch, 44 098 Hz), Mus slot 0 at 0xCCA9A0 g_MusSlots
    (+0x18 ms) read every ~3 s for 384 s: 40 852 → 424 737 ms, monotonic, 0.999 × wall time, through 4 loops; master
    +0x38 master38 = 1. So the clock keeps counting played samples and the backwards guard never fires in play (the zeroing of
    the channel counters in 0x596010 MusStream_SwitchStream_guess belongs to its stream-switch path [I]).
- The scripts are polling state machines. In 72 of 75 files every delta is 0. Example
  `l4_pool_mus_01`: reset `var[0x7F]`, `var[0x0E]`, `var[0x0F]` to 0, set both stem volumes to
  0x28, fade both to 0 at once, then labels L0–L8 = intensity level `var[0x7D]`. Each level first
  branches to its neighbour with 0x3C (up) / 0x3B (down), then issues its fades and falls into the next
  level's down-check, which jumps back to its own label (level 0: stem 0 → 0x7F over 2 beats, stem 1 →
  0x5F over 3; level 7: both → 5; level 8: both → 0x7F; level 8 loops with goto L8).
  - **Transitions.** A taken jump ends the track's frame, so a change of `var[0x7D]` walks the levels one
    label per frame without issuing fades (0 → 8 takes 8 frames), and the target level's fades start the
    frame after. There is no quantisation to a beat or bar: the musical timing is the fade length in beats.
  - The fades are re-issued every frame: `0x5866B0` calls `0x586650` MusStem_SetFade unconditionally, which recomputes
    rate = (target − current) / seconds and restarts the countdown. The gain therefore approaches the target
    exponentially, closing 1 − 1/e of the gap per fade length (per-frame step dt / fade seconds).
- Timed scripts: `l2_waters_of_thailand`, `l4_escaping_mexico_mus_01` and `l4_laras_new_bike` fade
  stems at 2400–26 880 ticks, once each, so those fades are linear and exactly their length. `l4_laras_new_bike`:
  volume 0x66, fade to 0x20 over 3 beats; tick 2400 (beat 5 = 2.5 s) → 0x7F over 2 beats; tick 17 760
  (beat 37 = 18.5 s) → 0x64 over 6 beats; then goto L0 forever.
- Variables read by branches: `var[0x7D]` in 51 files, `0x7C` in 2, `0x7B` in 1, `0x0D` in 2. 21
  files have no branch (one-shot pieces such as `l1_intro`). Scripts write `0x7F`, `0x0E`, `0x0F`
  (all files) and `0x0D` (3 files), always 0.
- Who writes the variables (get/set `0x583D40` Music_GetVariable/`0x583D30` Music_SetVariable):
  - `0x618910` Music_UpdateEnemyVariables each update: `0x32` = enemies counted, `0x33` = those with flag 0x84 bit 0,
    `0x37` = bit 6, `0x34` = distance to the nearest one (0xFF beyond 40 800 units). These are the
    "Show Monster Music Vars" set [I]; no retail script reads them.
  - Engine code writes vars 0–2 (`0x721A30`, `0x52E130` Weather_SetSnow, `0x539EF0` Weather_SpawnSnowFlakes, `0x53AB30` Weather_SetRain, …); meaning [U].
  - Data-driven writes with any index: animation command 0x66 (`0x5B69C0` AnimEvent_RunCameraPadCommand), instance event data
    (`0x5D2CA0` Stream_HandleSignalHit: +0x24 index, +0x28 value), trigger actions 2/3/4 = set/add/subtract
    (`0x594870` SfxMarker_RunTriggerAction), and get/set/add/subtract helpers `0x4A3E00` Script_GetMusicVariable/`10`/`30`/`50` [I: script natives].
  - No engine code writes `0x7D` with a constant index: the intensity level comes from scripts — soundvolume
    scripts set it with `gamebase` 5 when Lara enters (384 volumes, values 0–19; §9.4).
- **`MusSequencer`** models the stream clock (`updateAt`: the Mixer voice's played position, loops counted; `update`
  adds seconds for offline renders), variable
  ops, branches, gotos, loops (0x2E–0x30), operand substitution (0x41–0x43), end of track and stem
  volume/fade/mute ramp/tempo (0x32–0x44, 0x48, 0x50, 0x51, 0x60, 0x62, 0x64–0x66, 0x68, 0x69). Channel, slot
  and pan commands are ignored (absent from retail; stem pan only reaches mono stems). `section()` is the
  label of the latest taken jump: ou-game logs its changes as `music <name> beat B: section Ln (vars …)`.
  `audio::MusicPlayer` feeds `stemGains()` and the slot master to `Mixer::setMusic` each tick (§9.9). `ou-audio mus <game> <name> --dump`
  lists a script; `-o out.wav --set T:VAR=VALUE` renders the stems with variable changes and prints the
  section changes with their beat.

## 6. `ou_audio` API (implemented)

- **Decoders**
  - `decodeMul(bytes)` → `{header, Pcm (interleaved s16, loopStart, volLeft/volRight), subtitles}`.
  - `parseFsb4` / `decodeFsb4` handle IMA mono and PCM16. `decodeWave(sectionData)` returns PCM at
    the Wave rate with its loop points.
  - `parseMus(bytes)` → `MusFile {sequences (tracks of MusEvent {offset, delta, status, meta,
    data}), stems, labels, samples, tones, programs}`.
  - `MusSequencer(file).update(seconds, vars[256])` runs the script; `stemGains()` returns
    volume × fade × mute per stem.
  - All decoders throw `cdc::FormatError` on truncated or inconsistent data.
- **`Mixer`** renders stereo float32 at 48 kHz and streams it to the default playback device through
  an SDL3 audio stream callback (`openDevice`). `mix()` also works without a device (tests).
  - Sounds: `addWaves(drm)` registers every Wave by section id; `play(soundId | pcm, PlayParams)`.
  - `PlayParams`: volume, pan, pitch, loop (`loopStart..loopEnd`), bus (Sfx/Voice/Music), and an
    optional world position with min/max distance.
  - 3D: `setListener({position, forward, up})` (Z-up). Attenuation defaults to FMOD-style inverse
    rolloff, `min / clamp(d, min, max)`; `setAttenuation(fn)` overrides it. Pan comes from
    `dot(dir, cross(forward, up))`.
  - Mono uses equal-power pan, multichannel uses balance. Resampling is linear.
  - Voice and music: `playVoice(pcm)`; `playMusic(pcm, gain, stemGains)` starts a looping Music-bus voice and
    returns its id; `setMusic(id, gain, stemGains, rampSeconds)` ramps its master; `position(id)` counts every loop
    pass. `audio::MusicPlayer` (§9.9) owns one per playing slot.
  - Control: `stop(id, fade)`, `setVolume`, `setPosition`, `setPitch`, `setBusVolume`.
- **Deviations from the original** [I]
  - FMOD DSPs: only the types retail data uses (lowpass / highpass / parametric EQ as RBJ biquads) and a Freeverb-style
    stand-in for FMOD's SFX reverb (§9.15) [I: not FMOD's algorithms]. `reverbVol` and the Wave byte 0x0C are unused.
  - Linear resampling.
  - Mus! scripts run on `MusSequencer`. Its clock counts game time where the exe counts the stream's played
    samples (§5.3), and it ignores pan. The variables are the script runtime's `gamebase` values (§9.4).
  - Voice-line subtitles go to the two-line ticker in ou-game (§9.6).

## 7. Verification log

All files are in `openunderworld-work/audio/` (not in the repo).

| Asset | Result |
|---|---|
| `vo\lara\lara_badwater_01.mul` (EN) | 44020 Hz mono, 1.529 s (ffprobe), RMS −19.0 dBFS; 81 % of energy in 300–3400 Hz |
| `vo\lara\sc_04_01_answer.mul` EN / DE | 44053 Hz 2.563 s / 44153 Hz 2.429 s. Spectrogram (`spec_sc_04_01_answer_en.png`, viewed): harmonic voiced syllables, sibilant bursts at 3–6 kHz, word gaps. Median F0 187 Hz (female speech) |
| `lara.drm` Wave 0x165 `B_L_GRUNT_D_01` | 22050 Hz, 1.146 s, RMS −17.2 dBFS, 70 % in the speech band |
| `l4_pool.drm` Wave 0xE2C `human_thrall_grunt_a_01` | 22050 Hz, 2.247 s; spectrogram (`spec_wave_thrall_grunt.png`, viewed): harmonic growl, then a broadband roar, fading out |
| `music\l4_pool_mus_01\l4_pool_mus_01.mul` | 4 ch 130.8 s; spectrogram (`spec_l4_pool_mus_01.png`, viewed): continuous tonal music with sections repeating about every 42 s |
| `music\l4_pool_mus_01\l4_pool_mus_01.sam` | FSB4 `temp.wav`, 64 samples of silence |
| SDL playback (`ou-audio play`) | voice 2.57 s, grunt 1.16 s and music (3 s cut) played through SDL driver `pipewire` at 48 kHz; the voice finished in real time. `dummy` driver also OK |
| Full install (`ou-audio scan`) | §0 table: no failures |

Not compared with the running original game: absolute levels, the FMOD rolloff curve, the Mus! stem
mixing and the exact FMOD IMA rounding.

## 8. Open questions

1. FMOD's IMA expansion inside tru.exe: is it Xbox-IMA rounding, or does it share the cdc MMX decoder?
2. Mus! clock: does the stream sample counter behind `0x595E00` MusStream_GetPlayPosition keep counting across the `.mul` loop, or does
   it restart (which would freeze the music clock for one loop length, §5.3)? Which data sets 0x7B/0x7C/0x0D.
3. The Wave header byte 0x0C (10 / 100): volume or priority? `.mul` header fields 0x30/0x34.
4. Where the FSB sync points (mode 0x80004000) are stored.
5. The sound-plex layer (`cdc::SoundPlex*` RTTI, DTP data): how game objects and materials map to
   Wave ids, which footstep/ambient selection needs. Partial, below.

### 8.1 Voice lines are referenced from SoundPlex DTPs [V-data]

A byte survey of every decompressed DRM in the bigfile filelist for `vo\` (2026-10-29, throwaway tool) finds
voice-line names in 81 DRMs; the inspected ones (generalbank, lara) hold them in DTP-data sections, each name in a
variation record:

| Offset | Type | Value |
|---|---|---|
| +0x00 | u32 | 0xBEEBBEEB (record marker, also used as an empty slot) |
| +0x04 | u16 | 0 |
| +0x06 | u16 | 0x50 / 0x5A / 0x64 (80/90/100) [I] volume percent |
| +0x08 | 8 bytes | 0 |
| +0x10 | char[] | NUL-terminated stream path without extension, e.g. `vo\lara\lara_drown_01` |

- `lara.drm` (and every `lara_*` outfit DRM) DTP 2315 holds the 8 `lara_drown_NN` lines as one sound with 8
  variations [I random choice].
- `generalbank.drm` holds 499 distinct Lara voice names in single-line DTPs (e.g. DTP 284 = `vo\lara\sc_01_05_hint`): the `sc_CC_NN_hint` /
  `sc_CC_NN_answer` pairs of the in-game hint system and the other Lara lines.
- The l1 Kraken units and `ms_ani_kraken_body` / `ms_ani_tentacle_*` hold 16–17 `vo\kraken\*` sounds; the l1/l6 ship
  units hold one `vo\enemy\merc\*` sound (mercenary chatter).
- [I] Lines play through a SoundPlex DTP id, not by path (section types of the other 79 DRMs' hits not checked). The DX:HR
  cdc reconstruction (`research/cdcEngineDXHR/cdcSound`, `eventually_generated/cdc/dtp/objectproperties/sfxmarker.h`)
  shows `sfxmarker` objects starting sound refs on enter/exit and setting/incrementing music variables; that is the
  likely writer of the Mus! variables (question 2) [I, not yet checked in tru.exe].
- Decoded since: node types, sfxmarkers, script sound natives and the hint path (§9).

## 9. SoundPlex graphs, sfxmarkers, sound natives (`src/audio/SoundPlex.*`, `src/app/game/Sound.*`)

### 9.1 Node `{i32 type, ptr data}` [V-exe `SoundPlexCollection::Create` 0x5920B0 SoundPlexCollection_Create; V-data]

`0xBEEBBEEB` is the unrelocated value of every pointer field (the relocation fills it), not a record marker.

| Type | Class | Data | Played by `SoundPlayer` |
|---|---|---|---|
| 0 | TimeIn (silence) | f32 seconds | waits |
| 1 | Reference | u32 DTP id (looked up by `0x54DF80` DTP_GetLoadedData) | resolves via `PlexBank` |
| 2 | Wave | u32 Wave section id, u32 (30 seen), 8 bytes | `Mixer::play`; Waves with loop points loop until stopped [I] |
| 3 | Stream | `char*` path (no `.mul`), u8, u8, u16 volume % [I] | `pc-w\audio\streams\<path>.mul`, Voice bus, subtitles |
| 4 | Assignment (0x590970 cdc::SoundPlexAssignment::SoundPlexAssignment) | [0] child, [1..2] delay, [3..4] volume, each value ± variance (`0x582D50` Sound_RandomVaryClampZero, clamped ≥ 0), [5..6] semitone offset ± variance (`0x582CA0` Sound_VarySemitones; `0x591480` sets the channel frequency to the FSB default × 2^(semitones/12)) [V-exe], [14] f32 distance [I], [16] sound category (§9.15), byte 0x44 max instances | volume, delay, max distance (§9.12), category DSPs |
| 5 | Envelope (0x590CE0 cdc::SoundPlexEnvelope::SoundPlexEnvelope / 0x587A90 cdc::SoundPlexEnvelope::StepCurveKey / 0x587B80 cdc::SoundPlexEnvelope::Stop) | {Plex*, u32 n, Curve**}; Curve {u16 param, u16 release (0 = releases on stop), Keys*}; Keys {i32 loop start, i32 loop end, u32 count, {f32 time, f32 value, u32 flags (bit 0 = loop start here, bit 1 = loop end here)}[count]} | param 0 = volume from key 0 at age 0, linear to each next key over the key time difference; at loop end (not stopped) back to loop start, loop start = loop end holds (sustain); stopping jumps a release curve from loop end (else the last key) on through the following keys; past the last key a value of 0 ends the voice [I: param meaning from shapes]; other params ignored (§9.13) |
| 9 | Reaction (0x590F30 cdc::SoundPlexReaction::SoundPlexReaction / 0x592640 cdc::SoundPlexReaction::Update) | {Plex*, u8 flags, u8 n, Map*}; Map 0x1C {u16 map (low nibble input game parameter, 0xFF random; bits 8-11 output: 0 volume ×, 1 pitch semitones +; bits 12-13 sign mode; 0x4000 / 0x8000 zero below / above), u16 flags (bit 0 off), f32 in min/max, f32 out min/max, u32 n, {f32 x, f32 y}* curve} (0x587FF0 SoundPlexReaction_MapValue / 0x587F10 SoundPlex_EvalPiecewiseLinear) | per voice: Σ/Π of the maps on `SoundPlayer::setParam` inputs (sound instance +0x28 params) |
| 12 | Effect (0x58DEF0 cdc::SoundPlexEffect::SoundPlexEffect) | {Plex* child, u16 type, u16, params*} → one FMOD DSP on a channel group over the child (§9.15) | child through the DSP |
| 6 | ChoiceList (0x587920 SoundPlex_CreateChoiceList) | {n, Plex**, Plex*, i8 mode, i8, u32 counter} | mode 0 random, 1 no repeat, 2 shuffle (n ≤ 32), 3 in order |
| 7 | MaterialList (0x58DFC0 cdc::SoundPlexMaterialList::SoundPlexMaterialList / 0x583960 SoundPlexMaterialList_FindEntry) | {f32, u32 n, {u32 DTP, u16 material, u16}[n]} | the entry for the instance material (+0x44 material_44), else material 0 (DTP 0 = silent) |
| 8 | Selector (0x583490 SoundPlex_SelectorPick) | {u32 n, {u32 DTP, u32 key}[n]} | key 0 [I: the exe's key is a list index from 0x583440], else key -1 |
| 13 | Oscillator (0x587C60 cdc::SoundPlexOscillator::SoundPlexOscillator / 0x5839E0 SoundPlexOscillator_PlayDSP / 0x587CC0 cdc::SoundPlexOscillator::Update) | {f32 rate Hz, f32 seconds, i8 FMOD waveform}: System::playDSP(FMOD_DSP_TYPE_OSCILLATOR) for `seconds` at the instance volume (≤ 1) | a generated tone; the 2 retail Oscillators have duration 0 = silent |
| 10 | Sequence (0x58E070 cdc::SoundPlexSequence::SoundPlexSequence) | {n, Plex**, …} | children one after the other |
| 11 | Overlap (0x58B570 cdc::SoundPlexOverlap::SoundPlexOverlap) | {n, Plex**, …, +0x14 hasDelays has delays, +0x18 {value, variance}[n]} | all children |

Reached from all 701 sfxmarkers: 6722 Wave, 2381 Assignment, 1508 Reference, 739 ChoiceList, 717 Envelope,
273 Silence, 186 Sequence, 79 Overlap, 17 Effect, 1 Stream; every Reference resolves inside the same unit DRM.
Examples (test `AudioReal.SoundPlexVoiceDtps`): generalbank DTP 284 = Assignment → Stream `vo\lara\sc_01_05_hint`
(100 %); lara.drm DTP 2315 = Assignment → ChoiceList mode 2 of `lara_drown_01..08` (80 %).

### 9.2 sfxmarker [V-exe 0x594B90 SfxMarker_UpdateTriggers / 0x594A80 SfxMarker_UpdateTrigger / 0x594870 SfxMarker_RunTriggerAction / 0x586C70 SfxMarkerTrigger_TestInsideChanged; V-data]

Unit data (Level +0x74 unitData) +0xAC sfxMarkerCount count, +0xB0 sfxMarkers `sfxmarker*[]`; each loaded unit's markers update every frame
(0x5D4520 GAMELOOP_UpdateUnitsAndInstances). Marker 0x3C bytes = DX:HR `dtp::sfxmarker`: position, rotation, +0x20 id, +0x24 runtimeHandles runtime handles,
+0x28 `Plex**` sounds, +0x2C soundCount count, +0x30 triggerCount trigger count, +0x38 triggers (0x18 each: u32 bits {bit 0 armed (runtime),
bits 1–2 condition Init/Enter/Exit, bits 3–6 action Start/End/Set/Inc/Dec music variable}, perimeter {f32 radius,
invader, flags bit 0 always, bit 1 inside, bits 2–7 fire count}, action {u8 restart, u8, u16 refs, u32* refs} or
{u8 variable, u8 value}). Inside = 3D distance marker → Lara ≤ radius. Init fires once; Enter/Exit fire when the
inside flag changes (first update: Enter if already inside); without bAlways only once. Start skips a ref still
playing. Survey (test `AudioReal.SfxMarkersAllUnits`): 82 units, 701 markers, 1996 triggers (Enter/Start 968,
Exit/End 898, Init/Start 120); **no retail trigger uses the music-variable actions**, so sfxmarkers are not the
writers of `0x7D` (question 2).

### 9.3 Script `sound` natives [V-exe registration 0x7ACFC0 NtSound_ScriptType::RegisterNatives, thunks 0x79C550–0x79C630]

fn 0 same-handle test (0x4AE670 ScriptSound_IsSameHandle), 1 Play3D(anchor) + wait thread (0x4AF230 ScriptSound_Play3DAndWait), 2 Play + wait (0x4AF290 ScriptSound_PlayAndWait), 3 Play3D(anchor)
(0x4AE380 ScriptSound_Play3D), 4 Play (0x4AE290 ScriptSound_Play), 5 Stop (0x4ACE30 ScriptSound_Stop → 0x5527F0 cdc::ResolveDecompressor::Slot4_ReleaseRequest [I: the release request]), 6 wait thread (0x4ACDE0 ScriptSound_CreateWaitSequence),
7 cueing wait (0x4AF2E0 ScriptSound_CreateCueingWaitSequence), 8 play with a float unless playing (0x4AE500 ScriptSound_PlayWithFloatUnlessPlaying), 9 stop at once (0x4ACE70 ScriptSound_StopImmediate → 0x5527F0 cdc::ResolveDecompressor::Slot4_ReleaseRequest(6)). Play
and Play3D leave a sound that still plays on the member alone (0x4AE290 ScriptSound_Play / 0x4AE380 ScriptSound_Play3D skip to the end when the member's
handle is live); scripts call them every tick to keep a loop going (l3_main_bedroom's firetriggervolumes: 2439 calls in
30 s). The member's initial value is an inline ScriptSound
`{Plex, u16 endType, u16 refCount}` in the unit DRM (`Member::initAt`); 640 such members in the units reach
streams: music stingers (`music\…`), `event_triggered\…`, `vo\kraken\…` — no Lara voice lines. ou-game plays
fn 1–4 (3D at the anchor intro; a live sound only follows the anchor) and stops on 5.

**Wait sequences [V-exe, V-data].** fn 1 / 2 play (as 3 / 4), then return a new `cdc::SoundSequence` holding the member's
handle (0x4AF230 ScriptSound_Play3DAndWait / 0x4AF290 ScriptSound_PlayAndWait, vtable `cdc__SoundSequence`; fn 6 the same without playing, 0x4ACDE0 ScriptSound_CreateWaitSequence); its IsActive
(0x4ACC30) is true while the handle's sound instance lives. fn 7 returns an `NtCueingSoundSequence` (0x4AF2E0 ScriptSound_CreateCueingWaitSequence, IsActive
0x4AF1D0 NtCueingSoundSequence::IsActive → 0x4ACD80 ScriptSound_IsCueing). Survey of every script in the 82 units, generalbank and the object DRMs (call sites of `sound`
natives): fn 0 ×55, 1 ×105, 2 ×33, 3 ×346, 4 ×1646, 5 ×1337, 8 ×11, 9 ×6, no 6 / 7 — and every fn 1 / 2 call is an
SSEQU (0x6B), so the calling thread waits until the sound ends. They gate script flow: l5_valaskjalf types 16266–16269
(their function 3: STATE 4 after the sound), l4_traprooms 15087 (20 sounds one after the other), firetriggervolume 6516 f8,
deathfiretriggervolume 11671 vt 1, ms_ani_tentacle_hazard_* 4753 (sound, then WAIT), generalbank 121 / 14793,
l4_templepath 13262. Ours (`script::Runtime::setSoundBusy`, `GameSound::scriptSoundBusy`, `SoundPlayer::busy`): the first
call plays, the native returns `wait` (the VM retries it each tick with the stack untouched) while the sound lasts —
in game time from its data (Wave / stream lengths, Sequence parts as they start; a looping Wave until stopped; a stop
ends it [I]), not the mixer's playback, so a run stays the same at every render rate. A thread a STATE ended leaves no
wait behind (keyed by owner and member, dropped when not retried the next tick). Without ou-game's sound (tests) the
call returns at once, as before. After a load a waiting thread starts its sound again [I]. The `0x0D` writer
(firetriggervolume 6516 vt 11 / 13 / 14: `playersensor` 0 / 3 tests, then `gamebase` 6 / 7 add / subtract) has its
handlers stop at a native call in ours (`handler stopped: op 0x65` in every l3 fire-volume log) [U: which one], so no replay
reaches it.

### 9.4 Music variables [V-exe]

`gamebase` natives 4/5/6/7 (thunks 0x797C10–0x797C70) call 0x4A3E00 Script_GetMusicVariable/10/30/50 = get / set / add / subtract on the
music-variable array 0xCCB560 g_MusicVariables (§5.3). `script::Runtime::gameValues()` is that array; ou-game's `Music` sequencer
reads it directly and logs every change (`music var 0xNN a -> b`). **Writers [V-data, V-exe]:** soundvolume scripts
(soundvolume.drm 3485: state 0 adds Lara to the volume with `triggervolumebase` 0, `instance` 15 = her intro id) get
`triggervolumebase` prototype 10 (vt 58, reason 1) when she enters and 11 (vt 59) when she leaves (0x5CD520 TriggerVolume_TestInstancesInside ->
0x5C8A40 TriggerVolume_UpdateInstanceInside); their vt 58 sets `0x7D` (gamebase 5, 0x7D, n; 384 volumes in the 82 units, values 0–19) and calls
`reverb` 1 / `music` 2–3 (bus fades, passive in ours). `0x7B` is set by 28 scripted objects (l7 Yggdrasil vt 63/64,
cinematic helpers), `0x0D` by the shared type 6516 vt 11/14. Replay `tests/replays/pool_to_ragnarok.txt`: tick 101
enter soundvolume 5674 -> `music var 0x7D 0 -> 8` [O, log]. Unit music still switches by unit (§9.6).

### 9.5 Voice lines with subtitles = help on demand [V-data]

Only the generalbank `sc_CC_NN_hint|answer` lines carry subtitles among gameplay voice lines (lara.drm's drown lines,
kraken and merc lines have none). generalbank script 201 (a `uiscreen`, "HelpOnDemandStrLib") holds them as 518
sound members; the PDA strings are locals 168 "Hint" / 169 "Answer". Units send the current condition as a string:
trigger volumes' OnFirstIn (vt 72) call the unit script's vt 28 with `"hint_NN"`, which stores it in a string member
(l3_main_bedroom type 12059 +168) behind a gate on an `instanceref` property (bedroom: symbol 10814 of dispatcher
4086, set by l3_secretchamber). The handler's slot varies by unit (seafloor vt 26 +228, bedroom vt 28, cliffclimb vt 25
shows tutorial popups instead); only 7 units store a condition. The unit script itself is the Level+0x70 renderSettings DTP +0x1C0 type
(LEVELS.md "Unit script") and starts with its unit.
ou-game: T / Y (bindable `hint`/`answer`, keys ours [I]) play `vo\lara\sc_CC_<NN>_hint|answer` for
`Runtime::helpCondition()`, CC = `World::chapter` (`audio::helpLinePath`; [O data] the prologue's l3 units need sc_00,
"I need to get back inside the manor…", not Croft Manor's sc_03; BUGS OU-AUD-006, tests `HelpOnDemand.LinePathUsesTheChapter`,
`AudioReal.PrologueHelpLineIsTheBurningManorsLine`). Verified
(test `ScriptRealData.SeafloorVolumeSetsHelpCondition`; replay `--level l1_seafloor --spawn 7857,-805,-3402,0`, T at
1 s): tick 1 `help condition hint_05`, T -> `voice vo\lara\sc_01_05_hint "The other two ornate disks are missing
axles."` with the subtitle on screen, Y -> sc_01_05_answer [O]. The bedroom gate stays closed until its property is
set (properties are per caller member in ours, global per target uid + symbol in the exe, 0x4B0690 ScriptProperty_GetGlobal [U: cross-object]).

### 9.6 ou-game

`GameSound`: PlexBank of lara.drm + generalbank.drm + every loaded unit (its Waves join the mixer); sfxmarkers
per unit (logged `sfxmarker <unit> #i (id) start sound r`); script sounds; drowning plays DTP 2315 when the air
reaches 0 and again while it stays 0 [I: lara.drm DTPs 1014/1020 hold 2315 in records whose state is not decoded];
stream subtitles (English) go to `locale::SubtitleTicker`, drawn by `ui::Hud::subtitles` (also used by cutscenes).
Replays: l2_cliffclimb starts 12 ambient sounds at tick 1, l7_arctic_sea 12, l3_main_bedroom marker 1 at tick 171
after a 2 s walk [O, logs; not listened to].

### 9.7 Animation-event sounds [V-exe 0x5BA000 ObjectEvents_RunMatching / 0x5BA0D0 AnimEvents_RunKeyFrameRange -> 0x5B9F70]

Event records (EFFECTS.md) dispatch on `info & 3`: 0 sound (0x5B99C0 AnimEvent_PlaySound), 1 effect, 2 camera / pad (0x5B69C0 AnimEvent_RunCameraPadCommand), 3 weighted
sound pick (0x5B2820 AnimEvent_PlayWeightedSound). Sound command (record +8): kind 0 `{u8 0, u8 flags (bit 0 follow segment), i16 segment, Plex*}` — a
SoundPlex inside the list's own DTP (lara.drm: 10 666, almost all Assignment -> Reference); kind 1 `{u8 1, u8 segment, u16,
i16 +4 (sound instance +0x50 animParam when ≥ 0) [U], u8 volume +6 ± u8 +7 (0..127, 0x582C20 Sound_VaryVolume; /127 = instance +0x14), u32 DTP +8,
f32 semitones +0xC ± +0x10 semitonesRange (0x582CA0 Sound_VarySemitones, clamped ±60: instance +0x18), f32 delay +0x14 ± +0x18 (0x582D50 Sound_RandomVaryClampZero)}` [V-exe 0x5B99C0 AnimEvent_PlaySound /
0x5953E0 Sound_StartAnimEventSound; ours: volume, pitch and start delay of the whole sound, `SoundPlayer::start`]; type 3
`{i16, u8 weight[3], volumes, u32 DTP[3] at +0xC, …}` (rand() % Σweights). Position: segment > 0 bone, < 0 HInfo marker,
0 the instance (0x5875A0 Sound_GetSegmentPosition); material = the instance's surface material (sound instance +0x44, MaterialList input).
Lists run in ou-game (`fx::System::sound` -> `GameSound::animSound`, logged `anim sound <object> frame f DTP d material m`):
Lara's clips (footsteps / efforts by MaterialList), the combat layer clip (`World::combatLayerClip`: reload / equip /
unequip run Lara's and the weapon object's lists, e.g. wp_handgun `reload`), vehicle clips (`motorcycle:<clip>` use
motorcycle.drm), enemy clips (cat_panther, poacher, panther_thrall vocals), weapon `fire` and ammo hit objects
(`bullet_hit` idle at the impact material), script objects' clips (`World::objectClips`). The old hard-coded
footstep / shot / reload waves are gone. Replays [O, logs]: panther_fight 254 wp_handgun, 89 cat_panther, 42 bullet_hit,
40 lara, 24 poacher sounds; pool_to_ragnarok lara footsteps DTP 953/954/956 at material 17, panther_thrall DTP 12660.

Lara, compared with tru.exe (Wine call log of 0x5935D0 Sound_CreateInstance / 0x5953E0 Sound_StartAnimEventSound / 0x5B99C0 AnimEvent_PlaySound per tick, `W/LaraSound/wine/corpus/sounds`,
nodes resolved in memory; l3_main_bedroom jump, run-jump, hang / pull-up, drop, falls) [O-runtime]:
- **Which records, when**: the same records as ours for each clip pass (EFFECTS.md "Frame records"); tru's 60 Hz step is
  0.50001 frames, so a record at frame k fires on the tick reaching k (`fx::clipEventSpans` kEdge). Chart replays match
  tick for tick from the jump to the hang; the remaining offsets are landing times (traversal).
- **Material** (record filter and MaterialList input): instance +0x186 contactMaterial, the contact face of her last collision update
  (0x5DCE20 Instance_GroundCheck), 0xFF with no contact: every record of S1033 (falling) and the landing's frame 0 ran with 255, standing 1
  (bedroom floor), hanging 1. Ours: the previous tick's floor contact, 0xFF in the air, the last floor's while hanging /
  climbing [I: tru takes the ledge face].
- **Selector key** (0x583490 SoundPlex_SelectorPick with 0x583440 SoundPlex_GetOutfitSelectorKey): the worn outfit's index in GlobalInfo's outfit list (generalbank +0xC8 outfitList -> +4
  {i16 n, i16* ids}: ids 8..35, index = id - 8). lara.drm 2296 (jump effort): -1 -> 2276, 10 / 11 -> 2462, 1 -> silent.
  Ours used key 0 (always the default) [fixed: `SoundPlayer::selectorKey`, `audio::parseOutfitList`].
- **The outfit's own DTPs**: the player object is the worn outfit, and each outfit DRM carries its own copies of Lara's
  sound DTPs and Waves (lara_casual = lara.drm's; lara_wetsuit_warm: 2462 = a shuffled ChoiceList of the wetsuit efforts
  at volume 0.5, Waves 545..). Ours played lara.drm's for every outfit [fixed: GameSound adds the worn outfit's DRM over lara.drm,
  `PlexBank::add(drm, true)`].
- **Death**: S1281 (hard landing) frame records, then the death clip's (2290, 2292, 2288, 2295, 2318), then ~70 starts of
  lara.drm DTP 961 (Overlap -> Reaction on parameter 0 only: impact 30..100 -> volume 0.3..0.5, pitch -1..+3 semitones,
  nothing below 30 -> Assignment category 42, max distance 7000 -> 2288) while the ragdoll tumbles. A second Wine take
  with 0x593C90 Sound_StartPlex / 0x4F2840 JointSound_UpdateContact hooked: every 961 start comes from the joint-sound manager's contact channels (returns
  0x4F2A26 channel 0 = impact, 0x4F28D5 channel 1 = rolling), i.e. Lara's ragdoll joints are registered joints (the
  registration call is not decoded [U]). Ours (`physics::Scene::ragdollJoints`, `World::collectJointSounds`): each joint
  whose limit acts in a step after not acting is an impact at last step's relative angular speed (degrees/s), DTP 961
  via `JointSound::dtp` [I: Havok's speed along the axis vs our whole relative spin]. Fatal landings build the ragdoll
  with the death clip (death type 4, `World` pose; DeathState_Entry 0x75AA50) as tru did: ours, l4_pool 2600-unit fall
  (the death_respawn self-test's): death_fall_normal at tick 62, joint impacts from tick 64 [O, log]; other deaths keep
  the ragdoll for the clip's end [U: their death types].
- **Pain**: the bedroom fire trigger hurt neither game; spawns from +1500 / +2500 above the bedroom corridor land on the
  house roof (z ~1404, 34 degree slope) and slide off its eave in ours, and the Wine takes of those falls carry the
  "carry after SPAWN" drift in rows 0..4 (LegacyFix), so they are no pain reference; `--die` does not kill in the prologue.
  l4_ballcourt "combat 4" (crossing plane 6543, as `l4_ballcourt_combat.sh`): tru.exe births panther 6532 and poachers
  6537..6539 but in 40 s / 80 s standing past the plane, or pinned 600 units from 6539, none hit her (S40 throughout);
  ours, the same walk, hits her from tick ~540 every 90 ticks (hit_light_front/side/back, frame-1 records DTP 956,
  2299, 953, 954, 957), so the pain sounds are still not compared [U]; the attack gap is the enemy AI's (OU-CMB-006..8).
- Not compared: hints / script voice lines (tru plays them from the PDA's FIELD ASSISTANCE menu only; a 30 s idle at
  l1_seatop starts no Lara line in ours), the voice bus, rolloff and reverb (the hooks see the start, not FMOD's mix).

### 9.8 Bike engine [V-data; I: inputs]

motorcycle.drm DTP 13589 = Overlap of five layers (SV650 low 05, mid 03, a Sequence, mid 16, mid 15), each
Assignment -> Reaction -> Envelope -> Wave; the Reactions map parameter 2 (rpm, 1500..8000/10000: volume crossfade band,
pitch -1..+5 semitones), 5 (0..700) and 0 (0..50). The Bike class's feeding of the parameters is not traced; ours: rpm
1500 + 8500 · speed / max speed, parameter 5 = acceleration as throttle (0..700), 0 = 0, started while `Ride`, moving with
Lara. Replay bike_ride: tick 66 `bike engine start`, rpm 4252 / 7224 / 8822 at ticks 120-240, stop at 379 [O, logs].

### 9.9 Music requests, cinematics [V-exe]

`music` natives (bind 0x7ACB40 NtMusic_ScriptType::BindNatives; thunks 0x79B990 / 0x79B9B0 / 0x79B9D0 → 0x4AA420 MusicNative_Load / 0x4AA450 NtMusic_Play / 0x4AA490 NtMusic_Stop) work on a
value `{char* track, i32 slot}`; each float argument is seconds × 30.0 (double at 0x8439B8 kFramesPerSecond30D) truncated by `_ftol` (0x814D20)
into 30 Hz frames, and every fade length is frames × 0.033333335 s:

| fn | Script call | Exe | 0x593EB0 MusicSlot_RequestTrack(name, fade-out, fade-in, play) |
|---|---|---|---|
| 1 | Load(fade-out s) | 0x5942F0 Music_RequestLoad | (track, out, 0, 0) |
| 2 | Play(fade-out s, fade-in s) | 0x594320 Music_RequestPlay | (track, out, in, 1) |
| 3 | Stop(fade-out s) | 0x594320 Music_RequestPlay | (null, out, 0, 1) |

The player has **8 slots** at 0xCC5260 g_MusicPlayerSlots + slot × 0x528 (loop end 0xCC80C4 g_MusicPlayerSlotsEnd) [V-exe], each tied to a Mus slot (+0x51C →
0xCCA9A0 g_MusSlots + n × 0x178, 8 of them, end 0xCCB560 g_MusicVariables). Player slot fields: +0x000 trackName loaded track name, +0x100 pendingName pending name,
+0x200 musPath/+0x300 samPath/+0x400 mulPath `.mus` / `.sam` / `.mul` paths, +0x500 pendingPlay pending play flag, +0x501 abortLoad abort load, +0x502 fadingOut fading out,
+0x503 keepLoaded keep loaded after the fade, +0x504 flag504, +0x505 play (started, or start when loaded; 0x58BD50 MusicPlayer_LoadTrackFiles stores the request's
flag), +0x506 startWhenReady start the stream when ready, +0x508 loadingFlags loading flags, +0x50C fadeInFrames fade-in frames, +0x514 loadBuffer0/+0x518 loadBuffer1 load buffers,
+0x51C musSlot Mus slot, +0x520 stream, +0x524 loader. Mus slot master: +0x38 masterVolume gain, +0x3C fadeSecondsLeft seconds left, +0x40 fadeTarget target, +0x44
end-in-done flag, +0x35 fadeDone done. Retail scripts use slots 0, 1, 2, 6, 7 (logged requests: fn 1 in slots 0/1/7, fn 2 in
0/1/2/6/7, fn 3 in 0/1); Load is always followed by Play of the same track (`l2_cliffclimb_mus_02` slot 1,
`l2_waters_of_thailand` slot 7).

- **0x593EB0 MusicSlot_RequestTrack** (request), names compared with `__stricmp`:
  - Same track as the slot's: if it is fading out, a Load sets +0x503 (the fade finishes, the track stays loaded but
    stopped); a Play fades the master back to 1 over the fade-in (0x589370 MusicSlot_FadeMaster; 0 frames: at once) and drops the pending
    name. A Play of a loaded, unstarted track starts it (0x591BE0 Music_StartSequence_591BE0 restarts the sequence, master 0, then the fade-in;
    with a stream the start waits for it, +0x506). Otherwise nothing: **a request for the playing track never
    restarts it**.
  - Another track: becomes pending (+0x100, +0x500, +0x50C). If the slot plays a track and fade-out > 0, the master
    fades to 0 over the fade-out (+0x44 = 1, +0x502 = 1) and the request ends there; otherwise the old track is freed
    (0x5939F0 MusicSlot_FreeTrackOrStop → 0x593950 MusicSlot_FreeTrack) and the new one loaded (0x58BD50 MusicPlayer_LoadTrackFiles: name copied to +0x000, +0x505 = play). **Within one slot
    the new track only loads after the old one has faded out** — no overlap.
  - Stop: with fade-out < 1 frame, or a track not playing (or loading), the slot is freed at once; else the master fades
    to 0 (unless a fade-out already runs) and the pending name is dropped.
- **0x594D10 MusicSlot_Update** (per slot, each frame, unless loading): when the master fade is done (+0x35) the slot frees its track
  (0x593950 MusicSlot_FreeTrack: stream stopped at once; 0x583CA0 MusicSlot_ClearState clears the name, the paths and +0x501..+0x506 but not the pending name)
  or, with +0x503 keepLoaded, stays loaded and stopped (ours stops the voice; a later Play restarts it as the exe restarts the
  sequence and stream [I]); a stream waiting to start (+0x506 streamReadyStart)
  starts with the fade-in; a finished stream frees the slot. With nothing loaded the name clears; then, if not fading,
  a pending name that differs from the slot's is requested again as (pending, 0, +0x50C fadeTime, +0x500 requestFlag) — the next frame after
  the fade-out ended.
- **Master fade 0x58ADE0 Music_UpdateMasterFades** (in 0x595250 Music_UpdateStreamClock, game frame time): while |left| > 0.01 s, master += (target − master) / left ×
  dt and left −= dt, or master = target when left ≤ dt; a fade with +0x44 sets +0x35 once left < 0.01 s. Linear.
  0x5864E0 MusSlot_ApplyStemVolumes then sets each stem's stream volume to fade × volume × mute × master.
- **A crossfade is two slots**: e.g. pool_to_ragnarok tick 101 Play `l4_staircase_upper_mus_01` in slot 1 and Stop slot 0
  over 3 s; both play, each with its own fade. A level change, load or quit frees every slot at once and drops pending
  names (0x593D10 SOUND_StopAllWorldSounds → 0x593BE0 Music_StopAllSlots). The pause (0x5874B0 SOUND_PauseWorldSound, 0xCCDE88 g_SoundWorldPaused) holds the whole music update; the music voices are held
  with the Music bus (§9.11).
- **Ours** (`audio::MusicPlayer`, `src/audio/MusicPlayer.*`): the 8 slots with these rules, one Mixer voice per started
  track (`Mixer::playMusic` / `setMusic`: master ramped linearly over each tick, stem gains from the slot's
  MusSequencer clocked by the voice's played position, §5.3). Loads are synchronous, so the exe's frames of loading
  (+0x508 loading) and stream start (+0x506) take no time [I]. Script requests (`script::Runtime::takeMusicRequests`) go to it as
  Load / Play / Stop in their slot (unknown slot −1: slot 0, a Stop with −1 stops every slot [I]); ou-game logs each
  request, every slot change (`music slot N plays|loads|fades out|faded out …`), section changes per slot and, twice a
  second while a fade runs, `music masters: slot N <track> <gain> (in|out) …`. The save's `audio.music` keeps per slot
  the track the requests left there and whether it plays (`Runtime::AudioState`); a load replays them (Play with a 2 s
  fade-in, or Load) [I: the exe's scripts ask again].
Unit music follows the
scripts: tru.exe has no unit-change switch [V-exe]. Besides the natives, only 0x5B21D0 Music_SetLevelMusic starts music (slot 0, 2 s fade):
at a level load (0x5DE040 GAMELOOP_LoadLevelAndWait, 0x5DE3E0 MAIN_LoadLevelWaitAndStartMusic) with the name the save game keeps at +0x278 (copied from 0xD98F64 g_CurrentLevelMusicName, which only
0x5B21D0 Music_SetLevelMusic itself writes; 0x5DF760 GAMELOOP_LevelChange hands it the empty name at every level change, so it stays empty: §9.11 "Loads and the
music"), and in 0x5B22A0 Music_Update when the sound it waits for ends. Every unit
with its own `<unit>_mus_01` names it in its own DRM (31 units, survey of the `*_mus_NN` strings) [V-data]: its scripts
request it. Ours: `<unit>_mus_01` also plays (slot 0, 1 s fade-in) when Lara enters a unit while no slot holds a track [I]. Replay pool_to_ragnarok [O]: tick 1
l4_pool_mus_01; tick 101 soundvolume 5674 vt 58 -> unit script 14147 vt 25 -> `l4_staircase_upper_mus_01` (slot 1), stop
slot 0 (3 s), 0x7D 0 -> 8 — the original switches there, not on the unit change. l1_ship_lower_hallway: tick 1
`l1_ship_engine_room_mus_01` (slot 1). 0x7B / 0x0D writers were not reached in a replay. Natives on a null receiver are
skipped as the exe does (soundvolume 1002 stickybool 2), messagechannel Send without subscribers is a no-op.
Cinematics: the cinematic object's `soundgroup` fades duck sound categories (§9.15, CINEMATICS.md "Transitions"): base type 3523 fades
10 / 14 / 64 to 0 over 2 s at the start and back to 1 over 2 s at the end; the stream itself plays in category 25. Ours runs them (§9.15); the
buses are no longer muted for a stream.

### 9.10 Enemy chatter [V-data; I: categories]

The l1 / l6 ship units (exterior, upper hallways, engine halls) hold the merc lines as DTPs, each one graph over 5–10
streams `vo\enemy\merc\b_<voice>_<CAT>_<g|s>_NN` (voices M02 / M10 / M11; categories EVG, EAR, FDY, ADV, FLK, CBR,
INV, SWP, GAT; `s` = FDY). tru.exe paces them through the `bark` native script type and a BarkTimer (not decoded).
Ours: `GameSound::syncUnits` files each unit's chatter DTPs by category; `ai::Enemies::barks` (EAR spotted, CBR cover,
FDY squad mate down, SWP lost her; GAMEPLAY.md "Mercs") start a random DTP of that category at the soldier.

### 9.11 Main menu, menu sounds, pause, leaving play [V-exe, V-data; I where tagged]

- **Title music.** ScriptMainMenu (generalbank script 8, vt 2) sends GameGlobals (script 5) the message `startTitleMusic`;
  GameGlobals vt 0 plays its sound member +380 = generalbank DTP 78: Assignment → Envelope (param 0: 1 → 0 over 1.05 s)
  → stream `music\tomb_raider_underworld_main_theme` (`pc-w\audio\streams\…mul`, 213.6 s stereo, loop start 0).
  `stopTitleMusic` comes from scripts 6 (constructor), 60 (attract-mode timer), 110 ("Unmuting audio during a movie")
  and 121 (intro movie). Ours: `Music::title`, its own Music-bus voice (not a music player slot), whenever the main menu opens; it stops with a 1.05 s fade
  [I: the envelope as the release curve] when a game starts or a movie plays.
- **Menu movie sound.** The frontend (0x5DAE20 MAIN_FrontEnd) loops `medsea_loop.bik` through the movie player 0x4A12B0 MOVIE_Play, Bink audio on
  (track 0: 44.1 kHz stereo sea ambience, about −25 dBFS). Its volume (0x4A0F20 Movie_SetVolume `BinkSetVolume`) is sound category 25 of
  globalsoundinfo (below). Ours: decoded once (`video::Movie::decodeAudio`), cut to the video's 30.03 s and looped with
  the picture on Bus::Sfx [I: category 25 lies under the SfxVolume category 4].
- **Sound categories** (globalsoundinfo.drm DTP 792, struct at +0xE0): +0x04 count 77, +0x00 → 0x84-byte records
  (first word = parent); +0x24 → {music 1, sfx 4, voice 7, …, +0x14 movie 25} — the option sliders MusicVolume /
  SfxVolume / VoVolume set categories 1 / 4 / 7 (0x477CA0 Options_ApplySettings → 0x589520 Sound_SetMusicVolume / 0x589590 Sound_SetSfxVolume / 0x587140 Sound_SetVoiceVolume); +0x1C/+0x20 the pause
  list {6, 25, 3, 9}: 3 = the only child of music, 6 and 9 = children of sfx, 25 = movie. The voice category and sfx's
  third child 54 are not in it.
- **Pause.** Opening the pause menu (0x5D4780 PauseMenu_Open) calls 0x5874B0 SOUND_PauseWorldSound → 0x5873A0 Sound_SetCategoriesPaused(1): the paused bit of every listed category;
  0x5874D0 Sound_UnpauseWorld clears it. Ours: `Mixer::setWorldPaused` holds every world voice of the Sfx and Music buses while the pause
  menu or the PDA is open (`world sound held` / `resumed` in the log); Bus::Voice (help lines) plays on, and menu sounds
  pass `PlayParams::world = false` [I: menu sounds are category 54].
- **Leaving play.** Level change (0x5DF760 GAMELOOP_LevelChange, 0x5DF8C0 GAMELOOP_RequestLevelChangeByName) and quitting to the frontend (0x5DAB40 GAMELOOP_ProcessModeChange) call 0x593D10 SOUND_StopAllWorldSounds, which stops
  every sound and the music and resets the category volumes (0x5895F0 Sound_ResetCategoryVolumes); 0x5DF760 GAMELOOP_LevelChange then clears the paused bits (0x5874D0 Sound_UnpauseWorld)
  and calls 0x5B21D0 Music_SetLevelMusic with the empty name, so the next level starts without music until its scripts ask [O, decomp].
  Ours (`audio reset` in the log): New Game, Continue, Load, Treasure Hunt, Revisit, quick load, Quit to Menu and a
  level end's chapter change (`World::onLevelChange`, after the end cinematic and its scripts' last events, before
  `World::startChapter`) stop the music (`Music` state cleared; the unit's music starts afresh), `GameSound::reset`
  (every SoundPlayer instance incl. pending parts, sfxmarker triggers re-armed, script / drowning / bike engine / help
  handles, subtitles, reverb off), `Mixer::stopWorld`, and drop the music requests still queued
  (`script::Runtime::stopAudio`). Movies hold the world sound while they play and stop the main menu sound.
- **Loads and the music.** A save's music name (+0x278 musicName, copied from 0xD98F64 g_CurrentLevelMusicName by 0x555CBE) restarts at a level load
  (0x5DE040 GAMELOOP_LoadLevelAndWait / 0x5DE3E0 MAIN_LoadLevelWaitAndStartMusic → 0x5B21D0 Music_SetLevelMusic, slot 0); 0x5B21D0 is the only writer of 0xD98F64 g_CurrentLevelMusicName and 0x5DF760 GAMELOOP_LevelChange hands it the empty
  name, so the field is always empty and a load's music comes from the rebuilt level's scripts [O, asm: writers of
  0xD98F64 g_CurrentLevelMusicName, callers of 0x5B21D0 Music_SetLevelMusic / 0x5B2230]. Ours resumes objects without their constructors and keeps Lara's
  trigger-volume membership, so those requests (and the soundvolume's `reverb`) would not come again: the runtime keeps
  per music slot the track the requests left there and whether it plays (§9.9), and the last `reverb` 1 as
  `script::Runtime::AudioState`, saved under `"audio"` (`music`: `[{slot, track, playing}]`), and ou-game replays both
  after a load (`music slot N <track> (…, saved request)`; `GameSound::resume`) [I: the same result as the original's
  scripts asking again]. Saves with the older `{track, slot}` load as that track playing in that slot; saves without
  either: the unit's own track. Test
  `ScriptRuntime.AudioStateFollowsMusicRequestsAndRoundTrips`.
- **Transitions captured** (ours: ou-game under an invisible KWin, `--music-wav`, input scripts; logs and WAVs in
  `openunderworld-work/audiocarry`; the original's side from the decomp above):
  - main menu → Continue → pause → Quit to Menu (`contquit`): title music and the medsea ambience stop, `audio reset
    (continue)`, the save's request `l4_ballcourt_mus_01` and the l4_trailstart reverb (room −3253 mB) come back; the
    pause menu holds 11 world voices, its cursor moves play DTP 214, accept 243; Quit to Menu: `audio reset (quit to
    menu)`, title music and ambience start [O, log]. Before: no music and no reverb after loading in l4_trailstart (no
    `_mus_01` of its own, its request came with the chapter start).
  - pause menu open / close (`pause`): `world sound held` / `resumed`, music and sfx hold their place [O, log].
  - quick save (`mksave`): no change to the sound; quick load (`chend3` at 24 s): `audio reset (quick load)`, then the
    saved request `l1_seatop_mus_01` [O, log].
  - chapter end (`chend3`: prologue_end save, 010_pro_surprise → chapter 1): `audio reset (level change to chapter 1)`
    after the cinematic, 0 voices left; then the new chapter's requests (`l1_intro`, `l1_seatop_mus_01`) [O, log].
    Before: l3_main_hall's music (fading 3 s by its own stop request), its script sounds and its reverb ran on into
    l1_seatop. Ours starts l1_seatop's own track at the unit change before the scripts ask (the [I] unit fallback of
    §9.9; the original stays silent until then — here under the muted 030_med_yacht cutscene).
  - slot crossfade (`openunderworld-work/musicslots`: `--level 'pc-w\l4_pool.drm' --input-script
    tests/replays/pool_to_ragnarok.txt --frames 400 --music-wav`, 2026-11-09) [O, log + WAV RMS]: tick 1 Play
    l4_pool_mus_01 slot 0 (fade in 2 s; the unit fallback no longer fires once a script asked in that tick); tick 101
    Play l4_staircase_upper_mus_01 slot 1 (in 2 s) and Stop slot 0 (3 s) — the second Stop of slot 0 in that tick is a
    no-op; masters slot 0 0.741 / 0.602 / 0.463 / 0.324 / 0.185 / 0.046 (out, linear from 0.84 where its fade-in had
    got to) against slot 1 0.167 / 0.417 / 0.667 / 0.917 / 1 (in) at ticks 120–270; slot 0 freed at tick 281; 0.5 s RMS
    0.058 → 0.116 as the staircase stems rise. Both sequencers walk their own sections when 0x7D goes 0 → 8.
  - `--load` of a chapter-4 save made at the chapter start (`ch4save` → `ch4load`): saved request and reverb back [O, log].
  Not covered: death and respawn at a checkpoint (whether tru.exe reloads the level there) [U].
- **Menu sounds.** The uiscreen scripts play their `sound` members (Play, type 71 +0xD4) on input. Script 130: vt 36/37
  member 1582 = DTP 214 (0.04 s, volume 0.2) when the selection moves, vt 33/34/38/39 member 2748 = DTP 243 (0.22 s)
  before opening a screen, vt 40 member 2749 = DTP 217 (0.39 s) going back, vt 35 members 2750 / 2751 = DTPs 247 / 248
  (0.15 / 0.06 s, 0.2) changing a value; the same members recur in scripts 104, 110–117, 122, 127–134. Ours
  (`GameSound::menuSound`, logged `menu sound DTP d wave w`): every menu screen, from the menu's reaction to the key —
  accept / opened screen 243, Back 217, a value changed 247 (Right) / 248 (Left) [I: direction], selection moved 214
  [I: one mapping for all screens; the main menu script 8 has no sound members of its own]. DTPs 100 / 101 (members
  1589 / 467, scripts 39–45, 121, 128–134) and 140–143, 209–211 (PDA scripts 7, 37) are not mapped [U: their events].

### 9.12 3D rolloff and listener [V-exe 0x5850E0 Sound_Compute3DAttenuation / 0x585070 Sound_RolloffCurve / 0x57FD50 SoundListener_Update; V-data globalsoundinfo]

globalsoundinfo.drm object data (ObjectBase DTP 792 +0xC8) +0x28 rolloff → {f32 max distance 3160.56, f32 min distance 158.03,
f32 curve 1.0, …, +0x20 0.5, +0x24 0}. A 3D sound's gain (0x5850E0 Sound_Compute3DAttenuation → 0x585070 Sound_RolloffCurve(−d, −max, −min, curve)): 1 within min,
0 beyond max, else f = (max − d) / (max − min), gain = (f² − f)·curve + f = f². The emitter's own max (its +0, set when
> 0) replaces the global one: ours = the innermost Assignment's [14] distance (lara.drm footsteps 5000) [I: which field
fills the emitter]. The listener (0x8A7F40 g_SoundListener, updated each frame by 0x57FD50 SoundListener_Update from the camera position) sits at
camera + 0.5 · (Lara − camera) for distances (+0x20) and at the camera for panning (+0x24 = 0); ours puts the one mixer
listener at that midpoint (`ou::audio::rolloff`, `kSound*`, `GameSound` → `Mixer::setAttenuation`, main.cpp
`setListener`). Before this the Mixer's FMOD default `1 / clamp(d, 1, 10000)` applied with the listener at the camera:
Lara's own footsteps ~300 units away played at about −50 dB, every unit ambience further down — the "most chapter
sounds do not play" report.

### 9.13 Envelope sustain and release [V-exe 0x590CE0 cdc::SoundPlexEnvelope::SoundPlexEnvelope / 0x587A90 cdc::SoundPlexEnvelope::StepCurveKey / 0x587B80 cdc::SoundPlexEnvelope::Stop; V-data]

0x590CE0 cdc::SoundPlexEnvelope::SoundPlexEnvelope marks key flags bit 0 / bit 1 as the curve's loop start / end; 0x587A90 cdc::SoundPlexEnvelope::StepCurveKey steps key to key, and on reaching the
loop end while not stopped jumps to loop start + 1 (loop start = loop end: holds there). A loop end without a loop
start only requests the release (vfunc 4). Stop (0x587B80 cdc::SoundPlexEnvelope::Stop, states 1/4/5) sets every curve whose second u16 is 0 to its
loop end (or the last key) so the following keys play out; an envelope with no sustain and no such curve stops at once.
Survey of the 1120 sfxmarker sounds (82 units): 717 volume curves, 514 hold a sustain key, 53 end at 0 without a loop,
150 hold a non-zero last key; all 717 carry the release u16 = 0. Ours ignored the loops: every sustained ambience
loop (824 of the 1120 marker sounds loop a Wave) was cut when its curve reached its last key (≈1 s). Now
`Plex::Curve::value` follows the loop / release, `SoundPlayer::stop` releases (a second stop cuts) [I: a released
curve past its last key ends the voice even when that key is not 0]. generalbank DTP 78 (title music) holds key 0 =
1.0 until stopped, then fades over 1.05 s. Tests `SoundPlex.EnvelopeSustainHoldsUntilStopThenReleases`,
`SoundPlex.RolloffFollowsGlobalSoundInfo`.

### 9.14 SoundComponent slots (object loops) [V-exe 0x58D6A0 / 0x593D50 SoundComponent::Command / 0x5B69C0 AnimEvent_RunCameraPadCommand; V-data]

ObjectBase +0xA8 soundSlotCount count, +0xAC soundSlots {Plex*, i16 segment, i16}[count] (0x58D6A0 SoundComponent::SoundComponent builds instance +0x248 soundComponent from it). Event
records of kind 2 with command 0x60 (0x5B69C0 AnimEvent_RunCameraPadCommand: a1 & 0xFF ≠ 0xFF, slot = a2 & 0xFF, action = a2 >> 8) run 0x593D50:
action 0 releases the slot's sound, 1 starts it unless it plays, others restart it, at the slot segment with the
instance material; the component's sounds end with the instance (0x58D740 SoundComponent::Destroy). 129 of 794 objects have slots, 114 hold
2619 such records: waterfalls and gutters (birth list: start), sa_uo_flush_gate / ar_uo_reward_door / grinders / gears
(clip start / stop), ignitables, motorcycle (accelerate / donut), bats, thralls, tigers. Ours: `fx::ObjectFx::soundSlots`,
`Event::slotSound`, `fx::System::slotSound` from birth lists and every clip span (Lara, enemies, script objects),
`GameSound::slotSound` (logged `slot sound <object> owner o slot s`); `fx::System::ownerStopped` (streamed-out intros)
and departed enemies stop them. fx_fire / fx_water_spout slots without records are played by scripts (§9.3).

Measured (ou-game at 160×120 under Xvfb, `--music-wav` with the Music bus at 0, 30 s, a walk / turn / jump / shoot
script; RMS of the Sfx + Voice mix) [O]:

| run | before | after | starts in 30 s after (silent) |
|---|---|---|---|
| `--chapter 0` (l3_main_bedroom) | −99.4 dB | −29.7 dB | 503 anim (75: material 1 has DTP 0 in lara.drm DTP 2305 = silent by data), 20 sfxmarker, 1 script fire loop (was 2439 restarts), 3 slot |
| `--load chapter-1` (l1_seatop) | −76.8 dB | −20.2 dB | 142 anim (0) |
| `--load chapter-2` (l2_cliffclimb) | −71.0 dB | −15.2 dB | 871 anim (3), 13 sfxmarker, 7 slot (waterfalls) |

### 9.15 FMOD DSPs, sound categories, SFX reverb [V-exe 0x587620 SOUND_CreateDspForEffectType / 0x582EC0 SOUND_SetDspEffectParams / 0x58DAD0 SoundEffect_AttachDsp / 0x58DD80 SoundCategories_Update / 0x586DB0 SOUND_InitFmod / 0x582200 SfxReverb_Attach / 0x582270 SOUND_SetSfxReverbParams / 0x582B70 SOUND_SetReverbEnvironment; V-data]

- **Effect types** (0x587620 SOUND_CreateDspForEffectType → System::createDSPByType): 1 chorus, 2 compressor, 3 distortion, 4 echo, 5 parametric EQ,
  6 flange, 7 highpass, 8 lowpass, 9 normalize, 10 pitch shift, 11 (Free)reverb; 0 or other = no DSP. 0x582EC0 SOUND_SetDspEffectParams sets the
  parameters from `params*` (seconds × 1000 → ms for chorus/echo/normalize delays, compressor makeup × 100, bytes →
  float); `audio::Effect` keeps them in FMOD parameter order. Highpass / lowpass: {cutoff Hz, resonance}; EQ {centre Hz,
  bandwidth octaves, linear gain}.
- **Effect nodes** (0x58DEF0 cdc::SoundPlexEffect::SoundPlexEffect → 0x58DAD0 SoundEffect_AttachDsp): an own channel group with the DSP added (ChannelGroup::addDSP), the child plays
  into it. Survey (`ou-audio scan`, 25 138 SoundPlex DTPs in the install; test `AudioReal.EffectAndOscillatorNodesAllUnits`:
  6147 in the 82 units + lara / generalbank / motorcycle): 8 Effect nodes in the units, 4 without a DSP, 2 highpass
  (2500 Hz, l2_cliffhall(_b) DTP 11053), 2 lowpass (7000 Hz, DTP 11054); the install adds lowpasses at 1825 / 2182 Hz.
  No other type occurs. The 2–3 Oscillator nodes have duration ≤ 0 (silent).
- **Sound categories**: globalsoundinfo object data (ObjectBase +0xC8) +4 count 77, +8 records of 0x84: +0x68 parent
  (-1 root, walked by 0x5832C0 SoundCategory_IsDescendantOf), +0x7C effect {u16 type, u16, params*} attached by 0x58DD80 SoundCategories_Update each update. Only 58
  (parametric EQ 175 Hz, 3.5 oct, ×1.75) and its child 59 (8200 Hz, 4.4 oct, ×0.2) carry one; 18 Assignments name
  category 59. Ours: a voice runs its Effect nodes (inner first), then its innermost Assignment's category chain up to the
  root [I: the group order].
- **Category tree** [V-data, `globalsoundinfo`]: root 0 → 1 music, 4 sfx, 7 voice. Music: 1 → 2 → 3 → 10 game music (11, 12, 13). Sfx: 4 → 5 → 6 → 14
  world sfx (15-63: Lara's footsteps 40/41, Lara's body sounds 33/34/38/42, ambience, objects); 4 → 8 → 9 → 64 (65-76: 66 unit object sounds, 69 Lara's
  vocal efforts, `VO\Lara\Lara_badwater`); 4 → 53 menu side (54, 56 menu/UI sounds in generalbank DTPs 100/101/140; 57 → 70 help lines `sc_xx`
  hint/answer, 71). Voice: 7 → 25 movie (cinematic streams).
- **Category index** [V-exe]: globalsoundinfo +0x24 (pointer at [[0xCCDEA0]+0x24]) = {music 1, sfx 4, voice 7, +0x0C game music 10, +0x10 game sfx 14,
  +0x14 movie 25, +0x18 53, +0x1C −1, then a pause list 6, 25, 3, 9}. Music stems take index +0x0C (0x591C30, channel params 0x595EC0 at 0x591DBB);
  cinematic streams take +0x14 (CINEMATICS.md §5).
- **Category records** (0x8A80D8 = {records, count 77}, 0x5832B0 gets one): +0x00 volume, +0x04 a second volume [U], +0x64 runtime volume block
  (0x571920 returns it), +0x68 parent, +0x70 / +0x74 fades {float* value, target, secondsLeft} on +0x00 / +0x04, +0x7C effect.
  0x589880 SoundCategories_UpdateFades (from 0x58DD80 SoundCategories_Update ← 0x5954D0 Sound_Update(dt), call 0x595568) steps each running fade
  linearly: value += (target − value) · dt / left, left −= dt, value = target at the end. Playing voices keep running; only the volume moves.
- **`soundgroup` natives** (script type 98; 0x7AD070 NtSoundGroup_ScriptType::RegisterNatives; the member's init value is a category number):
  fn 1 FadeVolumeTo(target, seconds) 0x79C6B0 → 0x4AA7B0 → 0x587770; fn 2 the same on +0x04 [U] (0x5877B0); fn 3 FadeVolumeBy (0x587800);
  fn 4 +0x04 By (0x587840); fn 0 thunk 0x796FD0 [U]. The first pushed value is the target, the second the seconds. Animation events can fade
  categories too (0x5B2160 / 0x5B21A0: frames / 30 s, volume / 100; called from 0x5B6640). Ours: `script::Runtime` keeps one fade per
  category (fn 1 / 3; 0 s at once), steps it every tick and hands the volumes to `GameSound`, which sets `Mixer::setCategoryGains` (each
  category times its parents, ramped over the tick); voices carry `PlayParams::category`. A level change, load or quit resets them
  (`Runtime::stopAudio`, as 0x5895F0); a level change with uigamedata 17 set keeps them and every sound (CINEMATICS.md "Transitions").
- **SFX reverb**: at init (0x586DB0 SOUND_InitFmod) a FMOD_DSP_TYPE_SFXREVERB unit is created and hung on the master group's DSP head
  with dry level −10000 mB (0x582200 SfxReverb_Attach), i.e. a wet send. Each update 0x582270 SOUND_SetSfxReverbParams sets its 13 I3DL2 parameters from the
  environment block globalsoundinfo +0x2C reverbEnvironment (default room −10000 mB = off). The script `reverb` native 1 (0x4AA750 ScriptNative_Reverb →
  0x582B70 SOUND_SetReverbEnvironment) copies 13 words over that block: soundvolumes' vt 58 calls it on a member of the unit's globals script (e.g.
  +16, its value points to inline floats in the unit DRM). Replay pool_to_ragnarok [O, log]: tick 100 `reverb
  l4_ragnarok_room: room -2538 mB, decay 2.01 s, reverb 2000 mB` (room HF −1918, HF ratio 0.20, diffusion 60, density 92,
  HF ref 12000). The preset path 0x582B90 SOUND_SetFxReverb ("FX Reverb changed", index 0..9 from saves / unit data) only stores an index
  that nothing applies to the DSP [I]; registry `UseReverb` [U].
- **Ours** (`audio::Dsp`, `audio::SfxReverb`, `Mixer::setReverb`): biquads per voice; the reverb is a Freeverb-style tank
  whose comb feedback gives the decay time, HF damping the HF ratio, an input one-pole the room HF, pre-delays the
  reflections / reverb delays [I: FMOD's I3DL2 algorithm and loudness are not reproduced; density and rolloff ignored].
  World voices of the Sfx and Voice buses feed it, music does not [I]. It is reset to off on leaving play. Render a DTP
  offline: `ou-audio render <game> 'pc-w\l2_cliffhall.drm' --id 11054 -o out.wav [--reverb <13 values from the log>]`.

### 9.16 Physics joint sounds (doors, gates, levers, gears, plates) [V-exe 0x4F2B00 JointSoundManager::Register / 0x4F3540 JointSoundManager::Update / 0x4F2840 JointSound_UpdateContact / 0x4E76A0 PhysicsJoint_UpdateLimits; V-data]

Moving uber sections and rigid bodies are heard through their Havok joints, not their animations.

- **Registration.** Uber joint records (0x74 bytes, created by state action 9 / `multibody` 0x4D8340 Uber_ReadMultibodyJoints → 0x4D8000 Uber_CreateJoint) hold
  +0x10 a SoundPlex and +0x24 soundWhere where it plays; 0x4D8000 Uber_CreateJoint hands them to the joint-sound manager (global 0xA14028 g_JointSoundManager, built by
  0x4F3410 JointSoundManager_Init at physics init) with 0x4F2B00 JointSoundManager::Register(joint, sound, where) and sets joint flag 0x800 (0x4D9AB0 PhysJoint_SetSoundFlag). Class-34 rigid
  bodies do the same from their joint record (physical data +0x2C jointRecord → +0x64 sound, +0x61 where; 0x6B6440 RigidObject_CreatePhysics); the rope
  joint 0x493B50 RopeJoint_Init registers too [U: not decoded]. 0x4F2B50 JointSoundManager_RemoveJoint drops a joint when it goes (0x4D6220 Physics_RemoveJointById, 0x4D5120 Uber_RemoveAllJoints, the world's
  joint-removed callback 0x48E1E0). Where (0x4F1E10 JointSound_GetPosition): 0 the pivot in body A's frame (the world: fixed), 1 in body B's,
  2 halfway. Survey (all 794 object DRMs, joints reachable from state actions and transitions): 230 uber joint records,
  every one with a sound; 85 not a TimeIn (silent) — doors (ma_uo_bedroom_door, ma_rb_shadow_door_b, ar_ei_thor_slide /
  valgrind doors, ms_rb_tomb_door), gates (ms_ani_entrance_gate, chapel gates), levers (ar_uo_wall_lever,
  ca_ei_lever_grapple_post), cog wheels, calendars, valgrind column rings, the shiva scales and statue arms, mirrors, grapple
  wall handles, thor towers and blocks; class 34: ms_rb_tomb_gate / tomb_lock (l1_baldrs_tomb gate 45, locks 69 / 70),
  the press plates, ca_rb_traproom_door, ca_rb_crusher_slim, ca_rb_wall_hpole_door, ar_rb_jammed_gear,
  ca_rb_calendar_center_a, ca_rb_active_throne_b. Push blocks' joints (type 7) are TimeIns except ma_pu_thor_pillar's.
- **The graphs** are Overlaps of layers under Reactions on the sound instance's game parameters (§9.1 type 9): parameter
  0 = instance +0x28 params (impact), 1 = +0x2C linearSpeed (linear speed, units/s), 2 = +0x30 angularSpeed (angular speed, degrees/s). E.g.
  ms_ani_entrance_gate: three Envelope loops on parameter 1 (1..3 units/s → volume 0..0.5 / 0.4 / 0.8, pitch on 0..5) and
  a clunk on parameter 0; ms_rb_tomb_door: creaks on parameter 2 in bands (0.01..1 zero below / zero above) and hits on 0;
  sa_uo_shiva_left_scale: three layers on parameter 2 (0.01..2 degrees/s).
- **Every frame** (0x4F3540 JointSoundManager::Update from the game loop): 0x4F3120 JointSoundManager_CollectContacts makes a contact for each registered joint whose bodies are both
  awake (body +0x15C flags bit 0 clear, 0x4D9000 PhysBody_IsAsleep; 0x4D8FD0 PhysBody_ClearFixed wakes, 0x4D8FF0 PhysBody_Sleep puts to sleep) and 0x4F22C0 JointSound_FillContact fills it by engine
  joint type: 1 (hinge) parameter 2 = relative angular velocity · axis (0x4DA560 PhysJoint_GetRelAngularSpeed) × 57.2958; 3 (prismatic) parameter 1
  = relative linear velocity · axis (0x4DA5F0 PhysJoint_GetRelLinearSpeed); 2 both; 0xB (fixed), 5, 8, 9, 0x10, 0x11 other measures. Contacts are
  sorted by body pair (0x4F20E0 JointSound_MakeBodyPairKey key), merged (0x4F3450 JointSound_MergeDuplicateContacts), matched with last frame's (0x4F31A0 JointSound_MatchPreviousContacts hands the voices over);
  0x4F32E0 JointSound_ReleaseGoneContacts releases channel 1 of the contacts that went (0x5527F0 cdc::ResolveDecompressor::Slot4_ReleaseRequest(4)) and runs 0x4F2CD0 JointSound_UpdateContact_4F2CD0 → 0x4F2840 JointSound_UpdateContact on the rest:
  channel 1 (rolling) starts when the contact has no live voice and gets parameters 1 / 2 and the position every frame;
  channel 0 (impact) starts on a frame with an impact (else, when it lives: the stronger impact replaces parameter 0, a
  weaker one sets 0). Both play the same graph, so a voice hears only its own layers.
- **Impacts.** The Havok constraint setup (0x4E76A0 PhysicsJoint_UpdateLimits) checks each limited axis (flag 2): inside lo < x < hi → state 0;
  found at a limit after being inside → state 1 / 2, and with flag 0x800 the world's joint-impact callback (+0x201C jointImpactCallback =
  0x48E1C0 → 0x4F2E40 JointSound_OnJointImpact) gets {joint, speed along the axis (rad/s or units/s), 0, upper?}; 0x4F2200 JointSound_InitImpactContact makes a channel-0
  contact with that speed (× 57.2958 for angular joints).
- **Joint FX** (record +0x60 fxOn on, +0x64 fxBody body, +0x68 linearThreshold / +0x6C angularThreshold linear / angular thresholds, +0x70 eventList event list; 0x4D5E60 JointFx_Update):
  event records with selector 0 run at creation, 9 / 0xB when the angular speed rises above / falls below +0x6C, 10 / 0xC
  for the linear one (0x5BA1C0 ObjectEvents_RunWithMatrix). Only 8 joints have them (ar_ei_thor_valgrind_door, ms_ani_tentacle_gearl, the shiva
  scales, ca_uo_thor_statue_arms), all effect records (particles), no sounds [V-data]; not run by ours.
- **Ours** (`formats::UberJoint::sound`, `physics::ObjectPhysics::jointSound`, `game::World::jointSounds`,
  `game::LimitHit`, `game::WakeTimer`, `GameSound::jointSounds`): every tick after the physics step, each simulated uber
  joint (hinge / prismatic) and each class-34 joint the game moves (press plates, `multibody` motor joints, hinge doors)
  that has a sound and is awake — moving (uber joints: above 1 unit/s or 1 degree/s), or within 0.5 s of moving; a joint
  never seen moving (spawned at rest) is asleep, as a settled Havok body is deactivated [I: Havok's thresholds and timer,
  body +0x108 sleepTimer; our Jolt joint bodies never sleep] — is listed with its speed (hinge degrees/s, prismatic units/s, signed) and an impact when it
  reached a limit this tick (the speed before the step [I]; a joint found at a limit is no impact; limits within 0.5 units
  / 0.25 degrees [I]); GameSound keeps the two voices per joint as 0x4F2840 JointSound_UpdateContact does and releases them when the joint leaves
  the list (logged `joint sound <object> uid u joint j start / impact / stop`). Multi-axis uber joints (types 5 / 7:
  shiva scales, push blocks) and fixed joints are not simulated, so they stay silent [U]; rigid-body collision sounds
  (0x48DF90 PhysWorld_ProcessCollisionContacts: contacts with material-pair sounds 0x5893D0 CollisionSound_PlayMaterialPair, dust 0x4F1EB0 JointSound_SpawnDust) are not done.

## 10. Validation

| Data | Loader rejects (`cdc::FormatError`) | Enforced by |
|---|---|---|
| IMA ADPCM | — (decoder clamps step index and saturates samples) | `Ima.XboxKnownVector`, `Ima.CrystalDynamicsKnownVector`, `Ima.StepClampAndSaturation`, `Ima.StrideInterleaves` |
| FSB4 (`parseFsb4`, `decodeSample`) | bad magic; bank past the data; sample count > header bytes / 8; a sample header truncated or < 0x50 bytes; sample data out of bounds; multichannel IMA ADPCM; ADPCM or PCM data shorter than the sample count; unsupported sample mode | `Fsb4.TruncationThrows` (every prefix, overlong dataSize, overlong count), `Fsb4.ParsesAndDecodesSyntheticBank`, `Fsb4.BasicHeadersShareFirstSampleFormat` |
| DRM Wave (`decodeWave`) | not exactly one FSB4 sample; truncated section | `Wave.UsesSectionSampleRate` (cut by 1 byte, 8-byte section) |
| `.mul` (`decodeMul`) | header < 0x800; sample rate outside 1 000..192 000 or channels outside 1..12; a packet past the data; a bad sound packet or one out of sequence (start sample); a bad cinematic frame / header / header size; a bad subtitle length or language | `Mul.TruncationAndCorruptionThrow` (short header, cut packet, wrong start sample, zero channels), `Mul.DecodesChannelsAndSubtitles`; real `AudioReal.LaraVoiceLine`, `AudioReal.SubtitleMatchesLocals`, `CineReal.AllStreamsDecodeToTheEnd` |
| `.mus` (`parseMus`) | magic ≠ `Mus!`; unsupported version; truncation anywhere; a VLQ longer than 4 bytes; a bad status byte; an event past the data; sequence magic ≠ `QSMa`; tempo < 1 000 or ppqn 0; a short meta event; a stem index out of range; a bad label or loop-break target | `Mus.TruncationAndBadDataThrow` (every prefix, version, goto past the label table), `Mus.ParsesSyntheticScript`, `AudioReal.MusParsesAll75` (all 75 in the install) |
| SoundPlex / sfxmarkers | lenient readers; see §9 | `AudioReal.SoundPlexVoiceDtps`, `AudioReal.SfxMarkersAllUnits`, `AudioReal.EffectAndOscillatorNodesAllUnits` |

### 9.17 Lara movement-voice audit

`ou-lara-voice` (`tools/re/lara_voice_dump.cpp`) lists every Lara anim-event sound for an outfit as
event → DTP → Wave (header rate, FSB rate, channels, frames), and `tools/re/lara_voice_f0.py` measures
the median voiced pitch of the decoded Waves. Findings [V-data]:

- 22 014 events in lara.drm and the nine outfit DRMs. Every Wave id they reach is in lara.drm, mono, and
  decodes identically in all nine outfit DRMs. A scan of 1 048 DRMs found no Wave id that means
  different audio in two DRMs.
- Voice efforts use semitone offset 0 ± 0.5 only. Header rate and FSB rate differ for exactly the
  voice families (22050 vs 44100). The fix is the playback-rate rule in §3.
- At the FSB rate the effort Waves measure in a female range, like the `vo\Lara\B_L_CHP_S_*` `.mul`
  efforts (280–520 Hz). `B_L_GRUNT_D` measured ~120–135 Hz at the header rate.
