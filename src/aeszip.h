// AES-encrypted zip archives (aeszip.c). Hands over names and bytes like the RAR reader does.
#ifndef DEBRID_AESZIP_H
#define DEBRID_AESZIP_H
#include "rar.h"

int aeszip_is(const char *path); // 1 if the zip has AES-encrypted entries
// Returns a RARR_ value; password may be NULL.
int aeszip_read(const char *path, const char *password, const rar_sink *sink, char *err, size_t errlen);

#endif
