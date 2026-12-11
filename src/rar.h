// Reading RAR archives with UnRAR (third_party/unrar), which handles every RAR version, split sets, solid
// archives and passwords. It only hands over names and bytes: the caller decides what is written where.
#ifndef DEBRID_RAR_H
#define DEBRID_RAR_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    // A new entry. packed/size: its bytes in the archive and unpacked. 0 = send its data, 1 = skip, -1 = stop.
    int (*begin)(void *ctx, const char *name, long long packed, long long size, int is_dir);
    int (*data)(void *ctx, const void *buf, size_t len); // -1 = stop
    int (*end)(void *ctx);                               // the entry's data is complete and checked; -1 = stop
} rar_sink;

enum { RARR_OK, RARR_PASSWORD, RARR_FAILED, RARR_STOPPED, RARR_MISSING }; // MISSING: a later volume is not there

// first: the set's first volume (the others are found beside it). password may be NULL.
// RARR_PASSWORD: one is needed, or this one is wrong. RARR_STOPPED: a sink call asked to stop.
int rar_read(const char *first, const char *password, const rar_sink *sink, char *err, size_t errlen);
// Sum extractable file sizes from the headers, or -1 if they cannot be read.
long long rar_unpacked_size(const char *first, const char *password);

#ifdef __cplusplus
}
#endif
#endif
