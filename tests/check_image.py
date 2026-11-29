"""Check that Windows can rebase the linked game and preserve its renderer bindings."""
import argparse
from pathlib import Path
import struct

import pefile


def imports_by_address(pe):
    return {
        entry.address - pe.OPTIONAL_HEADER.ImageBase: (group.dll.lower(), entry.name, entry.ordinal)
        for group in pe.DIRECTORY_ENTRY_IMPORT for entry in group.imports
    }


def relative_target(image, rva):
    assert image[rva] == 0xe8 and image[rva+5] == 0x90, f"Expected direct call at RVA {rva:x}"
    return rva + 5 + struct.unpack_from("<i", image, rva+1)[0]


def check(original, linked, renderer):
    retail = pefile.PE(str(original))
    game = pefile.PE(str(linked))
    module = pefile.PE(str(renderer))
    assert not game.get_warnings(), game.get_warnings()
    assert retail.OPTIONAL_HEADER.AddressOfEntryPoint == game.OPTIONAL_HEADER.AddressOfEntryPoint
    assert (game.OPTIONAL_HEADER.MajorSubsystemVersion, game.OPTIONAL_HEADER.MinorSubsystemVersion) == (4, 0)
    original_imports = imports_by_address(retail)
    imports = imports_by_address(game)
    assert original_imports.items() <= imports.items()
    assert {name[0] for name in imports.values()} == {name[0] for name in original_imports.values()}
    assert not game.OPTIONAL_HEADER.DATA_DIRECTORY[0].Size

    code = next(s for s in game.sections if s.Name.rstrip(b"\0") == b".d3dcode")
    delta = code.VirtualAddress - module.sections[0].VirtualAddress
    exports = {s.name.decode(): s.address + delta for s in module.DIRECTORY_ENTRY_EXPORT.symbols}
    geometry = ("Quad@16", "QuadList@12", "QuadStrip@12", "Triangle@12", "TriangleList@12",
                "TriangleStrip@12", "TriangleFan@12", "Line@8", "LineList@12", "LineStrip@12",
                "Point@4", "IndexedPoints@12", "Points@8")
    # The retired triangle writers also used the draw slots. Only consider
    # surviving retail code, and take the original absolute operands as ground truth.
    orig_image = retail.get_memory_mapped_image()
    old_slots = set(range(0x56c9c0, 0x56ca84, 4)) | set(range(0x508700, 0x508720, 4))
    calls = []
    for block in retail.DIRECTORY_ENTRY_BASERELOC:
        for fix in block.entries:
            rva = fix.rva
            if fix.type != 3 or 0x92a64 <= rva < 0x94479 or orig_image[rva-2:rva] != b"\xff\x15":
                continue
            if struct.unpack_from("<I", orig_image, rva)[0] in old_slots:
                calls.append(rva-2)
    assert calls

    expected = {name: addr for name, addr in exports.items() if name.startswith(("_gr", "_gu"))}
    for address in (retail.OPTIONAL_HEADER.ImageBase, 0x600000):
        game.relocate_image(address)
        image = game.get_memory_mapped_image()
        table = struct.unpack_from("<13I", image, 0xd8cd8)
        assert table == tuple(address + exports["_engine" + name] for name in geometry)
        targets = {relative_target(image, call) for call in calls}
        assert targets == set(expected.values())
    print(f"Verified {len(geometry)} geometry bindings and {len(calls)} direct calls at two load addresses.")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("linked", type=Path)
    parser.add_argument("--renderer", type=Path, default=root / "build" / "renderer.pe")
    args = parser.parse_args()
    check(args.original, args.linked, args.renderer)
