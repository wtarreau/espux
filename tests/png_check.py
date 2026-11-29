# SPDX-License-Identifier: MIT
# checks the PNG written by lib_test: chunks, CRCs, and the pixels
import sys, struct, zlib
d = open(sys.argv[1], 'rb').read()
assert d[:8] == b'\x89PNG\r\n\x1a\n'
p, idat, chunks = 8, b'', []
while p < len(d):
    n, = struct.unpack('>I', d[p:p+4]); t = d[p+4:p+8]; body = d[p+8:p+8+n]
    assert struct.unpack('>I', d[p+8+n:p+12+n])[0] == zlib.crc32(t + body), t
    chunks.append(t)
    if t == b'IDAT': idat += body
    if t == b'IHDR': w, h = struct.unpack('>II', body[:8])
    p += 12 + n
assert chunks == [b'IHDR', b'PLTE', b'IDAT', b'IEND'], chunks
raw = zlib.decompress(idat)
rows = [list(raw[i*(w+1)+1:(i+1)*(w+1)]) for i in range(h)]
assert (w, h, rows) == (3, 2, [[0, 1, 2], [1, 2, 0]]), (w, h, rows)
print("png OK")
