"""Writes a WinZip AES-256 zip with ZIP64 records everywhere (as archives over 4 GB have), password "test".
    make_aes_zip64.py OUT.zip
Python has no AES, so the openssl command encrypts the counter blocks.
"""
import hashlib
import hmac
import struct
import subprocess
import sys
import zlib

FF = 0xFFFFFFFF


def ctr(key, data):
    blocks = b"".join((i + 1).to_bytes(16, "little") for i in range((len(data) + 15) // 16))
    ks = subprocess.run(["openssl", "enc", "-aes-256-ecb", "-nopad", "-K", key.hex()], input=blocks,
                        capture_output=True, check=True).stdout
    return bytes(a ^ b for a, b in zip(data, ks))


def entry(name, plain, method, salt):
    raw = plain
    if method == 8:
        c = zlib.compressobj(6, zlib.DEFLATED, -15)
        raw = c.compress(plain) + c.flush()
    k = hashlib.pbkdf2_hmac("sha1", b"test", salt, 1000, 66)
    enc = ctr(k[:32], raw)
    body = salt + k[64:66] + enc + hmac.new(k[32:64], enc, hashlib.sha1).digest()[:10]
    return name.encode(), body, len(plain), method


out, central = bytearray(), bytearray()
for name, body, size, method in (entry("folder/big.bin", bytes(i % 251 for i in range(70000)), 8, b"A" * 16),
                                 entry("stored – ü.txt", b"stored text\n" * 10, 0, b"B" * 16)):
    offset = len(out)
    aes = struct.pack("<HHH2sBH", 0x9901, 7, 2, b"AE", 3, method)
    local = struct.pack("<HHQQ", 1, 16, size, len(body)) + aes
    out += struct.pack("<IHHHHHIIIHH", 0x04034B50, 51, 0x801, 99, 0, 0, 0, FF, FF, len(name), len(local))
    out += name + local + body
    extra = struct.pack("<HHQQQ", 1, 24, size, len(body), offset) + aes
    central += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 51, 51, 0x801, 99, 0, 0, 0, FF, FF, len(name), len(extra), 0,
                           0, 0, 0, FF) + name + extra
cd_offset = len(out)
out += central
end64 = len(out)
out += struct.pack("<IQHHIIQQQQ", 0x06064B50, 44, 51, 51, 0, 0, 2, 2, len(central), cd_offset)
out += struct.pack("<IIQI", 0x07064B50, 0, end64, 1)
out += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, 0xFFFF, 0xFFFF, FF, FF, 0)
open(sys.argv[1], "wb").write(out)
