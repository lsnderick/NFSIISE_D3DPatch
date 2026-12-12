"""Build the i586 renderer with Zig 0.13's Clang, COFF tools and Win32 headers."""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"

IMPORTS = {
    "kernel32": ["GetModuleHandleA@4", "GetProcAddress@8", "GetModuleFileNameA@12",
                 "GetDiskFreeSpaceA@20", "GetPrivateProfileIntA@16", "GetProcessHeap@0", "HeapAlloc@12", "HeapFree@12",
                 "WritePrivateProfileStringA@16", "ExitProcess@4"],
    "user32": ["wsprintfA", "MessageBoxA@16", "GetDC@4", "ReleaseDC@8", "CreateWindowExA@48",
               "DestroyWindow@4", "ShowWindow@8", "DialogBoxParamA@20",
               "SendDlgItemMessageA@20", "EndDialog@8"],
    "ddraw": ["DirectDrawCreate@12"],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", default="zig")
    args = parser.parse_args()
    BUILD.mkdir(exist_ok=True)
    # The retail menu has fourteen gamma settings. Store source-ramp indices
    # in the image so a Pentium never computes a power while moving the slider.
    rows = []
    for tenth in range(10, 24):
        row = [round(255 * (i / 255) ** (10 / tenth)) for i in range(256)]
        rows.append("    {" + ",".join(map(str, row)) + "}")
    (BUILD / "gamma_steps.h").write_text(
        "static const BYTE gammaSteps[14][256] = {\n" + ",\n".join(rows) + "\n};\n")
    objects = []
    for src in sorted((ROOT / "src").glob("*.c")):
        obj = BUILD / (src.stem + ".obj")
        subprocess.run([args.zig, "cc", "-target", "x86-windows-gnu", "-march=pentium",
                        "-mno-sse", "-mno-mmx", "-std=c11", "-O2", "-ffreestanding",
                        "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-fno-stack-protector", "-fno-builtin", "-Wall", "-Wextra",
                        "-Werror", "-c", str(src), "-o", str(obj)], check=True)
        objects.append(obj)
    icon = BUILD / "game.res"
    subprocess.run([args.zig, "rc", "--", "game.rc", str(icon)], cwd=ROOT/"assets", check=True)
    libs = []
    for name, symbols in IMPORTS.items():
        definition = BUILD / (name + ".def")
        definition.write_text("LIBRARY " + name + ".dll\nEXPORTS\n" + "\n".join(symbols) + "\n")
        lib = BUILD / (name + ".lib")
        subprocess.run([args.zig, "dlltool", "-m", "i386", "-k", "-d", str(definition),
                        "-l", str(lib)], check=True)
        libs.append(lib)
    subprocess.run([args.zig, "lld-link", "/dll", "/noentry", "/machine:x86", "/osversion:4.0",
                    "/subsystem:windows,4.0", "/timestamp:0", "/nodefaultlib", "/safeseh:no",
                    "/map:" + str(BUILD / "renderer.map"), "/opt:ref", "/opt:icf", "/out:" + str(BUILD / "renderer.pe"),
                    "/def:" + str(ROOT / "src/renderer.def"), *objects, icon, *libs], check=True)


if __name__ == "__main__":
    main()
