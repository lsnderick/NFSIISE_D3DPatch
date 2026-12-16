"""Build the distributable Windows patcher. Only its EXE goes in the ZIP."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import struct
import subprocess
from zipfile import ZipFile, ZIP_DEFLATED

import pefile
from make_exe import convert, SOURCE_SHA256

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
RELEASE = ROOT / "release"
NAME = "NFSIISE_D3D_Patcher"
IMPORTS = {
    "kernel32": """GetModuleHandleA@4 ExitProcess@4 CreateFileA@28 ReadFile@20 WriteFile@20
        CloseHandle@4 GetFileSize@8 GetFileAttributesA@4 GetFullPathNameA@16 GetCurrentDirectoryA@8
        CreateFileMappingA@24 MapViewOfFile@20 UnmapViewOfFile@4 GetTempFileNameA@16
        MoveFileA@8 DeleteFileA@4 FlushFileBuffers@4 GetLastError@0
        lstrlenA@4 lstrcpyA@8 lstrcatA@8""",
    "user32": """DialogBoxParamA@20 EndDialog@8 GetDlgItemTextA@16 SetDlgItemTextA@12
        SendDlgItemMessageA@20 MessageBoxA@16""",
    "shell32": "SHGetMalloc@4 SHBrowseForFolderA@4 SHGetPathFromIDListA@8",
}


def recipe(source, target):
    """Reuse retail bytes in place and reuse moved relocation records by offset."""
    reloc = pefile.PE(data=source).sections[-1].PointerToRawData
    by_block = {}
    for i in range(reloc, len(source) - 15, 2):
        by_block.setdefault(source[i:i+16], i)
    commands = bytearray()
    pending = bytearray()

    def flush():
        if pending:
            commands.extend(b'L' + struct.pack('<I', len(pending)) + pending)
            pending.clear()

    pos = 0
    while pos < len(target):
        if pos < reloc and source[pos] == target[pos]:
            origin = pos
        else:
            origin = by_block.get(target[pos:pos+16])
        if origin is not None:
            end = pos + 1
            while end < len(target) and origin+end-pos < len(source) and target[end] == source[origin+end-pos]:
                end += 1
            flush()
            commands.extend(b'C' + struct.pack('<II', end-pos, origin))
        elif pos+8 <= len(target) and target[pos:pos+8] == target[pos:pos+1]*8:
            end = pos + 8
            while end < len(target) and target[end] == target[pos]:
                end += 1
            flush()
            commands.extend(b'F' + struct.pack('<IB', end-pos, target[pos]))
        else:
            pending.append(target[pos])
            end = pos+1
        pos = end
    flush()
    return commands


def array(name, data):
    rows = [','.join(str(v) for v in data[i:i+24]) for i in range(0,len(data),24)]
    return f'static const BYTE {name}[] = {{\n' + ',\n'.join(rows) + '\n};\n'


def package(compiler, metadata, operations, xp_operations):
    folder = BUILD/'patcher'
    folder.mkdir(exist_ok=True)
    header = f"#define SOURCE_SIZE {int(metadata['source_size'])}u\n"
    header += f"#define TARGET_SIZE {int(metadata['target_size'])}u\n"
    header += array('sourceHash', bytes.fromhex(SOURCE_SHA256))
    header += array('targetHash', bytes.fromhex(metadata['target_sha256']))
    header += array('operations', operations)
    header += f"#define XP_TARGET_SIZE {int(metadata['xp_target_size'])}u\n"
    header += array('xpTargetHash', bytes.fromhex(metadata['xp_target_sha256']))
    header += array('xpOperations', xp_operations)
    ini = (ROOT/'NFS2SED3D.INI').read_text().replace('\n','\r\n').encode('ascii')
    (folder/'payload.h').write_text(header + array('defaultIni',ini))
    def zig(*arguments):
        subprocess.run([compiler,*arguments],cwd=folder,check=True)
    src = ROOT/'patcher'
    zig('cc','-target','x86-windows-gnu','-march=pentium','-mno-mmx','-mno-sse','-Os','-std=c11',
        '-ffreestanding','-fno-builtin','-fno-stack-protector','-Wall','-Wextra','-Werror',
        '-I.', '-c',src/'patcher.c','-o','patcher.obj')
    zig('build-obj',src/'checksum.zig','-target','x86-windows-gnu','-mcpu=pentium',
        '-O','ReleaseSmall','-fsingle-threaded','-femit-bin=checksum.obj')
    zig('rc','--',src/'dialog.rc','dialog.res')
    libs = []
    for name, symbols in IMPORTS.items():
        (folder/(name+'.def')).write_text('LIBRARY '+name+'.dll\nEXPORTS\n'+'\n'.join(symbols.split())+'\n')
        libs.append(name+'.lib')
        zig('dlltool','-m','i386','-k','-d',name+'.def','-l',libs[-1])
    zig('lld-link','/machine:x86','/subsystem:windows,4.0','/osversion:4.0','/entry:start',
        '/nodefaultlib','/safeseh:no','/timestamp:0','/opt:ref','/map:patcher.map',
        '/out:'+NAME+'.exe','patcher.obj','checksum.obj','dialog.res',*libs)
    with ZipFile(BUILD/(NAME+'.zip'),'w',ZIP_DEFLATED) as z:
        z.write(folder/(NAME+'.exe'), NAME+'.exe')
    return hashlib.sha256((folder/(NAME+'.exe')).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('retail', type=Path, nargs='?')
    parser.add_argument('--zig', default='zig')
    parser.add_argument('--prepare-release', metavar='TAG', help='Save the patch data for GitHub Actions')
    parser.add_argument('--from-release', action='store_true', help='Rebuild using the saved patch data')
    args = parser.parse_args()
    if args.from_release:
        if args.retail or args.prepare_release:
            parser.error("--from-release uses only the prepared patch data.")
        metadata = json.loads((RELEASE/'manifest.json').read_text())
        if 'xp_target_size' not in metadata:
            parser.error("These patch data predate the XP option. Build from a retail executable instead.")
        operations = (RELEASE/'operations.bin').read_bytes()
        xp_operations = (RELEASE/'operations-xp.bin').read_bytes()
    else:
        if not args.retail:
            parser.error("Please supply a supported original NFS2SEA.EXE.")
        source = args.retail.read_bytes()
        if hashlib.sha256(source).hexdigest() != SOURCE_SHA256:
            parser.error("Please supply a supported original NFS2SEA.EXE.")
    tag = metadata['tag'] if args.from_release else args.prepare_release
    if tag is not None and not re.fullmatch(r'v[0-9]+\.[0-9]+(?:\.[0-9]+)?', tag):
        parser.error("Expected a version tag such as v1.2.")

    subprocess.run([sys.executable, str(ROOT/'tools/build.py'), '--zig', args.zig, '--xp'], check=True)
    module = (BUILD/'renderer.pe').read_bytes()
    xp_module = (BUILD/'renderer-xp.pe').read_bytes()
    xp_hash = hashlib.sha256(xp_module).hexdigest()
    renderer_hash = hashlib.sha256(module).hexdigest()
    if args.from_release:
        if renderer_hash != metadata['renderer_sha256'] or xp_hash != metadata['xp_renderer_sha256']:
            parser.error("The renderer differs from the one used to prepare the patch.")
    else:
        target = bytes(convert(source, module))
        operations = recipe(source, target)
        xp_target = bytes(convert(source, xp_module))
        xp_operations = recipe(source, xp_target)
        metadata = dict(tag=tag, source_size=len(source), target_size=len(target),
                        target_sha256=hashlib.sha256(target).hexdigest(), renderer_sha256=renderer_hash,
                        xp_target_size=len(xp_target), xp_target_sha256=hashlib.sha256(xp_target).hexdigest(),
                        xp_renderer_sha256=xp_hash)

    digest = package(args.zig, metadata, operations, xp_operations)
    if args.from_release and digest != metadata['patcher_sha256']:
        parser.error("The patcher differs from the verified release build.")
    if args.prepare_release:
        metadata['patcher_sha256'] = digest
        RELEASE.mkdir(exist_ok=True)
        (RELEASE/'operations.bin').write_bytes(operations)
        (RELEASE/'operations-xp.bin').write_bytes(xp_operations)
        (RELEASE/'manifest.json').write_text(json.dumps(metadata, indent=2) + '\n')


if __name__ == '__main__':
    main()
