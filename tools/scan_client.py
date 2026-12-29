#!/usr/bin/env python3
"""Offline scanner for CS:GO client.dll — econ-view reverse helpers.

Usage:  python scan_client.py <path-to-client.dll> > report.txt
Pure stdlib. Prints a text report: PE layout, RTTI name hits, big-write
fingerprints of the CEconItemView default ctor (def-index = 0xFFFF at
+490/+472, item-id = -1), every 1008-byte (0x3F0) allocation site with
context, and call sites of the econ update/attr functions (found via
the known-good patterns that already match this build).
"""
import struct
import sys

data = b""


def hexd(buf: bytes) -> str:
    return " ".join(f"{b:02X}" for b in buf)


def find_all(pat: bytes):
    out, i = [], 0
    while True:
        i = data.find(pat, i)
        if i < 0:
            return out
        out.append(i)
        i += 1


def mask_find(masked):
    """masked: bytes with None as wildcard."""
    n = len(masked)
    first = next(b for b in masked if b is not None)
    hits = []
    for pos in find_all(bytes([first])):
        if pos + n > len(data):
            continue
        if all(m is None or data[pos + j] == m for j, m in enumerate(masked)):
            hits.append(pos)
    return hits


def rel32_target(site: int, disp_off_in_site: int = 1) -> int:
    disp = struct.unpack_from("<i", data, site + disp_off_in_site)[0]
    return site + disp_off_in_site + 4 + disp


def ctx(pos: int, before: int = 16, after: int = 64) -> str:
    lo = max(0, pos - before)
    hi = min(len(data), pos + after)
    return f"  @{pos:#x}: ...{hexd(data[lo:pos])} [{hexd(data[pos:pos+16])}] {hexd(data[pos+16:hi])}"


def main() -> None:
    global data
    path = sys.argv[1] if len(sys.argv) > 1 else "client.dll"
    data = open(path, "rb").read()
    print(f"file: {path} size={len(data)} ({len(data)/1048576:.1f} MiB)")

    # ---- PE sections -----------------------------------------------------
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = pe + 24
    image_base = struct.unpack_from("<I", data, opt + 28)[0]
    print(f"image_base={image_base:#x} sections={nsec}")
    sections = []
    for i in range(nsec):
        s = opt + struct.unpack_from("<H", data, pe + 20)[0] + i * 40
        name = data[s:s + 8].rstrip(b"\0").decode("ascii", "replace")
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, s + 8)
        sections.append((name, vaddr, vsize, rptr, rsize))
        print(f"  {name:8s} va={vaddr:#010x} vsz={vsize:#x} raw={rptr:#x}+{rsize:#x}")
    text = next(s for s in sections if s[0] == ".text")

    def rva2off(rva):
        for _n, va, vs, rp, rs in sections:
            if va <= rva < va + max(vs, rs):
                return rp + (rva - va)
        return None

    def off2rva(off):
        for _n, va, vs, rp, rs in sections:
            if rp <= off < rp + rs:
                return va + (off - rp)
        return None

    # ---- RTTI names ------------------------------------------------------
    print("\n== RTTI / name strings (CEconItem) ==")
    for needle in (b"CEconItemView", b"CEconItemDefinition", b".?AVCEcon", b".?AUCEcon"):
        for pos in find_all(needle):
            lo = data.rfind(b"\0", 0, pos) + 1
            hi = data.find(b"\0", pos)
            name = data[lo:hi].decode("ascii", "replace")
            print(f"  @{pos:#x} (rva {off2rva(pos):#x}) {name!r}")

    # ---- ctor fingerprint: mov [reg+disp32], 0x0000FFFF (def index -1) --
    print("\n== mov [reg+490/472], 0xFFFF  (C7 /0 disp32 imm32) ==")
    for disp in (490, 472):
        pat = bytes([0xC7])
        sites = []
        for pos in find_all(pat):
            if data[pos + 1] & 0xC7 == 0x80:  # mod=10, reg=/0
                d = struct.unpack_from("<i", data, pos + 2)[0]
                imm = struct.unpack_from("<I", data, pos + 6)[0]
                if d == disp and imm == 0x0000FFFF:
                    sites.append(pos)
        for pos in sites:
            print(f"  disp={disp} @{pos:#x} reg={data[pos+1] & 7}")
            print(ctx(pos, 32, 96))

    # ---- 1008-byte alloc sites -------------------------------------------
    print("\n== push 0x3F0 / mov reg,0x3F0 (Alloc(1008) candidates) ==")
    for pat in (b"\x68\xf0\x03\x00\x00", b"\xb8\xf0\x03\x00\x00", b"\xbe\xf0\x03\x00\x00",
                b"\xba\xf0\x03\x00\x00", b"\xb9\xf0\x03\x00\x00"):
        for pos in find_all(pat):
            if text[3] <= pos < text[3] + text[4]:
                print(f"  @{pos:#x}")
                print(ctx(pos, 24, 80))

    # ---- known-good patterns from the cheat (already matched live) -------
    print("\n== known patterns (anchors) ==")
    # UpdateGeneratedMaterials ref: E8 ? ? ? ? A1 ? ? ? ? B9 ? ? ? ? 57 FF 50 ? ...
    # func = rel32 at +1  (the E8 itself is the call to something else; the
    # update func is the SECOND E8 at +25)
    upd_ref = mask_find([0xE8, None, None, None, None, 0xA1, None, None, None, None,
                         0xB9, None, None, None, None, 0x57, 0xFF, 0x50, None,
                         0x8B, 0xCF, 0xE8, None, None, None, None])
    for pos in upd_ref:
        tgt = rel32_target(pos + 20)
        print(f"  UpdateGeneratedMaterials-ref @{pos:#x} -> func @{tgt:#x} (rva {off2rva(tgt) if off2rva(tgt) is not None else -1:#x})")
        print("  func head:", hexd(data[tgt:tgt + 48]))
    # SetOrAddAttributeValueByName ref: ... E8 rel32@+38 (attr setter)
    attr_ref = mask_find([0x75, None, 0x85, 0xC0, 0x0F, 0x84, None, None, None, None,
                          0x8B, 0x86, None, None, None, None, 0x85, 0xC0, 0x7E, None,
                          0x66, 0x0F, 0x6E, 0xD0, 0x8D, 0x8F, None, None, None, None,
                          0x0F, 0x5B, 0xD2, 0x68, None, None, None, None, 0xE8,
                          None, None, None, None])
    for pos in attr_ref:
        tgt = rel32_target(pos + 38)
        print(f"  SetOrAdd-ref @{pos:#x} -> attr-setter @{tgt:#x}")
        print("  func head:", hexd(data[tgt:tgt + 48]))

    # ---- all E8 call sites to the update function ------------------------
    if upd_ref:
        tgt = rel32_target(upd_ref[0] + 20)
        print(f"\n== call sites to UpdateGeneratedMaterials @{tgt:#x} ==")
        for pos in range(text[3], text[3] + text[4] - 5):
            if data[pos] == 0xE8 and rel32_target(pos) == tgt:
                print(f"  caller @{pos:#x}")
                print(ctx(pos, 48, 32))


if __name__ == "__main__":
    main()
