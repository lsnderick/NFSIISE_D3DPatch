"""Exercise Track Info's original frame sequence with a recording renderer."""
import argparse
from pathlib import Path
import struct

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EDX, UC_X86_REG_EIP, UC_X86_REG_ESI, UC_X86_REG_ESP


def check(path, base, slide):
    image = pefile.PE(str(path))
    image.relocate_image(base)
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(base, image.OPTIONAL_HEADER.SizeOfImage)
    cpu.mem_write(base, image.get_memory_mapped_image())
    end, stack = 0x100000, 0x10f000
    cpu.mem_map(end, 0x10000)

    def put(addr, value):
        cpu.mem_write(addr, struct.pack("<I", value))

    def word(addr):
        return struct.unpack("<I", cpu.mem_read(addr, 4))[0]

    def stub(addr, pop=0, callback=None):
        cpu.mem_write(addr, b"\xc2" + struct.pack("<H", pop))
        if callback:
            cpu.hook_add(UC_HOOK_CODE, lambda *_: callback(), begin=addr, end=addr)

    def run(start, stop):
        cpu.emu_start(base + start, stop, count=5_000_000)
        assert cpu.reg_read(UC_X86_REG_EIP) == stop
        assert cpu.reg_read(UC_X86_REG_ESP) == stack

    frames, clears, uploads, tiles = [], [], [], []
    clear_color, selected, cleared = 0, 0, False
    sources = base + 0xe9344

    def arg(n):
        return word(cpu.reg_read(UC_X86_REG_ESP) + 4*(n+1))

    def state():
        nonlocal selected, clear_color
        if arg(0) == 1:
            selected = arg(1)
        elif arg(0) == 4:
            clear_color = arg(1)

    def clear():
        nonlocal cleared
        assert not tiles and not cleared and clear_color == 0
        cleared = True

    def flip():
        nonlocal cleared
        clears.append(cleared)
        frames.append(tuple(tiles))
        tiles.clear()
        cleared = False

    def lookup():
        tag = bytes(cpu.mem_read(cpu.reg_read(UC_X86_REG_EDX), 4))
        cpu.reg_write(UC_X86_REG_EAX, {b"sldr": 11, b"back": 22, b"blk6": 44}[tag])

    def upload():
        layer = cpu.reg_read(UC_X86_REG_EDX)
        source = cpu.reg_read(UC_X86_REG_EAX)
        uploads.append((layer, source, len(frames)))
        put(sources + 4*layer, source)

    for i, (slot, pop, callback) in enumerate((
            (0x161514, 4, None), (0x161548, 0, clear), (0x16152c, 0, None),
            (0x16151c, 0, flip), (0x161544, 8, state),
            (0x1614d8, 12, lambda: tiles.append(selected)))):
        addr = end + 16*(1+i)
        put(base + slot, addr)
        stub(addr, pop, callback)
    stub(base + 0x81324, callback=lookup)
    stub(base + 0x26770, callback=upload)
    stub(base + 0x849c0, callback=lambda: cpu.reg_write(UC_X86_REG_EAX, int(slide)))

    # Execute the retail initializer up to the first tile allocation. Even
    # when the preceding menu had artwork, both new layers start without it.
    put(sources, 101)
    put(sources+4, 102)
    cpu.reg_write(UC_X86_REG_ESP, stack)
    cpu.emu_start(base + 0x269d0, base + 0x269f1)
    assert bytes(cpu.mem_read(sources, 8)) == bytes(8)
    # Distinct logical handles deliberately make every spurious draw visible
    # to the recorder, even when no image was uploaded.
    handles = tuple(range(1, 601))
    cpu.mem_write(base + 0xe950c, struct.pack("<600I", *handles))
    cpu.reg_write(UC_X86_REG_ESP, stack)
    put(stack + 0x1b4, 1)  # first visit
    run(0x1c357, base + 0x1c3e9)
    before = 15 + (28 if slide else 33)
    assert uploads == [(0, 11, before), (1, 22, before)], uploads
    assert all(not frame for frame in frames[:before]), "empty Track Info grid submitted tiles"
    reveal = 27 if slide else 33
    assert frames[before:before+reveal] == [handles[:300]] * reveal
    assert frames[before+reveal:] == [handles[300:] + handles[:300]] * 26
    assert all(clears)

    # Exercise the return to Location with its world map and foreground
    # present. The slide redraws the stationary map on each buffer once.
    if slide:
        return
    logos = []
    stub(base + 0x25c10, callback=lambda: logos.append(len(frames)))
    stub(base + 0x25f00)
    put(base + 0xd0222, 0)
    put(base + 0xd0228, end + 0x800)
    put(end + 0x820, 33)
    for previous in (0xd075c, 0xd0830, 0xd0710):  # Info, Records, Statistics
        frames.clear()
        clears.clear()
        uploads.clear()
        logos.clear()
        put(sources, 0)
        put(sources+4, 0)
        put(base + 0xd0348, base + previous)
        cpu.reg_write(UC_X86_REG_ESI, base + 0xd090c)
        run(0xc210, base + 0xc264)
        assert uploads == [(0, 33, 0), (1, 44, 0)]
        run(0xc31a, base + 0xc3bc)
        assert frames == [handles[300:] + handles[:300]] * 19 + [handles[:300]] * 19
        assert clears == [True] * 19 + [False] * 19
        assert logos == list(range(38))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    args = parser.parse_args()
    for base in (0x400000, 0x600000):
        for slide in (False, True):
            check(args.game, base, slide)
    print("Verified Track Info entry and the Location return from all three submenus.")
