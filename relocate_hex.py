#!/usr/bin/env python3
"""Relocate an Intel HEX file by a fixed offset.

Use: relocate_hex.py INPUT.HEX OUTPUT.HEX OFFSET

OFFSET is a 16-bit address in hex (e.g. F800 or 0xF800). Every data
record's address has OFFSET added; the line checksum is recomputed.

Extended-linear-address and segment records are passed through
unchanged, on the assumption that the relocation stays within the
existing 16-bit window. If the rewritten address would overflow
0xFFFF the script aborts rather than silently wrapping.

Example:
    python relocate_hex.py FDCBOOT.HEX FDCBOOT-F800.HEX F800
"""
import sys


def relocate_line(line: str, offset: int) -> str:
    line = line.rstrip()
    if not line.startswith(":"):
        return line + "\n"
    body = bytes.fromhex(line[1:])
    if sum(body) & 0xFF:
        raise ValueError(f"bad source checksum: {line}")
    bc = body[0]
    addr = (body[1] << 8) | body[2]
    typ = body[3]
    data = body[4:4 + bc]

    if typ == 0x00:                                # data record
        new_addr = addr + offset
        if new_addr > 0xFFFF:
            raise ValueError(
                f"relocation overflows 16-bit: "
                f"{addr:04X} + {offset:04X} = {new_addr:05X}")
        addr = new_addr

    new_body = bytes([bc, addr >> 8, addr & 0xFF, typ]) + data
    cks = (-sum(new_body)) & 0xFF
    return ":" + new_body.hex().upper() + f"{cks:02X}\n"


def main(argv: list[str]) -> int:
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    in_path, out_path, off_str = argv[1], argv[2], argv[3]
    offset = int(off_str, 16)
    if not (0 <= offset <= 0xFFFF):
        print(f"offset must fit in 16 bits, got {offset:X}", file=sys.stderr)
        return 2

    with open(in_path, "r") as f:
        lines = f.readlines()
    out = [relocate_line(L, offset) for L in lines]
    with open(out_path, "w") as f:
        f.writelines(out)

    # Brief report so you can sanity-check at a glance.
    data_bytes = 0
    addr_lo, addr_hi = 0xFFFF, 0
    for L in out:
        if not L.startswith(":"):
            continue
        body = bytes.fromhex(L[1:].rstrip())
        if body[3] != 0x00:
            continue
        bc = body[0]
        a = (body[1] << 8) | body[2]
        data_bytes += bc
        addr_lo = min(addr_lo, a)
        addr_hi = max(addr_hi, a + bc - 1)
    print(f"{out_path}: {data_bytes} bytes, "
          f"{addr_lo:04X}-{addr_hi:04X} (+{offset:04X})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
