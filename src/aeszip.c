// AES-encrypted zips (WinZip's "AE-1"/"AE-2", what WinRAR and 7-Zip write when asked for AES). The console's
// libarchive was built without a crypto library and cannot open them, so they are read here with OpenSSL and zlib,
// which the app links anyway. Only zips that have such entries come here; the rest are libarchive's.
//
// Layout: the central directory at the end names every entry and where it starts (ZIP64 fields for large ones).
// An encrypted entry is salt, a 2-byte password check, the data (AES in counter mode) and a 10-byte HMAC.
#include "aeszip.h"

#include <openssl/evp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <zlib.h>

#define CHUNK (256 * 1024)
#define METHOD_AES 99

static unsigned u16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static uint32_t u32(const unsigned char *p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
static uint64_t u64(const unsigned char *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

static int read_at(int fd, void *buf, size_t len, uint64_t off) {
    for (size_t at = 0; at < len;) {
        ssize_t r = pread(fd, (char *)buf + at, len - at, (off_t)(off + at));
        if (r <= 0) return -1;
        at += (size_t)r;
    }
    return 0;
}

// Where the central directory is, and how many entries it has.
static int find_directory(int fd, uint64_t size, uint64_t *offset, uint64_t *entries) {
    size_t tail = size < 66000 ? (size_t)size : 66000;
    unsigned char *buf = malloc(tail ? tail : 1);
    int rc = -1;
    if (buf && tail >= 22 && !read_at(fd, buf, tail, size - tail)) {
        for (size_t i = tail - 22 + 1; i-- > 0;) {
            if (u32(buf + i) != 0x06054b50) continue;
            *entries = u16(buf + i + 10);
            *offset = u32(buf + i + 16);
            rc = 0;
            unsigned char loc[20], rec[56];
            uint64_t at = size - tail + i;
            if (at >= 20 && !read_at(fd, loc, 20, at - 20) && u32(loc) == 0x07064b50) { // ZIP64
                rc = -1;
                if (!read_at(fd, rec, sizeof rec, u64(loc + 8)) && u32(rec) == 0x06064b50)
                    *entries = u64(rec + 32), *offset = u64(rec + 48), rc = 0;
            }
            break;
        }
    }
    free(buf);
    return rc;
}

typedef struct {
    unsigned flags, method, strength, inner; // inner: the compression inside the encryption
    uint64_t packed, size, local;
    char name[1024];
    int is_dir, is_link;
} entry;

// Reads the central directory record at *at and moves *at past it.
static int read_entry(int fd, uint64_t *at, entry *e) {
    unsigned char h[46], *extra = NULL;
    if (read_at(fd, h, sizeof h, *at) || u32(h) != 0x02014b50) return -1;
    unsigned nlen = u16(h + 28), elen = u16(h + 30), clen = u16(h + 32);
    memset(e, 0, sizeof *e);
    e->flags = u16(h + 8), e->method = u16(h + 10);
    e->packed = u32(h + 20), e->size = u32(h + 24), e->local = u32(h + 42);
    size_t keep = nlen < sizeof e->name - 1 ? nlen : sizeof e->name - 1;
    if (read_at(fd, e->name, keep, *at + 46)) return -1;
    e->name[keep] = 0;
    e->is_dir = keep && e->name[keep - 1] == '/';
    e->is_link = ((u32(h + 38) >> 16) & 0170000) == 0120000;
    if (elen) {
        extra = malloc(elen);
        if (!extra || read_at(fd, extra, elen, *at + 46 + nlen)) {
            free(extra);
            return -1;
        }
        for (unsigned p = 0; p + 4 <= elen;) {
            unsigned id = u16(extra + p), len = u16(extra + p + 2);
            const unsigned char *d = extra + p + 4;
            if (p + 4 + len > elen) break;
            if (id == 0x0001) { // ZIP64: only the fields that did not fit are here, in this order
                unsigned q = 0;
                if (e->size == 0xffffffffu && q + 8 <= len) e->size = u64(d + q), q += 8;
                if (e->packed == 0xffffffffu && q + 8 <= len) e->packed = u64(d + q), q += 8;
                if (e->local == 0xffffffffu && q + 8 <= len) e->local = u64(d + q);
            } else if (id == 0x9901 && len >= 7) {
                e->strength = d[4];
                e->inner = u16(d + 5);
            }
            p += 4 + len;
        }
        free(extra);
    }
    *at += 46 + (uint64_t)nlen + elen + clen;
    return 0;
}

static int open_zip(const char *path, uint64_t *at, uint64_t *entries) {
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) || find_directory(fd, (uint64_t)st.st_size, at, entries))) {
        close(fd);
        return -1;
    }
    return fd;
}

int aeszip_is(const char *path) {
    uint64_t at, entries;
    int fd = open_zip(path, &at, &entries), found = 0;
    if (fd < 0) return 0;
    static __thread entry e;
    for (uint64_t i = 0; i < entries && !found && !read_entry(fd, &at, &e); i++) found = e.method == METHOD_AES;
    close(fd);
    return found;
}

// AES in counter mode as zip does it: the counter is little-endian and starts at 1.
typedef struct {
    EVP_CIPHER_CTX *aes;
    uint64_t counter;
    unsigned char stream[16];
    int used;
} ctr;

static int ctr_xor(ctr *c, unsigned char *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (c->used == 16) {
            unsigned char block[16] = {0};
            for (int b = 0; b < 8; b++) block[b] = (unsigned char)(c->counter >> (8 * b));
            int n = 0;
            if (EVP_EncryptUpdate(c->aes, c->stream, &n, block, 16) != 1 || n != 16) return -1;
            c->counter++;
            c->used = 0;
        }
        p[i] ^= c->stream[c->used++];
    }
    return 0;
}

static int say(int rc, char *err, size_t errlen, const char *why) {
    snprintf(err, errlen, "%s", why);
    return rc;
}

static int read_one(int fd, const entry *e, const char *password, const rar_sink *sink, char *err, size_t errlen) {
    unsigned char h[30], salt[16], check[2], keys[66], mac[64], want[10];
    if (e->method != METHOD_AES) // a zip with AES entries and others: not something archivers write
        return say(RARR_FAILED, err, errlen, "this zip mixes kinds of encryption");
    if (e->strength < 1 || e->strength > 3 || (e->inner != 0 && e->inner != 8))
        return say(RARR_FAILED, err, errlen, "this zip uses a compression or key size that is not supported");
    if (!password || !*password) return say(RARR_PASSWORD, err, errlen, "the archive needs a password");
    size_t key = 8 + 8 * (size_t)e->strength, slen = key / 2;
    if (read_at(fd, h, sizeof h, e->local) || u32(h) != 0x04034b50 || e->packed < slen + 2 + 10)
        return say(RARR_FAILED, err, errlen, "the archive is damaged or incomplete");
    uint64_t data = e->local + 30 + u16(h + 26) + u16(h + 28), left = e->packed - slen - 2 - 10;
    if (read_at(fd, salt, slen, data) || read_at(fd, check, 2, data + slen) ||
        read_at(fd, want, 10, data + slen + 2 + left))
        return say(RARR_FAILED, err, errlen, "the archive is damaged or incomplete");
    if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, (int)slen, 1000, EVP_sha1(), (int)(2 * key + 2), keys) != 1)
        return say(RARR_FAILED, err, errlen, "the key could not be made");
    if (memcmp(keys + 2 * key, check, 2)) return say(RARR_PASSWORD, err, errlen, "wrong password");

    ctr c = {EVP_CIPHER_CTX_new(), 1, {0}, 16};
    EVP_PKEY *mk = EVP_PKEY_new_raw_private_key(EVP_PKEY_HMAC, NULL, keys + key, key);
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    const EVP_CIPHER *cipher = e->strength == 1 ? EVP_aes_128_ecb() : e->strength == 2 ? EVP_aes_192_ecb() : EVP_aes_256_ecb();
    unsigned char *in = malloc(CHUNK), *out = malloc(CHUNK);
    z_stream z;
    memset(&z, 0, sizeof z);
    int rc = RARR_OK, inflating = 0, ended = e->inner == 0;
    if (!c.aes || !mk || !md || !in || !out || EVP_EncryptInit_ex(c.aes, cipher, NULL, keys, NULL) != 1 ||
        EVP_CIPHER_CTX_set_padding(c.aes, 0) != 1 || EVP_DigestSignInit(md, NULL, EVP_sha1(), NULL, mk) != 1)
        rc = say(RARR_FAILED, err, errlen, "decryption could not be set up");
    if (rc == RARR_OK && e->inner == 8) {
        inflating = inflateInit2(&z, -15) == Z_OK;
        if (!inflating) rc = say(RARR_FAILED, err, errlen, "out of memory");
    }
    uint64_t pos = data + slen + 2;
    while (rc == RARR_OK && left) {
        size_t n = left < CHUNK ? (size_t)left : CHUNK;
        if (read_at(fd, in, n, pos) || EVP_DigestSignUpdate(md, in, n) != 1 || ctr_xor(&c, in, n)) {
            rc = say(RARR_FAILED, err, errlen, "the archive is damaged or incomplete");
            break;
        }
        pos += n, left -= n;
        if (!inflating) {
            if (sink->data(sink->ctx, in, n)) rc = RARR_STOPPED;
            continue;
        }
        z.next_in = in, z.avail_in = (uInt)n;
        while (rc == RARR_OK && z.avail_in && !ended) {
            z.next_out = out, z.avail_out = CHUNK;
            int r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && r != Z_STREAM_END) rc = say(RARR_FAILED, err, errlen, "the archive is damaged");
            else if (CHUNK - z.avail_out && sink->data(sink->ctx, out, CHUNK - z.avail_out)) rc = RARR_STOPPED;
            ended = r == Z_STREAM_END;
        }
        // output still held back by zlib once the input is used up
        while (rc == RARR_OK && !ended && !z.avail_out) {
            z.next_out = out, z.avail_out = CHUNK;
            int r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) rc = say(RARR_FAILED, err, errlen, "the archive is damaged");
            else if (CHUNK - z.avail_out && sink->data(sink->ctx, out, CHUNK - z.avail_out)) rc = RARR_STOPPED;
            ended = r == Z_STREAM_END;
        }
    }
    if (rc == RARR_OK) {
        size_t len = sizeof mac;
        if (!ended || EVP_DigestSignFinal(md, mac, &len) != 1 || len < 10)
            rc = say(RARR_FAILED, err, errlen, "the archive is damaged or incomplete");
        else if (memcmp(mac, want, 10)) // the 2-byte check let a wrong password through, or the data changed
            rc = say(RARR_PASSWORD, err, errlen, "wrong password, or the archive is damaged");
    }
    if (inflating) inflateEnd(&z);
    EVP_CIPHER_CTX_free(c.aes);
    EVP_PKEY_free(mk);
    EVP_MD_CTX_free(md);
    OPENSSL_cleanse(keys, sizeof keys);
    free(in);
    free(out);
    return rc;
}

int aeszip_read(const char *path, const char *password, const rar_sink *sink, char *err, size_t errlen) {
    uint64_t at, entries;
    int fd = open_zip(path, &at, &entries), rc = RARR_OK;
    if (fd < 0) return say(RARR_FAILED, err, errlen, "not a readable archive");
    static __thread entry e;
    for (uint64_t i = 0; i < entries && rc == RARR_OK; i++) {
        if (read_entry(fd, &at, &e)) {
            rc = say(RARR_FAILED, err, errlen, "the archive is damaged or incomplete");
            break;
        }
        if (e.is_link) continue;
        int want = sink->begin(sink->ctx, e.name, (long long)e.packed, (long long)e.size, e.is_dir);
        if (want < 0) rc = RARR_STOPPED;
        if (want != 0 || e.is_dir) continue;
        rc = read_one(fd, &e, password, sink, err, errlen);
        if (rc == RARR_OK && sink->end(sink->ctx)) rc = RARR_STOPPED;
    }
    close(fd);
    return rc;
}
