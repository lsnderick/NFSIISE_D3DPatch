"""Exercise the linked trackside camera and its view matrix without a GPU."""
import argparse
import math
import struct

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EDX,
                               UC_X86_REG_EIP, UC_X86_REG_ESP, UC_X86_REG_FPCW)


def check(path, base, player):
    game = pefile.PE(path)
    game.relocate_image(base)
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(base, game.OPTIONAL_HEADER.SizeOfImage)
    cpu.mem_write(base, game.get_memory_mapped_image())
    cpu.mem_map(0x100000, 0x10000)
    cpu.reg_write(UC_X86_REG_FPCW, 0x37f)
    stop, car, stack = 0x100000, 0x101000, 0x10f000
    camera = base + 0xd3a90 + player * 0x110
    eye = (127 * 65536, -3 * 65536, 219 * 65536)

    def write(address, fmt, *values):
        cpu.mem_write(address, struct.pack("<" + fmt, *values))

    def read(address, fmt):
        return struct.unpack("<" + fmt, cpu.mem_read(address, struct.calcsize("<" + fmt)))

    def run(start, end, sp):
        cpu.reg_write(UC_X86_REG_ESP, sp)
        cpu.emu_start(base + start, end, count=10000)
        assert cpu.reg_read(UC_X86_REG_EIP) == end

    write(camera + 4, "I", car)
    write(base + 0xea348 + player * 32, "4h", 0, 240 * player, 640, 240 if player else 480)

    def view(delta, zoom):
        write(car + 0x9c, "3i", *(a + b for a, b in zip(eye, delta)))
        write(stack, "3i", *eye)
        write(camera + 0x10c, "I", int(zoom))
        cpu.reg_write(UC_X86_REG_EBP, player)
        # Enter after the shot selection and stop before the saved registers pop.
        run(0x4c22a, base + 0x4c391, stack)
        assert cpu.reg_read(UC_X86_REG_ESP) == stack - 4
        assert read(camera + 0x10, "3i") == eye
        cpu.reg_write(UC_X86_REG_EAX, player)
        cpu.reg_write(UC_X86_REG_EDX, camera + 0x10)
        write(stack - 4, "I", stop)
        run(0x49ec0, stop, stack - 4)
        assert cpu.reg_read(UC_X86_REG_ESP) == stack
        matrix = read(camera + 0x28, "9i")
        axes = [tuple(v / 65536 for v in matrix[i:i+3]) for i in (0, 3, 6)]
        for axis in axes:
            assert abs(math.hypot(*axis) - 1) < 0.00006
        direction = [v / math.hypot(*delta) for v in delta]
        assert math.dist(axes[2], direction) < 0.00002
        return read(base + 0xd30b0, "2f"), read(base + 0xd8a40, "2i")

    fixed, screen = view((0, 0, 65536), False)
    assert fixed[0] > 0 and fixed[1] < 0
    assert view((0, 0, 80 * 65536), False) == (fixed, screen)
    for step in range(1, 481):
        distance = step * 16384
        for delta in ((0, 0, distance), (-distance // 2, 2 * 65536, distance)):
            lens, pixels = view(delta, True)
            factor = max(1, math.hypot(*delta) / (6 * 65536))
            for actual, initial, pixel in zip(lens, fixed, pixels):
                assert math.isclose(actual, initial * factor, rel_tol=1e-6)
                if factor > 1:
                    assert abs(pixel - actual) <= 0.51


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game")
    args = parser.parse_args()
    for base in (0x400000, 0x800000):
        for player in (0, 1):
            check(args.game, base, player)
    print("Verified replay axes, fixed and variable zoom, both views and load addresses.")
