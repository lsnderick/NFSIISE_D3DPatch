"""Generate a separate Direct3D executable from the supported retail NFS2SEA.EXE."""
import argparse
from hashlib import sha256
from pathlib import Path

SOURCE_SHA256 = "1155f0a49058509184584667ee7389803cacec024d00fce8be972b619c8574b0"
LOAD_NAMES = (0xc6ac8, 0xc70e8, 0xcc060)


def convert(data):
    if sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("Expected the US NFS2SEA.EXE from the original release or rerelease.")
    result = bytearray(data)
    for offset in LOAD_NAMES:
        old = b"glide2x.dll\x00"
        if result[offset:offset+len(old)] != old:
            raise ValueError("Unexpected renderer loader string.")
        result[offset:offset+len(old)] = b"NFS2D3D.DLL\x00"
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error("Choose a separate output file, such as NFS2D3D.EXE.")
    try:
        data = convert(args.source.read_bytes())
        with args.output.open("xb") as f:
            f.write(data)
    except (OSError, ValueError) as err:
        parser.exit(1, str(err) + "\n")


if __name__ == "__main__":
    main()
