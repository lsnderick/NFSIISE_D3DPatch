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


def check_import_layout(game, module, delta):
    # The XP loader must be able to fill every slot before the startup dialog.
    iat = game.OPTIONAL_HEADER.DATA_DIRECTORY[12]
    slots = iat.VirtualAddress
    for dll in sorted(game.DIRECTORY_ENTRY_IMPORT, key=lambda d: d.struct.FirstThunk):
        assert slots == dll.struct.FirstThunk, "Disjoint import address tables"
        size = 4 * (len(dll.imports) + 1)
        section = game.get_section_by_rva(slots)
        assert section.IMAGE_SCN_MEM_WRITE and section.contains_rva(slots + size - 1)
        assert not section.IMAGE_SCN_MEM_EXECUTE
        assert game.get_data(slots, size) == game.get_data(dll.struct.OriginalFirstThunk, size)
        slots += size
    assert slots == iat.VirtualAddress + iat.Size

    # Check every relocated reference, including indirect calls via DLL stubs.
    symbols = imports_by_address(module)
    references = {}
    for block in module.DIRECTORY_ENTRY_BASERELOC:
        for entry in block.entries:
            if entry.type == 3:
                target = module.get_dword_at_rva(entry.rva) - module.OPTIONAL_HEADER.ImageBase
                if target in symbols:
                    references[entry.rva + delta] = symbols[target]
    assert set(references.values()) == set(symbols.values())
    return references


def relative_target(image, rva):
    assert image[rva] == 0xe8, f"Expected direct call at RVA {rva:x}"
    return rva + 5 + struct.unpack_from("<i", image, rva+1)[0]


def check(original, linked, renderer):
    retail = pefile.PE(str(original))
    game = pefile.PE(str(linked))
    module = pefile.PE(str(renderer))
    image = Path(linked).read_bytes().lower()
    for marker in ("glide", "3dfx", "sst_", "voodoo", "sgl.dll", "sgltri_", "sgl_", "powervr"):
        for encoding in ("ascii", "utf-16le"):
            assert marker.encode(encoding) not in image, marker
    targets={game.get_dword_at_rva(entry.rva)
             for block in game.DIRECTORY_ENTRY_BASERELOC for entry in block.entries if entry.type==3}
    for start, end in ((0x4366e0,0x4367fd), (0x491bb0,0x494479), (0x49d250,0x49f91c),
                       (0x4d8d0c,0x4d8d98), (0x4cef9c,0x4cf284), (0x4c8128,0x4c8488),
                       (0x4cb930,0x4cb960), (0x4c9140,0x4c9154), (0x4ce660,0x4cea50)):
        assert not any(start<=target<end for target in targets), hex(start)
    assert game.get_data(0x271c1,5)==b"\xb8\x01\x00\x00\x00"
    assert game.get_data(0x2e765,6)==retail.get_data(0x2e765,6)
    assert game.get_data(0x2e770,6)==retail.get_data(0x2e770,6)
    assert not game.get_warnings(), game.get_warnings()
    assert retail.OPTIONAL_HEADER.AddressOfEntryPoint == game.OPTIONAL_HEADER.AddressOfEntryPoint
    dialog = next(kind for kind in game.DIRECTORY_ENTRY_RESOURCE.entries if kind.id == 5)
    template = next(item for item in dialog.directory.entries if item.id == 1)
    leaf = template.directory.entries[0].data.struct
    data = game.get_data(leaf.OffsetToData, leaf.Size)
    assert struct.unpack_from("<H", data, 8)[0] == 4
    assert all((s + "\0").encode("utf-16le") in data for s in ("&Play", "Cancel"))
    assert (game.OPTIONAL_HEADER.MajorSubsystemVersion, game.OPTIONAL_HEADER.MinorSubsystemVersion) == (4, 0)
    # The linked renderer reaches the graphics driver through DirectDraw.
    # Keep an external renderer loader out of the runtime dependencies.
    native_imports = set(imports_by_address(module).values())
    assert {dll for dll, _, _ in native_imports} == {b"ddraw.dll", b"user32.dll", b"kernel32.dll"}
    assert {name for dll, name, _ in native_imports if dll == b"ddraw.dll"} == {b"DirectDrawCreate"}
    assert not any(name and name.startswith(b"LoadLibrary") for _, name, _ in native_imports)
    original_imports = imports_by_address(retail)
    imports = imports_by_address(game)
    assert original_imports.items() <= imports.items()
    assert {name[0] for name in imports.values()} == {name[0] for name in original_imports.values()}
    assert not game.OPTIONAL_HEADER.DATA_DIRECTORY[0].Size

    code = next(s for s in game.sections if s.Name.rstrip(b"\0") == b".d3dcode")
    delta = code.VirtualAddress - module.sections[0].VirtualAddress
    import_refs = check_import_layout(game, module, delta)
    exports = {s.name.decode(): s.address + delta for s in module.DIRECTORY_ENTRY_EXPORT.symbols}
    # Match the actual dispatch order used by the retail engine. Empty is a
    # reserved callback, and the first entry describes the renderer to the game.
    names = (
        "Probe@0", "Init@0", "Shutdown@0", "SelectDisplay@4", "Open@12",
        "AllocTexture@20", "UpdateTexture@12", "ResetTextures@0", "Buffer@4",
        "Clear@0", "Idle@0", "Flip@0", None, "Sync@4", "Clip@16", "State@8",
        "SelectTexture@4", "Lock@0", "Unlock@4", "Read@20", "Write@20",
        "Quad@16", "QuadList@12", "QuadStrip@12", "Triangle@12", "TriangleList@12",
        "TriangleStrip@12", "TriangleFan@12", "Line@8", "LineList@12", "LineStrip@12",
        "Point@4", "IndexedPoints@12", "Points@8",
    )
    assert all(name.startswith(("_engine", "_effect")) for name in exports)
    retired = ((0x91bb0, 0x94479), (0x366e0, 0x367fd))
    old_slots = set(range(0x16c9c0, 0x16ca84, 4)) | set(range(0x108700, 0x108720, 4))
    relocations = [entry.rva for block in game.DIRECTORY_ENTRY_BASERELOC
                   for entry in block.entries if entry.type == 3]
    calls = {
        "engineChooseResolution@0": (0xc33d1,),
        "engineNormalizeCameraAxis@4": (0x4c3e3,),
        "engineReplayZoom@16": (0x4c2e9,),
        "engineHasDiskSpace@4": (0x5c73,),
        "engineHudLine@8": (0x28da5,),
        "engineMenuFrame@12": (0xc33b1,),
        "engineDescribeBuffer@4": (0x95e30,),
        "engineLockBuffer@4": (0x95cf5,),
        "engineRequiredLock@0": (0x95f37,),
        "engineState@8": (0x26c43, 0x26eea),
        "engineStepBrightness@8": (0x26e38,),
        "engineBrightnessLevel@4": (0xfd72,),
        "effectWrap@0": (0x295cb, 0x29aa9),
        "effectClamp@0": (0x295e2, 0x29ac6),
        "effectKeyEnabled@4": (0x28bb5, 0x2e84c),
        "effectKeyColor@4": (0x28bc7,),
        "effectFogTable@4": (0x2b3f2, 0x2b40c),
        "effectFogColor@4": (0x2b441,),
        "effectFogCurve@8": (0x2b480,),
        "effectFogOn@0": (0x2b29e,),
    }
    if "_engineXPStartup@0" in exports:
        calls["engineXPStartup@0"] = calls.pop("engineChooseResolution@0")
        calls["engineXPMemory@4"] = (0x2e8cb, 0xa0331, 0xa0355, 0xa0379, 0xa03a6)
    assert len(names) == 34
    for address in (retail.OPTIONAL_HEADER.ImageBase, 0x600000):
        game.relocate_image(address)
        image = game.get_memory_mapped_image()
        for pos, expected in import_refs.items():
            slot = struct.unpack_from("<I", image, pos)[0] - address
            assert imports[slot] == expected
        entry = game.OPTIONAL_HEADER.AddressOfEntryPoint
        assert image[entry:entry+5] == b"\xe9" + struct.pack("<i", 0xc33d0-(entry+5))
        assert image[0xc33d0] == 0x60 and image[0xc33d6:0xc33d8] == b"\x61\xe9"
        original = entry+5 + struct.unpack("<i", retail.get_data(entry+1, 4))[0]
        assert 0xc33dc + struct.unpack_from("<i", image, 0xc33d8)[0] == original
        records = struct.unpack_from("<35I", image, 0xd8c80)
        assert records[0] == address + 0x9d140
        assert records[1:] == tuple(address + exports["_engine" + n] if n else 0 for n in names)
        assert struct.unpack_from("<I", image, 0xb6d81)[0] == address + 0xb69aa
        # The full-frame path needs all three pointers rebased. Unsupported
        # drivers resume at the instruction following the original pushes.
        guard = 0xc33a0
        assert image[0x24e70:0x24e76] == b"\xe9" + struct.pack("<i", guard-0x24e75) + b"\x90"
        for pos, target in ((2, 0xd2aa0), (8, 0xd2b40), (13, 0xd905c)):
            assert struct.unpack_from("<I", image, guard+pos)[0] == address+target
        assert image[guard+22:guard+34] == b"\x85\xc0\x61\x74\x01\xc3\x53\x51\x52\x56\x57\x55"
        assert image[guard+34:guard+39] == b"\xe9" + struct.pack("<i", 0x24e76-(guard+39))
        # Logos are uploaded at menu entry, outside the animation loop.
        setup = relative_target(image, 0xc192)
        player_one, player_two = struct.unpack_from("<II", image, 0xd1dc4)
        players = [struct.unpack_from("<I", image, slot-address+4)[0] for slot in (player_one,player_two)]
        showcase_links = [struct.unpack_from("<I", image, menu-address+32)[0] for menu in players]
        assert showcase_links[0] == showcase_links[1]
        showcase = struct.unpack_from("<I", image, showcase_links[0]-address+4)[0]
        assert relative_target(image, setup) == 0x5690
        assert image[setup+5:setup+11] == b"\x81\xfe" + struct.pack("<I", address + 0xd090c)
        assert image[setup+11:setup+23] == b"\x74\x0c\x81\x3d" + struct.pack("<II", address+0xd0348, showcase)
        assert image[setup+23:setup+26] == b"\x75\x15\x60"
        assert image[setup+26:setup+40] == image[0xc629:0xc637]
        assert relative_target(image, setup+40) == relative_target(image, 0xc637) == 0xb6b4
        assert image[setup+45:setup+47] == b"\x61\xc3"
        # The Location menu links identify its three children in display order.
        # Only the Track Info path also matches when the destination differs.
        location = address + 0xd090c
        options = struct.unpack_from("<3I", image, 0xd090c + 20)
        info, records_menu, stats = (struct.unpack_from("<I", image, p-address+4)[0] for p in options)
        assert image[0xc229:0xc22e] == b"\xa1" + struct.pack("<I", address + 0xd0348)
        pos = relative_target(image, 0xc22e)
        expected = (b"\x3d" + struct.pack("<I", showcase) + b"\x75\x01\xc3"
                    + b"\x3d" + struct.pack("<I", info) + b"\x75\x01\xc3"
                    + b"\x81\xfe" + struct.pack("<I", location) + b"\x74\x01\xc3"
                    + b"\x3d" + struct.pack("<I", records_menu) + b"\x75\x01\xc3"
                    + b"\x3d" + struct.pack("<I", stats) + b"\xc3")
        assert image[pos:pos+len(expected)] == expected
        assert image[0xc233:0xc235] == b"\x75\x19"
        assert image[0xc235:0xc23a] == b"\xba" + struct.pack("<I", address + 0xc6530)
        assert image[0xc6530:0xc6535] == b"blk6\0"
        assert relative_target(image, 0xc23f) == 0x81324
        assert image[0xc244:0xc249] == b"\xba\x01\0\0\0"
        assert relative_target(image, 0xc249) == relative_target(image, 0xc224) == 0x26770
        # Both pause descriptors must be detached before their retail destructor
        # runs. Each conditional branch skips exactly one call for a null slot.
        pos = 0x26d24
        for slot in (0xd2b3c, 0xd2b38):
            pointer = struct.pack("<I", address + slot)
            assert image[pos:pos+15] == b"\xa1"+pointer+b"\x89\x15"+pointer+b"\x85\xc0\x74\x05"
            assert relative_target(image, pos+15) == 0x81210
            pos += 20
        for start, stop in retired:
            assert image[start:stop] == b"\xcc" * (stop-start)
        for pos in relocations:
            target = struct.unpack_from("<I", image, pos)[0] - address
            assert target not in old_slots and not any(lo <= target < hi for lo, hi in retired)
        for name, sites in calls.items():
            assert all(relative_target(image, pos) == exports["_" + name] for pos in sites)
        # Follow all the material switch entries. A skipped blend operation
        # branches straight to the draw or exit according to the material.
        for table, before_end, after_end, keep_before in (
                (0x29400, 0x295c7, 0x2967b, False), (0x29820, 0x29aa7, 0x29bc5, False),
                (0x2a0a0, 0x2a16d, 0x2a1e0, True), (0x2adb0, 0x2b18a, 0x2b208, True)):
            entries = [v-address for v in struct.unpack_from("<8I", image, table)]
            actions = ("Alpha", "Add", "Darken", None if keep_before else "Add",
                       "Alpha", "Add", None, "Add")
            for i, (pos, action) in enumerate(zip(entries, actions)):
                if action:
                    assert relative_target(image, pos) == exports["_effect" + action + "@0"]
                else:
                    assert pos == (before_end if i < 4 else after_end)
    print("Verified native renderer dispatch, all material branches and both load addresses.")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("linked", type=Path)
    parser.add_argument("--renderer", type=Path, default=root / "build" / "renderer.pe")
    args = parser.parse_args()
    check(args.original, args.linked, args.renderer)
