"""Link the native Direct3D renderer into a supported retail NFS2SEA.EXE."""
import argparse
from collections import defaultdict
from hashlib import sha256
from pathlib import Path
import struct

import pefile

SOURCE_SHA256 = "1155f0a49058509184584667ee7389803cacec024d00fce8be972b619c8574b0"
ROOT = Path(__file__).resolve().parent.parent
# Retail geometry dispatch table in DGROUP, in engine calling order.
GEOMETRY = (
    (0x492a64, "Quad", 16), (0x492cac, "QuadList", 12),
    (0x492f28, "QuadStrip", 12), (0x4932f0, "Triangle", 12),
    (0x4934a0, "TriangleList", 12), (0x493680, "TriangleStrip", 12),
    (0x493b90, "TriangleFan", 12), (0x493e20, "Line", 8),
    (0x493f3c, "LineList", 12), (0x49408c, "LineStrip", 12),
    (0x494280, "Point", 4), (0x494314, "IndexedPoints", 12), (0x4943cc, "Points", 8),
)
# Link-time names of the original state, texture and framebuffer calls.
# The retail code addresses each slot by an absolute, relocated operand.
DEVICE_SLOTS = """
grGlideInit@0 grSstQueryHardware@4 grGlideShutdown@0 grSstSelect@4 grSstWinClose@0
grSstWinOpen@28 grTexCombineFunction@8 grChromakeyValue@4 grAlphaTestReferenceValue@4
grTexDownloadTable@12 grRenderBuffer@4 grBufferClear@12 grBufferSwap@4 grSstStatus@0
grSstIdle@0 grSstIsBusy@0 grClipWindow@16 grColorCombine@20 grAlphaCombine@20
grAlphaBlendFunction@16 grCullMode@4 grTexFilterMode@12 grDitherMode@4 grChromakeyMode@4
grAlphaTestFunction@4 grDepthBufferMode@4 grDepthBufferFunction@4 grDepthMask@4
grFogColorValue@4 grFogMode@4 grFogTable@4 grLfbLock@24 grLfbUnlock@8 grLfbWriteRegion@32
grLfbReadRegion@28 grDrawTriangle@12 grDrawLine@8 grDrawPoint@4 grGammaCorrectionValue@4
grDepthBiasLevel@4 grTexMipMapMode@12 grTexCombine@28 grTexCalcMemRequired@16
grTexDownloadMipMap@16 grTexMinAddress@4 grTexMaxAddress@4 grTexSource@16 grTexClampMode@12
grGlideGetVersion@4""".split()
EFFECT_SLOTS = """
grAlphaBlendFunction@16 grChromakeyMode@4 grChromakeyValue@4 grFogColorValue@4
guFogGenerateExp@8 grFogTable@4 grFogMode@4 grTexClampMode@12""".split()


def align(value, boundary):
    return (value + boundary - 1) & -boundary


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def put32(data, offset, value):
    struct.pack_into("<I", data, offset, value & 0xffffffff)


def fixups(pe):
    result = set()
    for block in pe.DIRECTORY_ENTRY_BASERELOC:
        for entry in block.entries:
            if entry.type == 3:
                result.add(entry.rva)
            elif entry.type:
                raise ValueError("Expected x86 HIGHLOW base relocations.")
    return result


def pack_fixups(rvas):
    pages = defaultdict(list)
    for rva in sorted(rvas):
        pages[rva & ~4095].append(0x3000 | (rva & 4095))
    data = bytearray()
    for page, entries in pages.items():
        if len(entries) % 2:
            entries.append(0)
        data.extend(struct.pack("<II", page, 8 + 2*len(entries)))
        data.extend(struct.pack("<" + "H"*len(entries), *entries))
    return data


def bind_engine(game, out, symbols, relocs):
    base = game.OPTIONAL_HEADER.ImageBase

    def offset(va):
        return game.get_offset_from_rva(va-base)

    def retire(start, end, replacement=b""):
        # Remove relocation operands along with the retired instructions.
        relocs.difference_update(range(start-base, end-base))
        out[offset(start):offset(end-1)+1] = replacement.ljust(end-start, b"\xcc")

    # The input game uses LoadLibrary to probe Glide, then checks the installed
    # DirectX version. Preserve the latter check and its zeroed output field.
    retire(0x42e99d, 0x42e9bb, b"\x89\x54\x24\x48\xeb\x18")
    retire(0x4366e0, 0x4367cd, b"\xc3")       # effects function loader
    retire(0x491bb0, 0x49206e, b"\xb8\x01\0\0\0\xc3")  # renderer function loader
    retire(0x492a64, 0x494479)                 # former vertex writers
    # No code now sets either Glide module handle. The retail shutdown
    # functions therefore skip FreeLibrary and retain their other cleanup.
    # Only the retired geometry used the byte-to-float lookup table.
    retire(0x492189, 0x4921a4, b"\xeb\x19")
    for i, (old, name, size) in enumerate(GEOMETRY):
        va = 0x4d8cd8 + i*4
        if va-base not in relocs or u32(out, offset(va)) != old:
            raise ValueError("Unexpected geometry dispatch table.")
        put32(out, offset(va), symbols[f"_engine{name}@{size}"])

    slots = {0x56c9c0 + 4*i: name for i, name in enumerate(DEVICE_SLOTS)}
    slots.update({0x508700 + 4*i: name for i, name in enumerate(EFFECT_SLOTS)})
    linked = set()
    for rva in sorted(relocs):
        pos = game.get_offset_from_rva(rva)
        name = slots.get(u32(out, pos))
        if name is None:
            continue
        if out[pos-2:pos] != b"\xff\x15":
            raise ValueError(f"Unexpected use of renderer pointer at RVA {rva:x}.")
        target = symbols["_" + name]
        out[pos-2:pos+4] = b"\xe8" + struct.pack("<i", target-(base+rva+3)) + b"\x90"
        relocs.remove(rva)
        linked.add(name)
    if linked != set(slots.values()) - {"grDrawTriangle@12", "grDrawLine@8", "grDrawPoint@4"}:
        raise ValueError("Incomplete renderer call binding.")


def convert(data, module):
    if sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("Expected the US hardware-accelerated NFS2SEA.EXE.")
    game = pefile.PE(data=data)
    native = pefile.PE(data=module)
    header = game.OPTIONAL_HEADER
    old_reloc = game.sections[-1]
    if old_reloc.Name.rstrip(b"\0") != b".reloc":
        raise ValueError("Unexpected layout of the retail executable.")
    out = bytearray(data[:old_reloc.PointerToRawData])
    # Replace the old, discardable relocation section with the native image,
    # followed by the combined loader tables. Retail data and BSS stay put.
    shift = old_reloc.VirtualAddress - native.sections[0].VirtualAddress
    symbols = {s.name.decode(): header.ImageBase + shift + s.address
               for s in native.DIRECTORY_ENTRY_EXPORT.symbols}
    relocs = fixups(game)
    bind_engine(game, out, symbols, relocs)
    image = bytearray(module)
    delta = header.ImageBase + shift - native.OPTIONAL_HEADER.ImageBase
    for rva in fixups(native):
        pos = native.get_offset_from_rva(rva)
        put32(image, pos, u32(image, pos) + delta)
        relocs.add(shift + rva)

    # The intermediate exports are a link-time symbol map. Only Windows API
    # imports are exposed to the loader in the finished game.
    exports = native.OPTIONAL_HEADER.DATA_DIRECTORY[0]
    pos = native.get_offset_from_rva(exports.VirtualAddress)
    image[pos:pos+exports.Size] = bytes(exports.Size)
    descriptors = bytearray()
    for dll in game.DIRECTORY_ENTRY_IMPORT:
        pos = dll.struct.get_file_offset()
        descriptors.extend(data[pos:pos+20])
    for dll in native.DIRECTORY_ENTRY_IMPORT:
        desc = dll.struct
        for first in {desc.OriginalFirstThunk, desc.FirstThunk}:
            pos = native.get_offset_from_rva(first)
            for _ in dll.imports:
                hint = u32(image, pos)
                if not hint & 0x80000000:
                    put32(image, pos, hint+shift)
                pos += 4
        descriptors.extend(struct.pack("<5I", desc.OriginalFirstThunk+shift, 0, 0,
                                       desc.Name+shift, desc.FirstThunk+shift))
    descriptors.extend(bytes(20))

    nsections = len(game.sections)-1
    section_start = game.sections[0].get_file_offset()
    next_rva = old_reloc.VirtualAddress
    code_size = header.SizeOfCode
    init_size = header.SizeOfInitializedData - old_reloc.SizeOfRawData

    def section(name, rva, contents, virtual_size, flags):
        nonlocal nsections, next_rva, code_size, init_size
        raw_size = align(len(contents), header.FileAlignment)
        pos = section_start+nsections*40
        if pos+40 > header.SizeOfHeaders or rva < next_rva:
            raise ValueError("Section does not fit the target PE layout.")
        struct.pack_into("<8s6I2HI", out, pos, name, virtual_size, rva,
                         raw_size, len(out), 0, 0, 0, 0, flags)
        out.extend(contents)
        out.extend(bytes(raw_size-len(contents)))
        next_rva = align(rva+max(virtual_size, raw_size), header.SectionAlignment)
        nsections += 1
        if flags & 0x20:
            code_size += raw_size
        if flags & 0x40:
            init_size += raw_size

    names = {b".text": b".d3dcode", b".data": b".d3ddata", b".rdata": b".d3dro"}
    for s in native.sections:
        name = s.Name.rstrip(b"\0")
        if name == b".reloc":
            continue
        start = s.PointerToRawData
        section(names[name], s.VirtualAddress+shift, image[start:start+s.SizeOfRawData],
                s.Misc_VirtualSize, s.Characteristics)
    imports_rva = next_rva
    section(b".d3dimp", imports_rva, descriptors, len(descriptors), 0x40000040)
    reloc_rva = next_rva
    reloc_data = pack_fixups(relocs)
    section(b".reloc", reloc_rva, reloc_data, len(reloc_data), 0x42000040)

    for index, rva, size in [(1, imports_rva, len(descriptors)), (5, reloc_rva, len(reloc_data))]:
        struct.pack_into("<II", out, header.DATA_DIRECTORY[index].get_file_offset(), rva, size)
    for field, value in [("SizeOfImage", next_rva), ("SizeOfCode", code_size),
                         ("SizeOfInitializedData", init_size), ("CheckSum", 0)]:
        put32(out, header.get_field_absolute_offset(field), value)
    struct.pack_into("<H", out, game.FILE_HEADER.get_field_absolute_offset("NumberOfSections"), nsections)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--renderer", type=Path, default=ROOT/"build/renderer.pe")
    args = parser.parse_args()
    try:
        result = convert(args.source.read_bytes(), args.renderer.read_bytes())
        with args.output.open("xb") as f:
            f.write(result)
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + "\n")


if __name__ == "__main__":
    main()
