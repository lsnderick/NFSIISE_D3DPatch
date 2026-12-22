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
# Game renderer interface preceding the geometry callbacks. The empty slot
# is reserved by the engine. Addresses identify the supported input image.
OPERATIONS = (
    (0x4920a0, 'Probe@0'),
    (0x492184, 'Init@0'),
    (0x4921fc, 'Shutdown@0'),
    (0x492160, 'SelectDisplay@4'),
    (0x492258, 'Open@12'),
    (0x4923a4, 'AllocTexture@20'),
    (0x49249c, 'UpdateTexture@12'),
    (0x4924f0, 'ResetTextures@0'),
    (0x4925c0, 'Buffer@4'),
    (0x4925dc, 'Clear@0'),
    (0x4925f4, 'Idle@0'),
    (0x4925f8, 'Flip@0'),
    (0x0, None),
    (0x492608, 'Sync@4'),
    (0x492654, 'Clip@16'),
    (0x492678, 'State@8'),
    (0x492528, 'SelectTexture@4'),
    (0x492960, 'Lock@0'),
    (0x4929c4, 'Unlock@4'),
    (0x4929f4, 'Read@20'),
    (0x492a2c, 'Write@20'),
)
# Material effects select four styles through a jump table before drawing and
# another afterwards. Each row gives the tables, original case boundaries,
# and the common continuations; all are addresses in the verified retail EXE.
EFFECT_GROUPS = (
    (0x429400, (0x4295b9,0x429642,0x42964d,0x42965a), 0x4295c7,
               (0x4295f6,0x42965a,0x429670), (0x429602,0x429666,0x42967b)),
    (0x429820, (0x429a99,0x429b8c,0x429b97,0x429ba4), 0x429aa7,
               (0x429ada,0x429ba4,0x429bba), (0x429ae6,0x429bb0,0x429bc5)),
    (0x42a0a0, (0x42a15f,0x42a1ae,0x42a1b5,0x42a1bf), 0x42a16d,
               (0x42a183,0x42a1bf,0x42a1d5), (0x42a18f,0x42a1cb,0x42a1e0)),
    (0x42adb0, (0x42b17c,0x42b1d6,0x42b1dd,0x42b1e7), 0x42b18a,
               (0x42b1a6,0x42b1e7,0x42b1fd), (0x42b1b2,0x42b1f3,0x42b208)),
)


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

    def replace(start, end, code=b"", fill=0xcc):
        if len(code)>end-start:
            raise ValueError(f"Replacement too large at {start:x}.")
        relocs.difference_update(range(start-base,end-base))
        out[offset(start):offset(end-1)+1]=code.ljust(end-start,bytes([fill]))

    def pointer(va, old, target):
        if va-base not in relocs or u32(out,offset(va))!=old:
            raise ValueError(f"Unexpected game pointer at {va:x}.")
        put32(out,offset(va),target)

    def call_address(at, target):
        return b"\xe8" + struct.pack("<i", target - (at + 5))

    def call(at, name):
        return call_address(at, symbols["_"+name])

    def jump(at, dest):
        distance=dest-(at+2)
        if -128<=distance<=127:
            return b"\xeb"+struct.pack("b",distance)
        return b"\xe9"+struct.pack("<i",dest-(at+5))

    def invoke(start,end,name,prefix=b"",resume=None):
        code=prefix+call(start+len(prefix),name)
        if resume is not None:
            code+=jump(start+len(code),resume)
        replace(start,end,code,0x90)

    # Show the dialog once, before the retail runtime initializes the display.
    # Resume the original startup jump with the incoming registers intact.
    entry = base + game.OPTIONAL_HEADER.AddressOfEntryPoint
    startup, chooser = 0x4ae958, 0x4c33d0
    if out[offset(entry):offset(entry)+5] != jump(entry, startup):
        raise ValueError("Unexpected game startup jump.")
    start_func = "engineChooseResolution@0"
    if "_engineXPStartup@0" in symbols:
        start_func = "engineXPStartup@0"
        # Keep the original stdcall convention and resume after each 7-byte call.
        for site in (0x42e8cb, 0x4a0331, 0x4a0355, 0x4a0379, 0x4a03a6):
            if out[offset(site):offset(site)+7] != bytes.fromhex("2e ff 15 0c 45 4c 00"):
                raise ValueError(f"Unexpected memory status call at {site:x}.")
            invoke(site, site+7, "engineXPMemory@4")
    code = b"\x60" + call(chooser+1, start_func) + b"\x61"
    code += jump(chooser+len(code), startup)
    if any(out[offset(chooser):offset(chooser)+len(code)]):
        raise ValueError("Unexpected data in startup padding.")
    replace(chooser, chooser+len(code), code)
    replace(entry, entry+5, jump(entry, chooser))

    # Leave the game's shared fixed-point math intact. Only the two axes
    # of the target-facing camera need more precise normalization. Reuse
    # the former negative-distance branch for the Watcom register adapter.
    adapter = 0x44c3e0
    code = b"\x51\x52\x50" + call(adapter+3, "engineNormalizeCameraAxis@4")
    replace(adapter, 0x44c3fb, code + b"\x5a\x59\xc3")
    for site in (0x449f61, 0x44a062):
        if out[offset(site):offset(site)+5] != call_address(site, 0x45cc70):
            raise ValueError("Unexpected camera normalization call.")
        replace(site, site+5, call_address(site, adapter))

    # Skip both approximate distance calls. Once the viewport is set up,
    # EAX indexes the current camera and the saved eye is at ESP+4.
    replace(0x44c242, 0x44c274, jump(0x44c242, 0x44c274))
    zoom = 0x44c2ce
    args = b"\x8d\x54\x24\x04"                         # lea edx,[esp+4]
    args += b"\x8b\x80" + struct.pack("<I", 0x4d3a94)  # current target
    args += b"\x05\x9c\x00\x00\x00"                   # target position
    args += b"\x68" + struct.pack("<I", 0x4d8a40)      # integer projection
    args += b"\x68" + struct.pack("<I", 0x4d30b0)      # floating-point lens
    args += b"\x52\x50"
    invoke(zoom, 0x44c358, "engineReplayZoom@16", args, resume=0x44c358)
    relocs.update(zoom + operand - base for operand in (6, 16, 21))

    # Location and the return from Showcase rebuild the menu texture slots.
    # Populate its transparent logo images before the intro draws its first
    # quad. The interactive menu normally populates them only after the slide.
    # This entry uses the verified zero padding at the end of the retail code.
    setup = 0x4c3300
    menu_init = 0x40c192
    build_logos = 0x40b6b4
    location = 0x4d090c
    previous, showcase = 0x4d0348, 0x4d0d64
    code = bytearray(call_address(setup, 0x405690))  # original menu setup
    code += b"\x81\xfe" + struct.pack("<I", location)  # cmp esi, Location
    code += b"\x74\x0c\x81\x3d" + struct.pack("<II", previous, showcase)
    skip = len(code)
    code += b"\x75\x00\x60"  # other menus return; save the Watcom registers
    # Use the interactive menu's own arguments: EAX=1, EDX=2000, ECX=ESI, EBX=0.
    code += out[offset(0x40c629):offset(0x40c637)]
    code += call_address(setup + len(code), build_logos) + b"\x61\xc3"
    code[skip+1] = len(code) - 1 - (skip + 2)
    if any(out[offset(setup):offset(setup) + len(code)]):
        raise ValueError("Unexpected data in the menu setup padding.")
    replace(setup, setup + len(code), code)
    relocs.update(setup + operand - base for operand in (7, 15, 19))
    replace(menu_init, menu_init + 5, call_address(menu_init, setup))

    # The fade and slide both read the main menu background from layer 1.
    # Reuse the Track Info upload when returning to Location from Records or
    # Personal Statistics. Statistics can also lead back to a different menu.
    check = 0x4c3330
    site = 0x40c229
    track_info, records, statistics = 0x4d075c, 0x4d0830, 0x4d0710
    # EAX is assigned on both paths of the existing JNE after this call.
    replace(site, site + 10, b"\xa1" + struct.pack("<I", previous) + call_address(site + 5, check))
    relocs.add(site + 1 - base)
    # Showcase and Track Info replace the menu archive. Records and Statistics
    # only need this upload when returning to Location.
    code = bytearray()
    operands = []
    for compare, menu, continue_if in (
            (b"\x3d", showcase, 0x75), (b"\x3d", track_info, 0x75),
            (b"\x81\xfe", location, 0x74),
            (b"\x3d", records, 0x75), (b"\x3d", statistics, None)):
        code.extend(compare)
        operands.append(len(code))
        code.extend(struct.pack("<I", menu))
        if continue_if is not None:
            # Jump over RET to continue testing when this case is undecided.
            code.extend((continue_if, 1, 0xc3))
    code.append(0xc3)
    if any(out[offset(check):offset(check) + len(code)]):
        raise ValueError("Unexpected data in the menu background check padding.")
    replace(check, check + len(code), code)
    relocs.update(check + operand - base for operand in operands)

    # Track Info allocates the two 20 x 15 menu layers before its opening
    # fade. Their tile handles already exist, but neither layer has an image
    # until the game uploads 'sldr' and 'back'. The retail uploader records
    # the source pointer for each layer and setup clears both pointers.
    # Check once per layer, before either grid routine touches the handles.
    layer_sources = 0x4e9344
    for draw, guard, frame_size, stack_args in (
            (0x426050, 0x4c3360, 0x28, 4), (0x426190, 0x4c3380, 0x40, 12)):
        prologue = bytes((0x56, 0x57, 0x55, 0x83, 0xec, frame_size))
        if out[offset(draw):offset(draw)+len(prologue)] != prologue:
            raise ValueError(f"Unexpected menu grid prologue at {draw:x}.")
        code = bytearray(b"\x83\x3c\x85" + struct.pack("<I", layer_sources) + b"\x00")
        code += b"\x75\x03\xc2" + struct.pack("<H", stack_args)  # empty layer: return
        code += prologue
        code += jump(guard + len(code), draw + len(prologue))
        if any(out[offset(guard):offset(guard)+len(code)]):
            raise ValueError(f"Unexpected data in menu grid padding at {guard:x}.")
        replace(guard, guard + len(code), code)
        relocs.add(guard + 3 - base)
        replace(draw, draw + len(prologue), jump(draw, guard), 0x90)

    # Only the full-screen software menu compositor takes this entry point.
    # Preserve the original tile loop for drivers without a usable page.
    draw, guard = 0x424e70, 0x4c33a0
    prologue = b"\x53\x51\x52\x56\x57\x55"
    if out[offset(draw):offset(draw)+len(prologue)] != prologue:
        raise ValueError("Unexpected full-screen menu entry.")
    code = bytearray(b"\x60\x68" + struct.pack("<I", 0x4d2aa0))  # pushad; quad
    code += b"\xff\x35" + struct.pack("<I", 0x4d2b40)  # scratch texture
    code += b"\x68" + struct.pack("<I", 0x4d905c)  # active menu window
    code += call(guard + len(code), "engineMenuFrame@12")
    code += b"\x85\xc0\x61\x74\x01\xc3"  # test eax; popad; jz fallback; ret
    code += prologue
    code += jump(guard + len(code), draw + len(prologue))
    if any(out[offset(guard):offset(guard)+len(code)]):
        raise ValueError("Unexpected data in menu frame padding.")
    replace(guard, guard + len(code), code)
    relocs.update(guard + operand - base for operand in (2, 8, 13))
    replace(draw, draw + len(prologue), jump(draw, guard), 0x90)

    # Track Info has already uploaded the selected track's 'rec6' emblem
    # into its own 256 x 256 texture. Use the track-change wipe on entry as
    # well. Both routes then load 'sldr' and 'back' and play the usual reveal.
    # Keep the timer reset at 0x41c382. Use the same black clear as the
    # retail reveal and preserve ECX for the subsequent image uploads.
    site = 0x41c389
    code = b"\x51\x6a\x00\x6a\x04\xff\x15" + struct.pack("<I", 0x561544) + b"\x59"
    code += call_address(site + len(code), 0x425730)
    replace(site, 0x41c3b5, code + jump(site + len(code), 0x41c3b5))
    relocs.add(site + 7 - base)
    # The wipe is private to Track Info. Keep its clear, idle, flip and all
    # 24 brightness steps. Submit one emblem layer for each frame.
    site = 0x425750
    args = b"\x56\xff\x35" + struct.pack("<I", 0x4d2c58)  # phase, current logo
    code = args + call(site + len(args), "engineTrackLogoGrid@8") + b"\x83\xee\x0a"
    replace(site, 0x425781, code + jump(site + len(code), 0x425781))
    relocs.add(site + 3 - base)

    # The Watcom free-space predicate takes the requested byte count in EAX.
    prefix = b"\x51\x52\x50"
    replace(0x405c70, 0x405cd2, prefix + call(0x405c73, "engineHasDiskSpace@4") + b"\x5a\x59\xc3")
    # Flat-color HUD lines include the four offset strokes of the course map.
    invoke(0x428da5, 0x428dab, "engineHudLine@8")

    # Window setup reads only the two descriptor fields. The separate
    # drawing paths respectively check for failure or require a valid lock.
    invoke(0x495e30, 0x495e3c, "engineDescribeBuffer@4")
    replace(0x495e44, 0x495e45, b"", 0x90)  # no descriptor to unlock
    replace(0x495e48, 0x495e4e, b"", 0x90)
    invoke(0x495cf5, 0x495d01, "engineLockBuffer@4")
    invoke(0x495f37, 0x495f3d, "engineRequiredLock@0")

    # Keep the installed DirectX version check and its output field.
    replace(0x42e99d,0x42e9bb,b"\x89\x54\x24\x48\xeb\x18")
    # Remove calls to the effects DLL initializer and destructor.
    for at in (0x42e6fa,0x42e7a8):
        replace(at,at+5,b"",0x90)
    replace(0x4366e0,0x4367fd)
    replace(0x491bb0,0x494479)
    # The description is used by the game's common renderer selector.
    put32(out,offset(0x49d16a),0x44334435)  # 'D3D5'
    out[offset(0x4cef90):offset(0x4cef90)+12]=b"Direct3D 5\0\0"
    # Keep the width and height stores between the obsolete driver
    # environment arguments. The game sets brightness through DirectX.
    for at in (0x42e760,0x42e76b,0x42e776):
        replace(at,at+5,b"",0x90)
    setup=b"\x89\xeb\x31\xd2\x31\xc9\x31\xc0"  # EBX=EBP, clear EDX, ECX, EAX
    replace(0x4618ee,0x461928,setup+jump(0x4618ee+len(setup),0x461928))

    # Remove the retired DLL error handler and its language table. Leave
    # both adjacent DirectX diagnostics and the shared startup code intact.
    replace(0x42ea09,0x42ea39)
    replace(0x42e240,0x42e258,fill=0)
    replace(0x4c963c,0x4c9648,b"d3dShape",0)
    for start,end in ((0x4c8128,0x4c8488),(0x4c90c8,0x4c90d4),(0x4c9140,0x4c9154),
                      (0x4c96e8,0x4c97b0),(0x4cb930,0x4cb960),(0x4ce660,0x4cea50)):
        replace(start,end,fill=0)

    # The sole renderer selection at 0x4271c1 requests slot 1. Retire the
    # unused PowerVR slot, its private implementation and DLL symbol names.
    replace(0x4d8d0c,0x4d8d98,fill=0)
    replace(0x49d250,0x49f91c)
    replace(0x4cef9c,0x4cf284,fill=0)

    for i,(old,name) in enumerate(OPERATIONS):
        if name:
            pointer(0x4d8c84+4*i,old,symbols["_engine"+name])
    for i,(old,name,argc) in enumerate(GEOMETRY):
        pointer(0x4d8cd8+4*i,old,symbols[f"_engine{name}@{argc}"])
    for at in (0x426c43,0x426eea):
        invoke(at,at+5,"engineState@8")

    # A pause surface can already have been released when the race returns
    # to the front end. The retail surface destructor requires a live pointer
    # in EAX. Detach each descriptor before calling it, preserving its order.
    start=0x426d1e
    code=bytearray(b"\x89\x15"+struct.pack("<I",0x4d2b30))  # active = EDX (zero)
    absolutes=[start+2]
    for slot in (0x4d2b3c,0x4d2b38):
        here=start+len(code)
        address=struct.pack("<I",slot)
        code+=b"\xa1"+address+b"\x89\x15"+address  # load EAX, clear slot
        absolutes.extend((here+1,here+7))
        code+=b"\x85\xc0\x74\x05"  # skip the release for an empty slot
        code+=b"\xe8"+struct.pack("<i",0x481210-(start+len(code)+5))
    replace(start,0x426d50,bytes(code)+b"\x5a\xc3")
    relocs.update(va-base for va in absolutes)

    # Both the setting keys and the label use the same integer step. The
    # Watcom keyboard routine takes its direction in EAX and preserves ECX/EDX.
    gamma=struct.pack("<I",0x4d2b34)
    start=0x426e30
    prefix=b"\x51\x52\x50\x68"+gamma
    replace(start,0x426ea3,prefix+call(start+len(prefix),"engineStepBrightness@8")+b"\x5a\x59\xc3")
    relocs.add(start+4-base)
    start=0x40fd6c
    prefix=b"\xff\x35"+gamma
    code=prefix+call(start+len(prefix),"engineBrightnessLevel@4")+b"\x50"
    replace(start,0x40fd8d,code+jump(start+len(code),0x40fd8d))
    relocs.add(start+2-base)

    # Blend factors are known for each material branch at build time. The
    # last two groups used the dispatch index as a factor: at index 12 the
    # working renderer ignored it. The same applies to index 8 after a draw.
    for index,(table,lead,resume,tail,end) in enumerate(EFFECT_GROUPS):
        invoke(lead[0],resume,"effectAlpha@0")
        invoke(lead[1],lead[2],"effectAdd@0",resume=resume)
        invoke(lead[2],lead[3],"effectDarken@0",resume=resume)
        if index>=2:
            pointer(table+12,lead[1],resume)
        invoke(tail[0],end[0],"effectAlpha@0")
        invoke(tail[1],end[1],"effectAdd@0")
        pointer(table+16+8,tail[2],end[2])
        replace(tail[2],end[2])

    # Preserve the two original register assignments interleaved with
    # texture arguments. ESP in the first assignment was 12 bytes lower.
    invoke(0x4295c7,0x4295d7,"effectWrap@0",b"\x8b\x5c\x24\x28")
    invoke(0x429aa7,0x429ab5,"effectWrap@0",b"\x89\xeb")
    invoke(0x4295e2,0x4295ee,"effectClamp@0")
    invoke(0x429ac6,0x429ad2,"effectClamp@0")
    # The race's key color, fog curve and color are game data already in
    # the native representation. Keep their arguments and call directly.
    for at,name in ((0x428bb5,"effectKeyEnabled@4"),(0x428bc7,"effectKeyColor@4"),
                    (0x42e84c,"effectKeyEnabled@4"),(0x42b3f2,"effectFogTable@4"),
                    (0x42b40c,"effectFogTable@4"),(0x42b441,"effectFogColor@4"),
                    (0x42b480,"effectFogCurve@8")):
        invoke(at,at+6,name)
    replace(0x42b28e,0x42b290,b"",0x90)
    invoke(0x42b29e,0x42b2a4,"effectFogOn@0")

    # Reject any remaining address reference to a retired hardware routine,
    # loader slot or old effect function pointer.
    for rva in relocs:
        value=u32(out,game.get_offset_from_rva(rva))
        if (0x491bb0<=value<0x494479 or 0x4366e0<=value<0x4367fd or
                0x56c9c0<=value<0x56ca84 or 0x508700<=value<0x508720):
            raise ValueError(f"Unbound hardware reference at RVA {rva:x}.")


def link_imports(game, native, out, image, shift):
    """Keep all loader-written addresses together in the game's writable .idata."""
    # Windows XP needs to locate the IAT before the first instruction runs.
    # Keep the game's slots fixed and place the renderer's slots just before
    # them. The combined descriptors live in .d3dimp, so the old descriptor
    # space can now hold the beginning of the game's import lookup tables.
    lookup = game.OPTIONAL_HEADER.DATA_DIRECTORY[1].VirtualAddress
    native_iat = native.OPTIONAL_HEADER.DATA_DIRECTORY[12]
    first = min(d.struct.FirstThunk for d in game.DIRECTORY_ENTRY_IMPORT)
    end = max(d.struct.FirstThunk + 4*(len(d.imports)+1) for d in game.DIRECTORY_ENTRY_IMPORT)
    start = first - native_iat.Size
    section = game.get_section_by_rva(first)
    if not section.IMAGE_SCN_MEM_WRITE or not section.contains_rva(start):
        raise ValueError("Expected writable space for the renderer imports.")

    descriptors = bytearray()
    for dll in game.DIRECTORY_ENTRY_IMPORT:
        desc = dll.struct
        size = 4*(len(dll.imports)+1)
        if lookup + size > start:
            raise ValueError("Import tables exceed the available .idata space.")
        pos = game.get_offset_from_rva(lookup)
        out[pos:pos+size] = game.get_data(desc.OriginalFirstThunk, size)
        descriptors.extend(struct.pack("<5I", lookup, 0, 0, desc.Name, desc.FirstThunk))
        lookup += size

    for dll in native.DIRECTORY_ENTRY_IMPORT:
        desc = dll.struct
        slot = start + desc.FirstThunk - native_iat.VirtualAddress
        size = 4*(len(dll.imports)+1)
        if slot < start or slot + size > first:
            raise ValueError("Renderer import outside the declared IAT.")
        pos = native.get_offset_from_rva(desc.OriginalFirstThunk)
        for offset in range(pos, pos+size-4, 4):
            hint = u32(image, offset)
            if not hint & 0x80000000:
                put32(image, offset, hint+shift)
        dest = game.get_offset_from_rva(slot)
        out[dest:dest+size] = image[pos:pos+size]
        descriptors.extend(struct.pack("<5I", desc.OriginalFirstThunk+shift, 0, 0,
                                       desc.Name+shift, slot))
    descriptors.extend(bytes(20))
    return descriptors, start, end-start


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
    descriptors, iat_rva, iat_size = link_imports(game, native, out, image, shift)
    native_iat = native.OPTIONAL_HEADER.DATA_DIRECTORY[12]
    iat_base = native.OPTIONAL_HEADER.ImageBase + native_iat.VirtualAddress
    delta = header.ImageBase + shift - native.OPTIONAL_HEADER.ImageBase
    for rva in fixups(native):
        pos = native.get_offset_from_rva(rva)
        value = u32(image, pos)
        if iat_base <= value < iat_base + native_iat.Size:
            put32(image, pos, header.ImageBase + iat_rva + (value - iat_base))
        else:
            put32(image, pos, value + delta)
        relocs.add(shift + rva)

    # The intermediate exports are a link-time symbol map. Only Windows API
    # imports are exposed to the loader in the finished game.
    exports = native.OPTIONAL_HEADER.DATA_DIRECTORY[0]
    pos = native.get_offset_from_rva(exports.VirtualAddress)
    image[pos:pos+exports.Size] = bytes(exports.Size)
    pos = native.get_offset_from_rva(native_iat.VirtualAddress)
    image[pos:pos+native_iat.Size] = bytes(native_iat.Size)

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

    # Resource directory offsets are relative to the root, but each leaf
    # contains an image RVA that moves with the renderer.
    resources = native.OPTIONAL_HEADER.DATA_DIRECTORY[2]
    for kind in native.DIRECTORY_ENTRY_RESOURCE.entries:
        for item in kind.directory.entries:
            for language in item.directory.entries:
                leaf = language.data.struct
                put32(image, leaf.get_file_offset(), leaf.OffsetToData + shift)

    names = {b".rsrc": b".rsrc", b".text": b".d3dcode", b".data": b".d3ddata", b".rdata": b".d3dro"}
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

    for index, rva, size in [(1, imports_rva, len(descriptors)), (12, iat_rva, iat_size),
                             (2, resources.VirtualAddress + shift, resources.Size), (5, reloc_rva, len(reloc_data))]:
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
