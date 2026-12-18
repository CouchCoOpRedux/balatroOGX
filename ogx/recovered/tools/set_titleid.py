#!/usr/bin/env python3
"""Set the title ID in an XBE's certificate.

nxdk's cxbe always writes 0xFFFF0002, which every nxdk program shares.
Homebrew XBEs aren't signed, so the certificate can be changed in place.

    tools/set_titleid.py bin/default.xbe 0x494E0001     # "IN" 0001
"""
import struct
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    path, tid = sys.argv[1], int(sys.argv[2], 0)
    with open(path, "r+b") as f:
        data = bytearray(f.read())
        if data[:4] != b"XBEH":
            sys.exit(path + ": not an XBE")
        base = struct.unpack_from("<I", data, 0x104)[0]
        cert = struct.unpack_from("<I", data, 0x118)[0] - base
        struct.pack_into("<I", data, cert + 8, tid)
        f.seek(0)
        f.write(data)
    print("[ TITLEID  ] %s: %08X" % (path, tid))


if __name__ == "__main__":
    main()
