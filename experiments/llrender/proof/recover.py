# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy v1 packets, repairing only IEEE negative zero in typed float fields."""
import argparse
import json
from pathlib import Path
import tempfile

from replay import Reader, decode, parse, require, sha


class SignedZeroReader(Reader):
    # Offset, count and scalar size of the contiguous floats in each mixed v1 record.
    floats = {"4s5I3d": (24, 3, 8), "2I16f": (8, 16, 4), "6f": (0, 6, 4),
              "10f": (0, 10, 4), "8fI": (0, 8, 4), "4Ii3I16f": (32, 16, 4),
              "ii10f": (8, 10, 4)}

    def __init__(self, source):
        super().__init__(bytearray(source))
        self.changed = 0

    def get(self, fmt):
        if fmt in self.floats:
            offset, count, size = self.floats[fmt]
            start = self.at + offset
            end = start + count*size
            negative = b"\0"*(size-1)+b"\x80"
            if self.data.find(negative, start, end) >= 0:
                for at in range(start, end, size):
                    if self.data[at:at+size] == negative:
                        self.data[at+size-1] = 0
                        self.changed += 1
        return super().get(fmt)


def recover(source):
    reader = SignedZeroReader(source)
    parse(reader)
    return bytes(reader.data), reader.changed


def copy_packets(folder, dest):
    require(not dest.exists(), "destination must be new")
    paths = sorted(folder.glob("*.m1"), key=lambda p: int(p.stem))
    require(paths and not list(folder.glob("*.partial")), "incomplete recording")
    records = []
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp) / "packets"
        stage.mkdir()
        for path in paths:
            raw = path.read_bytes()
            data, changed = recover(raw)
            sample = decode(data)
            require(path.name == f"{sample.tick}.m1", "mismatched sample")
            (stage/path.name).write_bytes(data)
            records.append(dict(tick=sample.tick, source_sha256=sha(raw), sha256=sample.digest,
                                signed_zeros=changed))
        (stage/"repairs.json").write_text(json.dumps(records, indent=2)+"\n")
        stage.rename(dest)
    print(f"{len(records)} packets, {sum(r['signed_zeros'] for r in records)} signed zeros repaired")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folder", type=Path)
    p.add_argument("dest", type=Path)
    args = p.parse_args()
    copy_packets(args.folder, args.dest)
