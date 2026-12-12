"""Exercise Track Info's original frame sequence with a recording renderer."""
import argparse
from pathlib import Path
import re
import struct

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EIP, UC_X86_REG_ESI, UC_X86_REG_ESP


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

    # The normal retail grid below supplies the reference geometry and
    # vertex shades. Compare the compiled logo path before hardware rasterization.
    reference_quads = None

    def retail_quad():
        if reference_quads is None:
            tiles.append(selected)
        else:
            vertices = bytes(cpu.mem_read(arg(1), 128))
            if vertices[16] or vertices[48]:  # left or right edge is visible
                reference_quads.append(vertices)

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
            (0x1614d8, 12, retail_quad))):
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
    expected = {}
    put(sources, 1)
    for phase in range(250, 19, -10):
        reference_quads = []
        cpu.reg_write(UC_X86_REG_ESP, stack-16)
        cpu.mem_write(stack-16, struct.pack("<4I", end, 255, 1, phase))
        for reg, value in ((UC_X86_REG_EAX, 0), (UC_X86_REG_EDX, 0),
                           (UC_X86_REG_ECX, 0), (UC_X86_REG_EBX, 32)):
            cpu.reg_write(reg, value)
        run(0x26190, end)
        expected[phase] = reference_quads
    reference_quads = None
    assert len(expected[250]) == 300 and len(expected[20]) == 45

    # Use distinct resident textures and record real Direct3D texture binds.
    # The section-relative map symbol locates the renderer across both PE bases.
    renderer_map = Path(__file__).resolve().parents[1] / "build/renderer.map"
    offset = int(re.search(r"^ 0003:([0-9a-fA-F]+) +_r +", renderer_map.read_text(), re.M)[1], 16)
    rdata = next(s.VirtualAddress for s in image.sections if s.Name.startswith(b".d3ddata"))
    device, vtable, render_state = end+0x1000, end+0x1100, end+0x1200
    put(base+rdata+offset+24, device)
    put(device, vtable)
    put(vtable+23*4, render_state)
    bound = 0

    def bind():
        nonlocal bound
        if arg(1) == 1:  # D3DRENDERSTATE_TEXTUREHANDLE
            bound = arg(2)
        cpu.reg_write(UC_X86_REG_EAX, 0)  # D3D_OK

    stub(render_state, 12, bind)
    names = (b"oval", b"oz", b"lrt", b"nort", b"pac", b"med", b"myst", b"mono")
    track = 0
    logo = end+0x2000
    menu = end+0x2400
    cpu.reg_write(UC_X86_REG_EBP, menu)

    def format_name():
        assert bytes(cpu.mem_read(arg(1), 7)) == b"%sinfo\0"
        prefix = bytes(cpu.mem_read(arg(2), 8)).split(b"\0")[0]
        cpu.mem_write(arg(0), prefix+b"info\0")

    def load_archive():
        assert bytes(cpu.mem_read(word(menu), 10)).split(b"\0")[0] == names[track]+b"info"
        put(sources, 0)
        put(sources+4, 0)

    def load_logo():
        assert bytes(cpu.mem_read(cpu.reg_read(UC_X86_REG_EDX), 5)) == b"rec6\0"
        # Pre-uploaded ARGB1555 texture equivalent to the menu loader's output.
        address = logo + 64*track
        cpu.mem_write(address, struct.pack("<5I2f3i3I2B", 0,0,0,0,131072,
                      1/256,1/256,256,256,3,end+0x3000,end+0x3100,701+track,1,1))
        put(base+0xd2c58, address)

    stub(base+0x84971, callback=format_name)
    stub(base+0x10e90, callback=load_archive)
    stub(base+0x26660, 4, load_logo)
    stub(base+0xeb00)
    actual_quads = []

    def logo_quad():
        pointers = struct.unpack("<4I", cpu.mem_read(cpu.reg_read(UC_X86_REG_ESP)+4,16))
        assert pointers == tuple(pointers[0]+32*i for i in range(4))
        assert bound == 701+track
        actual_quads.append(bytes(cpu.mem_read(pointers[0], 128)))
        tiles.append(bound)

    stub(word(base+0xd8cd8), 16, logo_quad)
    track_count = 8 if slide else 7
    first_track = 2
    cpu.mem_write(base+0x110b80, bytes([first_track]))
    cpu.mem_write(base+0x110b8c, bytes([int(slide)]))
    for visit in range(track_count+1):
        track = (first_track + visit) % track_count
        clear_color = 0xff7733
        frames.clear()
        clears.clear()
        uploads.clear()
        actual_quads.clear()
        if visit == 0:
            cpu.reg_write(UC_X86_REG_EAX, menu)
            cpu.reg_write(UC_X86_REG_ESP, stack+0x1e8)
            run(0x1c1c0, base+0x1c3e9)
        else:
            run(0x1c6d8, base+0x1c71b)  # Next Track, including wraparound
            run(0x1c2f2, base+0x1c3e9)
        assert uploads == [(0, 11, 24), (1, 22, 24)]
        assert frames[:24] == [(701+track,) * len(quads) for quads in expected.values()]
        assert actual_quads == [q for quads in expected.values() for q in quads]
        reveal = 27 if slide else 33
        assert frames[24:24+reveal] == [handles[:300]] * reveal
        assert frames[24+reveal:] == [handles[300:] + handles[:300]] * 26
        assert all(clears)

    # Exercise the return to Location with its world map and foreground
    # present. The slide redraws the stationary map on each buffer once.
    if slide:
        return
    logos, builds = [], []
    stub(base + 0x5690)
    stub(base + 0xb6b4, callback=lambda: builds.append(tuple(cpu.reg_read(reg) for reg in
         (UC_X86_REG_EAX, UC_X86_REG_EDX, UC_X86_REG_ECX, UC_X86_REG_EBX))))
    stub(base + 0x25c10, callback=lambda: logos.append(len(frames)))
    stub(base + 0x25f00)
    put(base + 0xd0222, 0)
    put(base + 0xd0228, end + 0x800)
    put(end + 0x820, 33)
    put(base + 0xd0348, 0xffffffff)
    cpu.reg_write(UC_X86_REG_ESI, base + 0xd0f3c)
    run(0xc192, base + 0xc197)
    assert not builds
    returns = [(previous, 0xd090c) for previous in (0xd075c, 0xd0830, 0xd0710)]
    returns.extend((0xd0d64, player) for player in (0xd0f3c, 0xd0fec))
    for previous, destination in returns:
        frames.clear()
        clears.clear()
        uploads.clear()
        logos.clear()
        put(sources, 0)
        put(sources+4, 0)
        put(base + 0xd0348, base + previous)
        builds.clear()
        cpu.reg_write(UC_X86_REG_ESI, base + destination)
        run(0xc192, base + 0xc197)
        assert builds == [(1, 2000, base + destination, 0)]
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
    print("Verified track selection, logo binds, all 24 wipe frames, Location and Showcase returns.")
