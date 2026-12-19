#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
"""Moves the bytes of .q3_hot into q3_hot_image, in the linked app.

    fill_image.py application.elf

The launcher's bootloader cannot load a segment to PSRAM. So .q3_hot
(hot.ld.in) becomes a section without contents, as .bss is, and its bytes go
to the array q3_hot_image in .flash.rodata. port/q3_hot.c copies them back.
"""
import struct
import sys

PROGBITS, SYMTAB, NOBITS = 1, 2, 8

path = sys.argv[1]
elf = bytearray(open(path, "rb").read())
if elf[:6] != b"\x7fELF\x01\x01":
    sys.exit("fill_image: not a 32-bit little-endian ELF file")
shoff, = struct.unpack_from("<I", elf, 32)
shentsize, shnum, shstrndx = struct.unpack_from("<3H", elf, 46)
sections = [struct.unpack_from("<10I", elf, shoff + i * shentsize) for i in range(shnum)]


def text(table, at):
    start = sections[table][4] + at
    return elf[start:elf.index(0, start)].decode()


hot = [i for i, s in enumerate(sections) if text(shstrndx, s[0]) == ".q3_hot"]
if len(hot) != 1 or sections[hot[0]][1] != PROGBITS:
    sys.exit("fill_image: no .q3_hot section with contents")
hot = hot[0]
image = None
for s in sections:
    if s[1] == SYMTAB:
        for at in range(s[4], s[4] + s[5], 16):
            name, value, size, _, _, shndx = struct.unpack_from("<IIIBBH", elf, at)
            if size and text(s[6], name) == "q3_hot_image":
                image = (value, size, sections[shndx])
if image is None or image[2][1] != PROGBITS:
    sys.exit("fill_image: no q3_hot_image in flash")
value, room, home = image
_, _, _, address, offset, size, *_ = sections[hot]
if size > room:
    sys.exit(f"fill_image: {size} bytes do not fit in {room}")
to = home[4] + value - home[3]
elf[to:to + size] = elf[offset:offset + size]
struct.pack_into("<I", elf, shoff + hot * shentsize + 4, NOBITS)
open(path, "wb").write(elf)
print(f"hot functions: {size} bytes at {address:#x}, {room - size} bytes of q3_hot_image unused")
