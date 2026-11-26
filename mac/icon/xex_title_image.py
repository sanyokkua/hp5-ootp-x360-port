#!/usr/bin/env python3
"""The title image of an Xbox 360 game from its default.xex, as a PNG (made on the player's Mac at install time; the
port's repository and downloads hold no game art).

    /usr/bin/python3 -I mac/icon/xex_title_image.py <default.xex> <out.png>

The XEX2 file's resource list (optional header 0x000002FF) names the game's XDBF ("SPA") resource by its title ID; the
image is AES-128-CBC encrypted with the retail key's session key (macOS's /usr/bin/openssl decrypts it) and stored with
"basic" compression (runs of data, then zeros). The XDBF's image 0x8000 in namespace 2 is the title image the console
shows (a 64x64 PNG). Exit 1 when there is none: the app then has the system's default icon. Formats as Xenia's
xex2_info.h and xdbf_utils.h document them; the retail key is in XenonRecomp's XenonUtils/xex.h (MIT).
"""
import struct
import subprocess
import sys

RETAIL_KEY = bytes.fromhex('20b185a59d28fdc340583fbb0896bf91')


def aes(mode, key, data):
    return subprocess.run(['/usr/bin/openssl', 'enc', '-d', '-' + mode, '-K', key.hex(), '-iv', '0' * 32, '-nopad'],
                          input=data, capture_output=True, check=True).stdout


def header(x, key):
    count = struct.unpack_from('>I', x, 0x14)[0]
    for i in range(count):
        k, v = struct.unpack_from('>II', x, 0x18 + 8 * i)
        if k == key:
            return v
    return None


def image(x):
    if x[:4] != b'XEX2':
        raise ValueError('not an XEX2 file')
    pe_offset, sec = struct.unpack_from('>I', x, 8)[0], struct.unpack_from('>I', x, 0x10)[0]
    load = struct.unpack_from('>I', x, sec + 0x110)[0]
    ff = header(x, 0x000003FF)
    info_size, encryption, compression = struct.unpack_from('>IHH', x, ff)
    data = x[pe_offset:]
    if encryption == 1:
        session = aes('aes-128-ecb', RETAIL_KEY, x[sec + 0x150:sec + 0x160])
        data = aes('aes-128-cbc', session, data[:len(data) // 16 * 16])
    if compression == 1:                       # basic: (data size, zero size) blocks
        out, at = bytearray(), 0
        for o in range(ff + 8, ff + info_size, 8):
            n, zeros = struct.unpack_from('>II', x, o)
            out += data[at:at + n] + bytes(zeros)
            at += n
        data = bytes(out)
    elif compression != 0:
        raise ValueError('compression type %d not handled' % compression)
    return load, data


def title_image(x):
    load, img = image(x)
    res = header(x, 0x000002FF)
    if res is None:
        return None
    size = struct.unpack_from('>I', x, res)[0]
    for o in range(res + 4, res + size, 16):
        name, addr, length = x[o:o + 8], *struct.unpack_from('>II', x, o + 8)
        xdbf = img[addr - load:addr - load + length]
        if xdbf[:4] != b'XDBF':
            continue
        _, table_len, entries, free_len, _ = struct.unpack_from('>IIIII', xdbf, 4)
        base = 0x18 + table_len * 18 + free_len * 8
        for e in range(entries):
            ns, ident, off, n = struct.unpack_from('>HQII', xdbf, 0x18 + 18 * e)
            if ns == 2 and ident == 0x8000:
                png = xdbf[base + off:base + off + n]
                if png[:8] == b'\x89PNG\r\n\x1a\n':
                    return png
    return None


if __name__ == '__main__':
    png = title_image(open(sys.argv[1], 'rb').read())
    if not png:
        print('xex_title_image: no title image in', sys.argv[1], file=sys.stderr)
        sys.exit(1)
    open(sys.argv[2], 'wb').write(png)
    print('xex_title_image: %d bytes' % len(png))
