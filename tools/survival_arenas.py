"""Prepare local Survival-only packages from the installed PAL game data."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

ARENAS = {
    "Rlevel0_1": ("survival_01_arena", "Incident at the Arena"),
    "Rlevel1_1": ("survival_02_villa", "Senator Cicero's Villa"),
    "Rlevel1_2": ("survival_03_vineyards", "The Senator's Vineyards"),
    "Rlevel4_4b": ("survival_18_colosseum", "Showdown at the Arena"),
}
# No triggers, spawners, templates, active doors, watchers, cutscenes, world links
# or story logic. Entries outside the spatial object list never get linked.
ALLOWED = {2100, 2200, 3100, 3200, 3201, 3210, 3215, 3220, 4140, 4200, 5010}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def convert(blob, level):
    header = bytearray(blob[:64])
    check(header[:8] == b"CLIMAX-\0", "Expected PAL level")
    count, size, packed, reloc = struct.unpack_from(">4I", header, 8)
    check(size < 32000000 and count < 2000000 and 64+packed+reloc == len(blob), "Invalid bounds")
    data = bytearray(zlib.decompress(blob[64:64+packed]))
    table = zlib.decompress(blob[64+packed:])
    check(len(data) == size and len(table) == count*4, "Bad container")

    def word(at):
        return struct.unpack_from(">I", data, at)[0]

    def objects():
        node = word(64)
        visited = set()
        while node:
            check(node not in visited and node%4 == 0 and node+44 <= size, "Invalid object chain")
            visited.add(node)
            yield node
            node = word(node)

    check((word(0),word(4)) == (1,100), "Unexpected root")
    records = list(objects())
    if level == "Rlevel0_1":
        # The opening arena has only a quick start. Reuse its transform as
        # a normal start in this package without loading the opening script.
        points = [n for n in records if word(n+12) == 4140]
        check(len(points) == 1, "Unexpected opening arena starts")
        offset = word(points[0]+16)+16
        check(word(offset) == 1, "Unexpected quick start flag")
        struct.pack_into(">I",data,offset,0)
    # The Villa courtyard loses its collision boundary if its gate leaves
    # are removed with the story actors. Keep only the stationary leaves,
    # pin both keyframes to the authored closed pose and omit all triggers.
    gates = {}
    if level == "Rlevel1_1":
        gates = {799: ("Entrance Door L", 0), 1232: ("Entrance Door R", 0),
                 2: ("Toll Gate Door 1", 1), 33: ("Toll Gate Door 2", 1),
                 886: ("Small Door 20 L", 0), 1132: ("Small Door 20 R", 0)}
    kept = []
    starts = 0
    for node in records:
        kind = word(node+12)
        object_id = word(node+20)
        if kind == 4070 and object_id in gates:
            label, closed = gates.pop(object_id)
            base, params = word(node+4), word(node+16)
            check(data.startswith(label.encode()+b"\0",word(node+8)) and base and base+48<=size
                  and params and params+248<=size and word(params+16)==2
                  and word(params+20)==params+72 and word(params+84)==params+160
                  and word(params+92)==params+112 and word(params+180)==params+200,
                  "Unexpected Villa door animation")
            first, last = params+112, params+200
            pose = (first,last)[closed]
            # Object axes and animation axes differ. Copy only translation
            # into the object matrix, preserving the original orientation.
            for axis in (12,28,44):
                data[base+axis:base+axis+4] = data[pose+axis:pose+axis+4]
            data[first:first+48] = data[last:last+48] = data[pose:pose+48]
        elif kind not in ALLOWED or not word(node+4):
            continue
        if kind == 4140:
            # Let the existing Survival floor and sight checks choose the
            # primary anchor from the authored normal player starts.
            if starts >= 8 or word(word(node+16)+16) or (level != "Rlevel0_1" and data.startswith(b"Player Quick",word(node+8))):
                continue
            if level == "Rlevel1_1" and object_id not in (381,407):
                continue  # other checkpoints are outside the enclosed courtyard
            starts += 1
        kept.append(node)
    check(not gates, "Missing Villa gates")
    check(starts > 0, "No usable start")
    # Change links only. Remove the relocation for the new null tail.
    # Preserve run encoding everywhere else to limit import workspace.
    fields = set()
    out = bytearray()
    for_words = iter(x[0] for x in struct.iter_unpack(">I",table))
    for value in for_words:
        if value >> 31:
            start = next(for_words)
            run = [start+i*(value&1023) for i in range((value>>10)&0x1fffff)]
            if kept[-1] not in run:
                out.extend(struct.pack(">II",value,start))
            else:
                for offset in run:
                    if offset != kept[-1]:
                        out.extend(struct.pack(">I",offset))
            fields.update(run)
        else:
            fields.add(value)
            if value != kept[-1]:
                out.extend(struct.pack(">I",value))
    removed = set(records)-set(kept)
    check(not any(word(x) in removed for x in fields-set(records)-{64}), "Secondary links to removed objects")
    for at, target in zip([64]+kept, kept+[0]):
        check(not target or at in fields, "Missing relocation")
        struct.pack_into(">I",data,at,target)
    check(list(objects()) == kept, "Bad Survival list")
    packed_data, packed_pointers = zlib.compress(data, 2), zlib.compress(out, 2)
    struct.pack_into(">4I",header,8,len(out)//4,size,len(packed_data),len(packed_pointers))
    return bytes(header)+packed_data+packed_pointers, (len(records),len(kept),starts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install",type=Path)
    parser.add_argument("levels",choices=ARENAS,nargs="+")
    args = parser.parse_args()
    for level in args.levels:
        name, title = ARENAS[level]
        src = args.install / "game_data/files/Levels" / (level+".ssw")
        package, counts = convert(src.read_bytes(), level)
        target = args.install / "CustomLevels" / name
        target.mkdir(parents=True,exist_ok=True)
        meta = dict(schema=1,id=name,display_name=title,base_level=level,modes=32,
                    map_sha256=hashlib.sha256(package).hexdigest(),map="map.ssw",preview="")
        for file, payload in [(target/"map.ssw",package),(target/"level.json",json.dumps(meta,indent=2).encode())]:
            if file.exists():
                check(file.read_bytes()==payload, f"Existing local file differs: {file}")
            else:
                with file.open("xb") as stream:
                    stream.write(payload)
        print(level, counts, meta["map_sha256"])


if __name__ == "__main__":
    main()
