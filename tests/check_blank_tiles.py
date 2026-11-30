"""Exercise the compiled renderer's editable blank menu tiles using synthetic pixels."""
from pathlib import Path
import struct

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP, UC_X86_REG_EIP


def check(renderer):
    image = pefile.PE(str(renderer))
    base = image.OPTIONAL_HEADER.ImageBase
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(base, image.OPTIONAL_HEADER.SizeOfImage)
    for section in image.sections:
        if section.PointerToRawData:
            cpu.mem_write(base + section.VirtualAddress, section.get_data())

    end, stack, blank, colored = 0x100000, 0x1ff000, 0x103000, 0x104000
    cpu.mem_map(end, 0x100000)
    pixels = bytes(range(256)) * 8
    cpu.mem_write(colored, pixels)
    allocations = {}
    cursor = 0x110000
    fail_allocation = False

    def allocate(heap, flags, size):
        nonlocal cursor
        if fail_allocation:
            return 0
        start = cursor
        cursor += (size + 15) & ~15
        assert cursor < stack
        allocations[start] = size
        if not flags & 8:
            cpu.mem_write(start, b"\xcc" * size)
        return start

    def free(heap, flags, pointer):
        del allocations[pointer]  # Reject duplicate frees and frees of shared static pixels.
        return 1

    def install_stub(address, argument_count, function):
        cpu.mem_write(address, b"\xc2" + struct.pack("<H", 4 * argument_count))

        def invoke(machine, ip, length, context):
            args = machine.mem_read(machine.reg_read(UC_X86_REG_ESP) + 4, 4 * argument_count)
            machine.reg_write(UC_X86_REG_EAX, function(*struct.unpack("<" + "I" * argument_count, args)))

        cpu.hook_add(UC_HOOK_CODE, invoke, begin=address, end=address)

    heap_api = {b"HeapAlloc": (3, allocate), b"HeapFree": (3, free),
                b"GetProcessHeap": (0, lambda: 1)}
    stub = end + 16
    for group in image.DIRECTORY_ENTRY_IMPORT:
        for entry in group.imports:
            if entry.name in heap_api:
                install_stub(stub, *heap_api[entry.name])
                cpu.mem_write(entry.address, struct.pack("<I", stub))
                stub += 16

    exports = {e.name.decode(): base + e.address for e in image.DIRECTORY_ENTRY_EXPORT.symbols}

    def call(name, *args):
        cpu.mem_write(stack, struct.pack("<" + "I" * (1 + len(args)), end, *args))
        cpu.reg_write(UC_X86_REG_ESP, stack)
        cpu.emu_start(exports[name], end, count=1_000_000)
        assert cpu.reg_read(UC_X86_REG_EIP) == end
        return cpu.reg_read(UC_X86_REG_EAX)

    handles = [call("_engineAllocTexture@20", 32, 32, 3, 0, 0) for _ in range(3)]
    assert all(handles) and set(handles) == set(allocations)

    def update(tile, source):
        return call("_engineUpdateTexture@12", tile, source, 0)

    for tile in handles:
        assert update(tile, blank) == tile
    assert set(allocations) == set(handles)

    fail_allocation = True
    assert update(handles[0], colored) == 0
    fail_allocation = False
    assert update(handles[0], colored) == handles[0]
    storage, = set(allocations) - set(handles)
    assert allocations[storage] == len(pixels)
    assert bytes(cpu.mem_read(storage, len(pixels))) == pixels
    assert update(handles[1], blank) == handles[1]
    assert bytes(cpu.mem_read(storage, len(pixels))) == pixels
    assert update(handles[0], blank) == handles[0]
    assert set(allocations) == set(handles)
    for _ in range(2):
        assert call("_engineResetTextures@0") == 1 and not allocations


if __name__ == "__main__":
    check(Path(__file__).resolve().parents[1] / "build" / "renderer.pe")
    print("Verified blank tile sharing, independent edits, allocation failure and cleanup.")
