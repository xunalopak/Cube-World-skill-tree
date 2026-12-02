"""Ajoute des personnages prêts à jouer à la sauvegarde isolée du mod."""

import sqlite3
import struct
import sys
import zlib
from contextlib import closing
from pathlib import Path


ITEM_SIZE = 0x118
NAME_OFFSET = 0x3E + 13 * ITEM_SIZE
CLASSES = (b"Guerrier", b"Rodeur", b"Mage", b"Voleur")
STARTER_WEAPONS = ((0, 1), (6, 2), (0xA, 2), (3, 1))


def item(kind=0, variant=0, material=0):
    raw = bytearray(ITEM_SIZE)
    raw[0], raw[1], raw[0xD], raw[0x10] = kind, variant, material, 1
    return raw


def character_name(raw):
    if len(raw) < NAME_OFFSET + 4 or raw[:4] != b"\x01\x00\x00\x00":
        raise ValueError("Format de personnage Alpha inconnu")
    count, = struct.unpack_from("<I", raw, NAME_OFFSET)
    start = NAME_OFFSET + 4
    if count > 15 or len(raw) < start + count:
        raise ValueError("Nom de personnage de test illisible")
    return raw[start:start + count]


def character(role, level, name):
    equipment_index = role - 1
    weapon, material = STARTER_WEAPONS[equipment_index]
    gear = [item() for _ in range(13)]
    gear[7] = item(3, weapon, material)
    if role == 1:
        gear[6] = item(3, 0xD, 1)
    if role == 4:
        gear[6] = item(3, weapon, material)
    gear[8], gear[9], gear[10] = item(9, 0, 0xC), item(9, 0, 0xB), item(0x18, 0, 1)
    spec = int(role == 1)
    hp = 200 * (2 ** (3 * (1 - 1 / (1 + (level - 1) * 0.05)))) * (1.625, 1.1, 1.0, 1.2)[equipment_index]
    header = struct.pack("<I24x12xfiiBBfI", 1, hp, 0, level, role, spec, 0.0, 0)
    appearance = struct.pack("<iB3xii4B", 1, 0, 0, 0, 0x55, 0x3E, 0x32, 0)
    inventory = struct.pack("<iii", 4, 1, 5) + item(1, 1) + struct.pack("<3i", 0, 0, 0)
    # Coins, platinum, formulas, world positions, current world, mana cubes, and skills.
    progression = struct.pack("<19i", *([0] * 7), 11, *([0] * 11))
    record = header + b"".join(gear) + struct.pack("<I", len(name)) + name + appearance + inventory + progression
    assert character_name(record) == name and struct.unpack_from("<iB", record, 0x30) == (level, role)
    return zlib.compress(record)


def append_records(path, records, name_of, expected):
    if path.resolve() != expected:
        raise ValueError(f"Sauvegarde hors de la copie de test : {path}")
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("BEGIN IMMEDIATE")
        db.execute("CREATE TABLE IF NOT EXISTS blobs(key TEXT PRIMARY KEY, value BLOB)")
        rows = dict(db.execute("SELECT key, value FROM blobs"))
        count, = struct.unpack("<i", rows.get("num", b"\0" * 4))
        if count < 0 or count > 10000:
            raise ValueError("Nombre de sauvegardes de test invalide")
        present = {name_of(rows[str(index)]) for index in range(count) if str(index) in rows}
        additions = [(name, blob) for name, blob in records if name not in present]
        for index, (_, blob) in enumerate(additions, count):
            db.execute("INSERT INTO blobs VALUES (?, ?)", (str(index), blob))
        if additions:
            db.execute("INSERT OR REPLACE INTO blobs VALUES (?, ?)", ("num", struct.pack("<i", count + len(additions))))
        return len(additions)


def main():
    destination = Path(sys.argv[1]).resolve()
    expected = Path(__file__).resolve().parent / "copie-test" / "Save"
    if destination != expected:
        raise SystemExit("Outil réservé à la sauvegarde de copie-test.")
    presets = [(role, level, label + b" N" + str(level).encode())
               for role, label in enumerate(CLASSES, 1) for level in (5, 10)]
    added = append_records(destination / "characters.db",
                           [(name, character(role, level, name)) for role, level, name in presets],
                           lambda value: character_name(zlib.decompress(value)), expected / "characters.db")
    name = b"Entrainement"
    world = struct.pack("<I", len(name)) + name + struct.pack("<5i", 26879, 0, 0, 0, 0)
    append_records(destination / "worlds.db", [(name, world)],
                   lambda value: value[4:4 + struct.unpack_from("<I", value)[0]], expected / "worlds.db")
    print(f"Sauvegarde de test prête ({added} nouveau(x) personnage(s)).")


if __name__ == "__main__":
    main()
