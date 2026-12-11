#include "rar.h"

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <climits>

#define _UNIX
#include "../third_party/unrar/dll.hpp"

extern "C" int sanitize_relpath(const char *in, char *out, size_t len);

namespace {

// UnRAR speaks wchar_t (32 bits here), the app UTF-8. Done by hand: the console's C library may have no UTF-8
// locale to convert with.
void to_wide(const char *in, wchar_t *out, size_t cap) {
    size_t n = 0;
    const unsigned char *p = reinterpret_cast<const unsigned char *>(in);
    while (*p && n + 1 < cap) {
        unsigned c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3f >> more;
        for (; more && (*p & 0xc0) == 0x80; --more) c = (c << 6) | (*p++ & 0x3f);
        out[n++] = static_cast<wchar_t>(c);
    }
    out[n] = 0;
}

void to_utf8(const wchar_t *in, char *out, size_t cap) {
    size_t n = 0;
    for (; *in && n + 4 < cap; ++in) {
        unsigned c = static_cast<unsigned>(*in);
        if (c < 0x80) out[n++] = static_cast<char>(c);
        else if (c < 0x800) {
            out[n++] = static_cast<char>(0xc0 | (c >> 6));
            out[n++] = static_cast<char>(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            out[n++] = static_cast<char>(0xe0 | (c >> 12));
            out[n++] = static_cast<char>(0x80 | ((c >> 6) & 0x3f));
            out[n++] = static_cast<char>(0x80 | (c & 0x3f));
        } else {
            out[n++] = static_cast<char>(0xf0 | ((c >> 18) & 7));
            out[n++] = static_cast<char>(0x80 | ((c >> 12) & 0x3f));
            out[n++] = static_cast<char>(0x80 | ((c >> 6) & 0x3f));
            out[n++] = static_cast<char>(0x80 | (c & 0x3f));
        }
    }
    out[n] = 0;
}

struct session {
    const char *password;
    const rar_sink *sink;
    bool want_password, missing_volume, stopped;
};

int CALLBACK on_event(UINT msg, LPARAM user, LPARAM p1, LPARAM p2) {
    session *s = reinterpret_cast<session *>(user);
    switch (msg) {
    case UCM_PROCESSDATA:
        if (s->sink->data(s->sink->ctx, reinterpret_cast<const void *>(p1), static_cast<size_t>(p2)) == 0) return 1;
        s->stopped = true;
        return -1;
    case UCM_NEEDPASSWORDW:
        if (!s->password || !*s->password) {
            s->want_password = true;
            return -1;
        }
        to_wide(s->password, reinterpret_cast<wchar_t *>(p1), static_cast<size_t>(p2));
        return 1;
    case UCM_CHANGEVOLUMEW:
        if (p2 == RAR_VOL_ASK) { // the next volume is not there
            s->missing_volume = true;
            return -1;
        }
        return 1;
    default:
        return 0; // 0 lets UnRAR go on to the wide-character form of the same question
    }
}

int explain(const session &s, int code, bool encrypted, char *err, size_t errlen) {
    if (s.stopped) return RARR_STOPPED;
    // An old-style archive has no password check: a wrong password shows up as bad data.
    if (s.want_password || code == ERAR_MISSING_PASSWORD || code == ERAR_BAD_PASSWORD ||
        (encrypted && code == ERAR_BAD_DATA)) {
        std::snprintf(err, errlen, s.password && *s.password ? "wrong password" : "the archive needs a password");
        return RARR_PASSWORD;
    }
    if (s.missing_volume) {
        std::snprintf(err, errlen, "a part of the archive is missing");
        return RARR_MISSING;
    }
    const char *why = "the archive cannot be read";
    if (code == ERAR_BAD_DATA) why = "the archive is damaged or incomplete";
    else if (code == ERAR_BAD_ARCHIVE || code == ERAR_UNKNOWN_FORMAT) why = "not a readable RAR archive";
    else if (code == ERAR_EOPEN) why = "a part of the archive cannot be opened";
    else if (code == ERAR_NO_MEMORY || code == ERAR_LARGE_DICT) why = "the archive needs more memory than there is";
    std::snprintf(err, errlen, "%s (UnRAR %d)", why, code);
    return RARR_FAILED;
}

} // namespace

extern "C" long long rar_unpacked_size(const char *first, const char *password) {
    session s = {password, nullptr, false, false, false};
    static thread_local wchar_t name_w[2048];
    to_wide(first, name_w, sizeof name_w / sizeof *name_w);
    RAROpenArchiveDataEx open = {};
    open.ArcNameW = name_w;
    open.OpenMode = RAR_OM_LIST;
    open.Callback = on_event;
    open.UserData = reinterpret_cast<LPARAM>(&s);
    HANDLE h = RAROpenArchiveEx(&open);
    if (!h || open.OpenResult) {
        if (h) RARCloseArchive(h);
        return -1;
    }
    long long total = 0;
    static thread_local RARHeaderDataEx hd;
    std::memset(&hd, 0, sizeof hd);
    int code;
    while ((code = RARReadHeaderEx(h, &hd)) == 0) {
        char name[4096], clean[1024];
        to_utf8(hd.FileNameW, name, sizeof name);
        unsigned long long size = (static_cast<unsigned long long>(hd.UnpSizeHigh) << 32) | hd.UnpSize;
        if (!(hd.Flags & RHDF_DIRECTORY) && !hd.RedirType &&
            !sanitize_relpath(name, clean, sizeof clean) && clean[0]) {
            if (size > static_cast<unsigned long long>(LLONG_MAX - total)) { code = -1; break; }
            total += static_cast<long long>(size);
        }
        code = RARProcessFileW(h, RAR_SKIP, nullptr, nullptr);
        if (code) break;
        std::memset(&hd, 0, sizeof hd);
    }
    RARCloseArchive(h);
    return code == ERAR_END_ARCHIVE && !s.missing_volume ? total : -1;
}

extern "C" int rar_read(const char *first, const char *password, const rar_sink *sink, char *err, size_t errlen) {
    session s = {password, sink, false, false, false};
    static thread_local wchar_t name_w[2048];
    to_wide(first, name_w, sizeof name_w / sizeof *name_w);
    RAROpenArchiveDataEx open = {};
    open.ArcNameW = name_w;
    open.OpenMode = RAR_OM_EXTRACT;
    open.Callback = on_event;
    open.UserData = reinterpret_cast<LPARAM>(&s);
    HANDLE h = RAROpenArchiveEx(&open);
    bool locked_headers = open.Flags & ROADF_ENCHEADERS;
    if (!h || open.OpenResult) {
        int rc = explain(s, static_cast<int>(open.OpenResult), locked_headers, err, errlen);
        if (h) RARCloseArchive(h);
        return rc;
    }
    int result = RARR_OK;
    static thread_local RARHeaderDataEx hd;
    for (;;) {
        std::memset(&hd, 0, sizeof hd);
        int code = RARReadHeaderEx(h, &hd);
        if (code == ERAR_END_ARCHIVE) {
            if (s.missing_volume) result = explain(s, code, false, err, errlen);
            break;
        }
        if (code) {
            result = explain(s, code, locked_headers, err, errlen);
            break;
        }
        char name[4096];
        to_utf8(hd.FileNameW, name, sizeof name);
        bool is_dir = hd.Flags & RHDF_DIRECTORY, encrypted = hd.Flags & RHDF_ENCRYPTED;
        long long size = (static_cast<long long>(hd.UnpSizeHigh) << 32) | hd.UnpSize;
        long long packed = (static_cast<long long>(hd.PackSizeHigh) << 32) | hd.PackSize;
        // Links in a download are not followed or made.
        int want = hd.RedirType ? 1 : sink->begin(sink->ctx, name, packed, size, is_dir);
        if (want < 0) {
            result = RARR_STOPPED;
            break;
        }
        bool send = want == 0 && !is_dir;
        // RAR_TEST unpacks and checks the entry and hands the bytes to on_event: UnRAR writes no file itself.
        code = RARProcessFileW(h, send ? RAR_TEST : RAR_SKIP, NULL, NULL);
        if (code || s.stopped || s.missing_volume || s.want_password) {
            result = explain(s, code, encrypted, err, errlen);
            break;
        }
        if (send && sink->end(sink->ctx) != 0) {
            result = RARR_STOPPED;
            break;
        }
    }
    RARCloseArchive(h);
    return result;
}
