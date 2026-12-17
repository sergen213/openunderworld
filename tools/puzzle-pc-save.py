#!/usr/bin/env python3
"""Read retail Underworld .TRUSave checkpoints and reward counters as JSON lines. Never import a save."""
import argparse
import binascii
import json
import math
from pathlib import Path
import struct


# The container uses CRC-32/BZIP2 (MSB first), unlike native saves. Reverse each
# byte going in and the entire result coming out of the reflected CRC routine.
REVERSE = bytes(int(f"{n:08b}"[::-1], 2) for n in range(256))


def checksum(data):
    crc = binascii.crc32(data.translate(REVERSE))
    return int.from_bytes(crc.to_bytes(4, "little").translate(REVERSE), "big")


def save_buffer(path):
    # SaveContainer_ReadStep 0x6DB9B0; the optional RGMH wraps the same PCUD.
    with path.open("rb") as stream:
        start = stream.read(12)
        if start == struct.pack("<4sII", b"RGMH", 1, 0x2028):
            stream.seek(0x2028)
        else:
            stream.seek(0)
        header = stream.read(28)
        if header[:20] != struct.pack("<4sI4sII", b"PCUD", 0x100, b"SURT", 0x100, 1) or len(header) != 28:
            raise ValueError("not a retail PC Underworld save")
        table_crc, header_crc = struct.unpack_from("<II", header, 20)
        table = stream.read(12)
        if len(table) != 12 or checksum(header[:24]) != header_crc or checksum(table) != table_crc:
            raise ValueError("damaged PCUD header or table")
        size, offset, expected = struct.unpack("<III", table)
        if size != 0x140000 or offset < stream.tell():
            raise ValueError("invalid SAVE block bounds")
        stream.seek(offset)
        data = stream.read(size)
        if len(data) != size or checksum(data) != expected:
            raise ValueError("damaged SAVE buffer")
    used, = struct.unpack_from("<I", data, 0x1357F4)
    block, _, _, version = struct.unpack_from("<IIHH", data)
    if not 0x41028 <= used <= 0x1357F4 or block != (0x41028 // 4 << 8) | 6 or version != 0xC2C:
        raise ValueError("missing or unsupported game-state block")
    return memoryview(data)[:used]


def checkpoint(state):
    unit, uid = struct.unpack_from("<128si", state, 0x10)
    # 0x5DB6A0: the 2048-bit store is shared. Only these IDs appear in the
    # retail level reward groups; 59..78 are unplaced, higher flags are not items.
    rewards = [i for i in range(1, 206) if not 59 <= i <= 78 and state[0x3ED90 + i // 8] & (1 << (i % 8))]
    treasures = struct.unpack_from("<8I", state, 0x3EED0)
    relics = struct.unpack_from("<8I", state, 0x3EF10)
    both = struct.unpack_from("<8I", state, 0x3EF50)
    if (both[0] != len(rewards) or sum(treasures[1:]) != treasures[0] or sum(relics[1:]) != relics[0]
            or any(t + r != total for t, r, total in zip(treasures, relics, both))):
        raise ValueError("inconsistent world reward flags or category totals")
    return dict(unit=unit.partition(b"\0")[0].decode("ascii"), checkpoint=uid, treasures=treasures[0],
                relics=relics[0], area_treasures=treasures[1:], area_relics=relics[1:], reward_indices=rewards)


def section(data, uid, offset):
    """Read an explicitly located section pose in a type-4 block. Offsets vary with saved links."""
    cursor = 0
    while cursor + 4 <= len(data):
        header, = struct.unpack_from("<I", data, cursor)
        size = (header >> 8) * 4
        if size < 4 or cursor + size > len(data):
            raise ValueError("bad intro block size")
        if header & 255 == 4 and size >= 28 and struct.unpack_from("<i", data, cursor + 20)[0] == uid:
            if not 28 <= offset <= size - 32:
                raise ValueError("pose outside intro block")
            pose = struct.unpack_from("<3f4x4f", data, cursor + offset)
            if not all(map(math.isfinite, pose)) or abs(math.hypot(*pose[3:]) - 1) > 0.0001:
                raise ValueError("invalid section position or rotation")
            return pose
        cursor += size
    raise ValueError(f"no type-4 record for intro {uid}")


def motion(start, end):
    # q and -q represent the same orientation; two snapshots cannot reveal full turns.
    a, b = start[3:], end[3:]
    cosine = abs(sum(x * y for x, y in zip(a, b))) / (math.hypot(*a) * math.hypot(*b))
    return dict(delta=[end[i] - start[i] for i in range(3)],
                shortest_angle_deg=math.degrees(2 * math.acos(min(1, cosine))))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saves", type=Path, nargs="+")
    parser.add_argument("--motion", type=int, nargs=3, metavar=("UID", "OFFSET_A", "OFFSET_B"),
                        help="measure a saved section in two files, using decimal byte offsets from each intro block")
    args = parser.parse_args()
    if args.motion and len(args.saves) != 2:
        parser.error("--motion needs two saves")
    poses = []
    for index, path in enumerate(args.saves):
        try:
            data = save_buffer(path)
            row = checkpoint(data)
            if args.motion:
                poses.append(section(data, args.motion[0], args.motion[index + 1]))
            else:
                print(json.dumps(dict(slot=path.name, **row)))
        except (OSError, ValueError) as error:
            parser.error(f"{path}: {error}")
    if poses:
        print(json.dumps(dict(uid=args.motion[0], **motion(*poses))))


if __name__ == "__main__":
    main()
