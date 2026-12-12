"""Check the replay picker's background capture on a back-buffer-only 3D device."""
import argparse
from pathlib import Path
import re
import struct

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_32
from unicorn.x86_const import UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EIP, UC_X86_REG_ESP


def check(path):
    game = pefile.PE(str(path))
    base = game.OPTIONAL_HEADER.ImageBase
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(base, game.OPTIONAL_HEADER.SizeOfImage)
    cpu.mem_write(base, game.get_memory_mapped_image())
    cpu.mem_map(0x100000, 0x100000)
    sections = {s.Name.rstrip(b"\0"): base + s.VirtualAddress for s in game.sections}
    names = {1: b".d3dcode", 3: b".d3ddata"}
    symbols = {}
    link_map = Path(__file__).resolve().parents[1] / "build/renderer.map"
    for section, offset, name in re.findall(r"^ 000([13]):(\w+) +_(\S+) +", link_map.read_text(), re.M):
        symbols[name] = sections[names[int(section)]] + int(offset, 16)

    def put(address, value):
        cpu.mem_write(address, struct.pack("<I", value))

    def word(address):
        return struct.unpack("<I", cpu.mem_read(address, 4))[0]

    stack = 0x10e000
    device, front, back = 0x101000, 0x102000, 0x103000
    screen, window, panel = 0x120000, 0x114000, 0x1c0000
    renderer = symbols["r"]
    put(renderer + 8, front)
    put(renderer + 12, back)
    put(renderer + 24, device)
    put(renderer + 304, 0x7e0)
    cpu.mem_write(renderer + 316, struct.pack("<4I2f", 640, 480, 640, 480, 1, 1))
    put(renderer + 412, 1)
    put(stack, 0x100000)
    cpu.reg_write(UC_X86_REG_ESP, stack)
    cpu.emu_start(symbols["framebuffer_start"], 0x100000, count=10000)
    assert cpu.reg_read(UC_X86_REG_EIP) == 0x100000

    # SetRenderTarget fails but DirectDraw still exposes the visible surface.
    put(device, device + 256)
    put(device + 256 + 15*4, 0x104000)
    cpu.mem_write(0x104000, b"\xb8\x05\x40\x00\x80\xc2\x0c\x00")
    put(front, front + 256)
    put(front + 256 + 25*4, 0x104010)
    put(front + 256 + 32*4, 0x104020)
    cpu.mem_write(0x104010, b"\x31\xc0\xc2\x14\x00")
    cpu.mem_write(0x104020, b"\x31\xc0\xc2\x08\x00")

    def lock(machine, ip, length, context):
        sp = machine.reg_read(UC_X86_REG_ESP)
        assert word(sp + 4) == front
        desc = word(sp + 12)
        put(desc + 16, 1280)
        put(desc + 36, screen)

    cpu.hook_add(UC_HOOK_CODE, lock, begin=0x104010, end=0x104010)
    put(0x4db568, 0x495d5c)  # retail window switch
    put(0x5614ec, symbols["engineUnlock@4"])
    put(0x561b0c, 0)
    put(0x56cf20, 0)
    put(0x4d89fc, 0x7fffffff)
    put(0x4d8a00, 0x110000)
    for address, width, height in [(0x4d9094, 640, 480), (0x110000, 8, 8)]:
        cpu.mem_write(address, struct.pack("<7I4B6I", 0x57494e44, width, height, 0, 0, width, height,
                                           16, 120, 1, 0, 0x112000, 0, width*2, 0x111000, 0x111800, 0))
    cpu.mem_write(0x111000, struct.pack("<480I", *(i*1280 for i in range(480))))
    cpu.mem_write(0x111800, struct.pack("<640I", *(i*2 for i in range(640))))
    rows = [struct.pack("<640H", *(x ^ y for x in range(640))) for y in range(480)]
    cpu.mem_write(screen, b"".join(rows))

    # The menu saves the 202-pixel strip at x=438 before sliding in the list.
    put(window + 32, panel)
    cpu.mem_write(panel, struct.pack("<I6H", 120, 202, 480, 0, 0, 0, 0))
    put(stack + 0x54, 438)
    cpu.reg_write(UC_X86_REG_ESP, stack)
    cpu.reg_write(UC_X86_REG_EDX, window)
    cpu.reg_write(UC_X86_REG_ECX, 202)
    cpu.emu_start(0x401136, 0x401160, count=1000000)
    assert cpu.reg_read(UC_X86_REG_EIP) == 0x401160
    assert cpu.reg_read(UC_X86_REG_ESP) == stack
    assert word(panel + 12) == 438
    assert cpu.mem_read(panel + 16, 202*480*2) == b"".join(row[438*2:] for row in rows)
    assert word(renderer + 380) == 0 and word(renderer + 412) == 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linked", type=Path)
    check(parser.parse_args().linked)
    print("Verified the replay background after a rejected front-buffer render target.")
