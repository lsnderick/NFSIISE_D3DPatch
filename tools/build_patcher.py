"""Build the distributable Windows patcher. Only its EXE goes in the ZIP."""
import argparse
import hashlib
from pathlib import Path
import sys
import struct
import subprocess
from zipfile import ZipFile, ZIP_DEFLATED

import pefile
from make_exe import convert, SOURCE_SHA256

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
NAME = "NFSIISE_D3D_Patcher"
IMPORTS = {
    "kernel32": """GetModuleHandleA@4 ExitProcess@4 CreateFileA@28 ReadFile@20 WriteFile@20
        CloseHandle@4 GetFileSize@8 GetFileAttributesA@4 GetFullPathNameA@16 GetCurrentDirectoryA@8
        CreateFileMappingA@24 MapViewOfFile@20 UnmapViewOfFile@4 GetTempFileNameA@16
        MoveFileA@8 CopyFileA@12 DeleteFileA@4 FlushFileBuffers@4 GetLastError@0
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('retail', type=Path)
    parser.add_argument('--zig', default='zig')
    args = parser.parse_args()
    source = args.retail.read_bytes()
    if hashlib.sha256(source).hexdigest() != SOURCE_SHA256:
        parser.error("Please supply a supported original NFS2SEA.EXE.")
    subprocess.run([sys.executable, str(ROOT/'tools/build.py'), '--zig', args.zig],check=True)
    target = bytes(convert(source,(BUILD/'renderer.pe').read_bytes()))
    folder = BUILD/'patcher'
    folder.mkdir(exist_ok=True)
    header = f'#define SOURCE_SIZE {len(source)}u\n#define TARGET_SIZE {len(target)}u\n'
    header += array('sourceHash', hashlib.sha256(source).digest())
    header += array('targetHash', hashlib.sha256(target).digest())
    header += array('operations', recipe(source,target))
    ini = (ROOT/'NFS2SED3D.INI').read_text().replace('\n','\r\n').encode('ascii')
    (folder/'payload.h').write_text(header + array('defaultIni',ini))
    def zig(*arguments):
        subprocess.run([args.zig,*arguments],cwd=folder,check=True)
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


if __name__ == '__main__':
    main()
