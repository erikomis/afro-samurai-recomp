#!/usr/bin/env python3
"""Install an Afro Samurai save made on a real PS3 into a save tree the port reads.

    tools/install_savedata.py SRC DST [--keys FILE] [--level NAME --checkpoint N]

SRC is a save folder (BLUS30264, as a PS3 or a save tool exports it: AFRO_0.SAV,
PARAM.SFO, PARAM.PFD, ICON0.PNG, PIC1.PNG). DST is a savedata directory:
$PS3_GAMEDATA_ROOT/dev_hdd0/home/00000001/savedata. SRC is not changed; a save
already in DST under the same name is replaced, so point DST at a test tree,
never at your own saves.

On a console AFRO_0.SAV is a protected file: encrypted with a key that
PARAM.PFD holds, itself sealed with the title's secure file id. The runtime
keeps protected files in the clear and uses PARAM.PFD only to list them, one
name per line (the toolkit's libs/system/cellSaveData.c), so the file is
decrypted here and that list replaces PARAM.PFD.

The save's first bytes are the level it resumes in
(ps3/levels/corrupt_lord/corrupt_lord.ntg) and the word at 0x94 the checkpoint.
--level writes another level there: a folder under levels/ in ps3.psarc
(combatintro, corrupt_lord, corrupt_lord_b, kumagate, empty_seven,
empty_seven_b, eastpass, ninja_ninja, afrodroid, afrodroid_b, justicearena), or
for the two levels split in parts, folder/part (okiku/level_okiku1,
okiku/level_okiku2, school/level_school1 .. school/level_school3), with
--checkpoint (default 0) and --checkpoint-name (the name at 0x1C9, default
empty, as in the owner's working save). The check value at 0xB1C is written
again (save_crc), or the game calls the save damaged. Checked on the Mac
(2026-12-23): the Apollo save moved to each of the 14 levels at checkpoint 0
with an empty name loads, the parts included; nine start in play
(afrodroid, corrupt_lord_b, eastpass, empty_seven, empty_seven_b, kumagate,
school/level_school2 and 3, ninja_ninja) and five are still in their opening
scene at 90 s (combatintro, justicearena, okiku/level_okiku1 and 2,
school/level_school1). The rest of the save (progress, items) stays that of
SRC.

FILE (default ~/Library/Application Support/afro-samurai-recomp/keys/
savedata_keys.txt), key=value lines, mode 600, never in this repository:

    syscon_manager_key=<32 hex>   public, the key pfdtool uses for this format
    secure_file_id=<32 hex>       Afro Samurai's: 0F0F0F0F0F0F0F0F0F0F0F0F0F0F0F0F
                                  (pfdtool's and Apollo's games.conf)

From the PES 2013 port's tools/install_savedata.py (the PFD layout and the
entry-key derivation follow pfdtool).
"""
import argparse
import os
import shutil
import struct
import sys
import zlib

from Crypto.Cipher import AES

ENTRY_SIZE = 272
SKIP = {"PARAM.PFD"}
RENAME = {"icon0.png": "ICON0.PNG", "pic1.png": "PIC1.PNG"}
SAVE = "AFRO_0.SAV"
LEVEL_BYTES = 0x40      # the level path's field (NUL padded)
CHECKPOINT_AT = 0x94
CP_NAME_AT, CP_NAME_BYTES = 0x1C9, 0x30   # the checkpoint's name (CP_start, checkpoint_M4_start, or empty)
CRC_AT = 0xB1C                            # CRC-32 of [0, CRC_AT), big-endian
DEFAULT_KEYS = os.path.expanduser("~/Library/Application Support/afro-samurai-recomp/keys/savedata_keys.txt")


def read_keys(path):
    keys = {}
    with open(path, encoding="ascii") as f:
        for line in f:
            name, sep, value = line.strip().partition("=")
            if sep:
                keys[name] = bytes.fromhex(value)
    for name in ("syscon_manager_key", "secure_file_id"):
        if len(keys.get(name, b"")) != 16:
            sys.exit(f"{path}: no 16-byte {name}")
    return keys


def protected_files(pfd):
    """{name: (encrypted entry key, plain size)}; PARAM.SFO is in the clear."""
    capacity, _, used = struct.unpack(">QQQ", pfd[0x60:0x78])
    table = 0x78 + 8 * capacity
    files = {}
    for i in range(used):
        entry = pfd[table + i * ENTRY_SIZE:table + (i + 1) * ENTRY_SIZE]
        name = entry[8:73].split(b"\0")[0].decode("ascii")
        if name != "PARAM.SFO":
            files[name] = (entry[80:144], struct.unpack(">Q", entry[264:272])[0])
    return files


def entry_key(encrypted, keys):
    # pfdtool's pfd_get_entry_hash_key: the id with four constants woven in.
    iv, rest = bytearray(), iter(keys["secure_file_id"])
    for i in range(16):
        iv.append({1: 11, 2: 15, 5: 14, 8: 10}[i] if i in (1, 2, 5, 8) else next(rest))
    return AES.new(keys["syscon_manager_key"], AES.MODE_CBC, bytes(iv)).decrypt(encrypted)[:16]


def decrypt(data, key, size):
    if len(data) % 16:
        sys.exit("a protected file is not a whole number of AES blocks")
    aes = AES.new(key, AES.MODE_ECB)
    counters = aes.encrypt(b"".join(struct.pack(">QQ", i, 0) for i in range(len(data) // 16)))
    plain = aes.decrypt(data)
    return bytes(a ^ b for a, b in zip(plain, counters))[:size]


def save_crc(data):
    """The game's check value: reflected CRC-32 of everything before it, but
    started at 0 and without the final inversion (zlib's crc32 does both), so
    ~crc32(d, 0xFFFFFFFF). Found by testing CRC variants against three saves
    (the owner's, the Apollo one, and one the game wrote in a New Game run)."""
    return (~zlib.crc32(data[:CRC_AT], 0xFFFFFFFF)) & 0xFFFFFFFF


def with_crc(data):
    return data[:CRC_AT] + struct.pack(">I", save_crc(data)) + data[CRC_AT + 4:]


def set_level(data, level, checkpoint, cp_name=""):
    leaf = level.rstrip("/").split("/")[-1]
    path = f"ps3/levels/{level.rstrip('/')}/{leaf}.ntg".encode("ascii")
    if len(path) >= LEVEL_BYTES:
        sys.exit(f"level name too long: {level}")
    data = bytearray(data)
    data[0:LEVEL_BYTES] = path.ljust(LEVEL_BYTES, b"\0")
    data[CHECKPOINT_AT:CHECKPOINT_AT + 4] = struct.pack(">I", checkpoint)
    name = cp_name.encode("ascii")
    if len(name) >= CP_NAME_BYTES:
        sys.exit(f"checkpoint name too long: {cp_name}")
    data[CP_NAME_AT:CP_NAME_AT + CP_NAME_BYTES] = name.ljust(CP_NAME_BYTES, b"\0")
    return with_crc(bytes(data))


def describe(data):
    ok = struct.unpack(">I", data[CRC_AT:CRC_AT + 4])[0] == save_crc(data)
    return "%s, checkpoint %d %r, crc %s" % (
        data[:LEVEL_BYTES].split(b"\0")[0].decode("ascii", "replace"),
        struct.unpack(">I", data[CHECKPOINT_AT:CHECKPOINT_AT + 4])[0],
        data[CP_NAME_AT:CP_NAME_AT + CP_NAME_BYTES].split(b"\0")[0].decode("ascii", "replace"),
        "ok" if ok else "BAD")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--keys", default=DEFAULT_KEYS)
    ap.add_argument("--level")
    ap.add_argument("--checkpoint", type=int, default=0)
    ap.add_argument("--checkpoint-name", default="")
    a = ap.parse_args()
    keys = read_keys(a.keys)
    for need in ("PARAM.SFO", "PARAM.PFD", SAVE):
        if not os.path.isfile(os.path.join(a.src, need)):
            sys.exit(f"{a.src}: no {need}")
    with open(os.path.join(a.src, "PARAM.PFD"), "rb") as f:
        pfd = f.read()
    protected = protected_files(pfd) if pfd[:8] == b"\0\0\0\0PFDB" else {}
    dst = os.path.join(a.dst, os.path.basename(os.path.normpath(a.src)))
    tmp = dst + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    for name in os.listdir(a.src):
        if name in SKIP or name.startswith("."):
            continue
        with open(os.path.join(a.src, name), "rb") as f:
            data = f.read()
        if name in protected:
            encrypted, size = protected[name]
            data = decrypt(data, entry_key(encrypted, keys), size)
        if name == SAVE:
            if not data.startswith(b"ps3/levels/"):
                shutil.rmtree(tmp)
                sys.exit(f"{name} does not decrypt to a level path: wrong keys, or not an Afro Samurai save")
            if a.level:
                data = set_level(data, a.level, a.checkpoint, a.checkpoint_name)
            print(f"{name}: {describe(data)}")
        with open(os.path.join(tmp, RENAME.get(name.lower(), name)), "wb") as f:
            f.write(data)
    with open(os.path.join(tmp, "PARAM.PFD"), "w", encoding="ascii") as f:
        f.write(SAVE + "\n")
    shutil.rmtree(dst, ignore_errors=True)
    os.rename(tmp, dst)
    print(f"installed in {dst} ({len(protected)} protected file(s) decrypted)")


if __name__ == "__main__":
    main()
