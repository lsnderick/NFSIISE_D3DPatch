"""Run XP startup and memory checks in the linked game using simulated kernel calls."""
import argparse
from pathlib import Path
import struct
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP


def check(path, renderer, base):
    game = pefile.PE(str(path))
    mod = pefile.PE(str(renderer))
    game.relocate_image(base)
    shift = next(s.VirtualAddress for s in game.sections if s.Name.startswith(b'.d3dcode'))-mod.sections[0].VirtualAddress
    chooser = base+shift+next(s.address for s in mod.DIRECTORY_ENTRY_EXPORT.symbols if s.name == b'_engineChooseResolution@0')
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(base, game.OPTIONAL_HEADER.SizeOfImage)
    cpu.mem_map(0x100000, 0x100000)
    sp = 0x1ff000

    def put(p, *values):
        cpu.mem_write(p, struct.pack('<%dI'%len(values), *values))

    def get(p, n):
        return struct.unpack('<%dI'%n, cpu.mem_read(p, 4*n))

    def run(start, end, stack):
        cpu.ctl_flush_tb()
        cpu.reg_write(UC_X86_REG_ESP, stack)
        cpu.emu_start(start, end, count=10000)
        assert cpu.reg_read(UC_X86_REG_EIP) == end
        assert cpu.reg_read(UC_X86_REG_ESP) == sp

    def hook(cpu, addr, size, user):
        args = get(cpu.reg_read(UC_X86_REG_ESP)+4, 3)
        name = apis[addr]
        seen.append(name)
        if name == 'GetVersion':
            result = version
        elif name == 'GetModuleHandleA':
            result = 123
        elif name == 'GetProcAddress':
            assert args[0] == 123
            proc = bytes(cpu.mem_read(args[1], 32)).split(b'\0')[0].decode()
            result = 0 if missing else loc[proc]
        elif name == 'GetCurrentProcess':
            result = 0xffffffff
        elif name == 'GetProcessAffinityMask':
            assert args[0] == 0xffffffff
            put(args[1], allowed)
            put(args[2], system)
            result = query
        elif name == 'SetProcessAffinityMask':
            assert args[0] == 0xffffffff
            masks.append(args[1])
            result = 1
        elif name == 'GlobalMemoryStatus':
            put(args[0], *status)
            result = 0
        else:
            raise AssertionError(name)
        cpu.reg_write(UC_X86_REG_EAX, result)

    lengths = dict(GetVersion=0, GetModuleHandleA=1, GetProcAddress=2, GetCurrentProcess=0,
                 GetProcessAffinityMask=3, SetProcessAffinityMask=2, GlobalMemoryStatus=1)
    loc = {s:0x100000+16*i for i, s in enumerate(lengths)}
    apis = {a:s for s, a in loc.items()}
    for s, addr in loc.items():
        cpu.mem_write(addr, struct.pack('<BH', 0xc2, 4*lengths[s]))
    cpu.hook_add(UC_HOOK_CODE, hook, begin=0x100000, end=0x1000ff)
    raw = game.get_memory_mapped_image()
    for version, allowed, system, query, missing, expect in [
        (0x105, 15, 15, 1, False, [1]), (0x105, 12, 15, 1, False, [4]),
        (0x105, 6, 12, 1, False, []), (0x105, 1, 1, 1, False, []),
        (0x105, 0, 0, 1, False, []), (0x105, 15, 15, 0, False, []),
        (0x105, 15, 15, 1, True, []), (0x80000a04, 15, 15, 1, False, [])]:
        cpu.mem_write(base, raw)
        for dll in game.DIRECTORY_ENTRY_IMPORT:
            for imp in dll.imports:
                if imp.name and imp.name.decode() in loc:
                    put(imp.address, loc[imp.name.decode()])
        masks = []
        seen = []
        cpu.reg_write(UC_X86_REG_ESP, sp)
        cpu.emu_start(base+game.OPTIONAL_HEADER.AddressOfEntryPoint, chooser, count=1000)
        assert cpu.reg_read(UC_X86_REG_EIP) == chooser
        assert masks == expect, (masks, expect)
        if version>>31:
            assert seen == ['GetVersion']
        # Return from the dialog and verify control reaches the retail startup.
        resume = get(cpu.reg_read(UC_X86_REG_ESP), 1)[0]
        run(resume, base+0xae958, cpu.reg_read(UC_X86_REG_ESP)+4)
        for phys, total, free in [(0x70000000, 0xffffffff, 0x90000000), (8000000, 9000000, 5000000),
                                (0x10000000, 0x60000000, 3000000), (0xf0000000, 0xffffffff, 0xffffffff)]:
            status = (32, 40, 0xffffffff, phys, total, free, 0x7fffffff, 0x61000000)
            expected = list(status)
            if not version>>31:
                expected[4] = min(total, 400<<20)
                expected[5] = min(free, expected[4], 0xffffffff-phys)
            for site in [0x2e8cb, 0xa0331, 0xa0355, 0xa0379, 0xa03a6]:
                put(sp-4, 0x110000)
                run(base+site, base+site+7, sp-4)
                assert get(0x110000, 8) == tuple(expected)
            put(sp-4, 0x100900)
            run(base+0xa0320, 0x100900, sp-4)
            assert cpu.reg_read(UC_X86_REG_EAX) == expected[5]
    print(hex(base), 'XP startup, affinity, 9x skip, memory calls, low/large memory OK')


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Game generated with Windows XP Fix enabled")
    parser.add_argument("--renderer", type=Path, default=root / "build" / "renderer-xp.pe")
    args = parser.parse_args()
    for address in (0x400000, 0x600000):
        check(args.game, args.renderer, address)
