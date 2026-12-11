// Unpacking downloaded zip and rar files, so what lands on the console can be used on it. Reading the formats is
// UnRAR's job (rar, in rar.cpp), libarchive's (zip; the PS5 payload SDK ships it) and aeszip.c's (AES zips); this
// file decides what belongs together, where it goes and what is removed afterwards.
//
// A set is unpacked into a temporary folder beside it, archives found inside are unpacked too (up to NEST_MAX
// levels), and only then is everything moved next to the download. Archives are removed only after that worked.
#include "app.h"
#include "aeszip.h"
#include "rar.h"

#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define NEST_MAX 4        // the downloaded archive and up to three levels inside it
#define MAX_VOLUMES 1000
#define MAX_ENTRIES 200000
#define PATH_LEN 2048

// ---------- which files form a set ----------

// The volume's place in its set, or -1 if the name is not a zip or rar. key gets what its set shares.
static int volume_order(const char *name, char *key, size_t len) {
    size_t n = strlen(name);
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return -1;
    size_t base = (size_t)(dot - name);
    int order = -1;
    const char *type = "rar";
    if (!strcasecmp(dot, ".zip")) type = "zip", order = 0;
    else if (!strcasecmp(dot, ".rar")) {
        order = 0;
        // name.part3.rar: the new way of numbering volumes
        size_t i = base;
        while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
        if (i < base && i >= 5 && !strncasecmp(name + i - 5, ".part", 5)) {
            order = atoi(name + i);
            base = i - 5;
            type = "part";
        }
    } else if (n - base == 4 && (dot[1] == 'r' || dot[1] == 'R' || dot[1] == 's' || dot[1] == 'S') &&
               dot[2] >= '0' && dot[2] <= '9' && dot[3] >= '0' && dot[3] <= '9') {
        // name.rar, name.r00, name.r01, ... name.s00: the old way
        order = (dot[1] == 's' || dot[1] == 'S' ? 100 : 0) + atoi(dot + 2) + 1;
    }
    if (order < 0) return -1;
    if (key) {
        snprintf(key, len, "%s:%.*s", type, (int)base, name);
        for (char *p = key; *p; p++)
            if (*p >= 'A' && *p <= 'Z') *p += 'a' - 'A';
    }
    return order;
}

int arc_kind(const char *name, char *key, size_t len) { return volume_order(name, key, len) >= 0; }

typedef struct {
    char *path;
    int order;
} volume;

typedef struct {
    volume v[MAX_VOLUMES];
    int n;
} volumes;

static void free_volumes(volumes *s) {
    for (int i = 0; i < s->n; i++) free(s->v[i].path);
    s->n = 0;
}

static int by_order(const void *a, const void *b) { return ((const volume *)a)->order - ((const volume *)b)->order; }

// The volumes of set key in dir, in order. 0 = a complete run; else err says which is missing.
static int find_set(const char *dir, const char *key, volumes *out, char *err, size_t errlen) {
    out->n = 0;
    DIR *d = opendir(dir);
    if (!d) {
        snprintf(err, errlen, "cannot open %s: %s", dir, strerror(errno));
        return -1;
    }
    struct dirent *e;
    while ((e = readdir(d)) && out->n < MAX_VOLUMES) {
        char k[600], path[PATH_LEN];
        int order = volume_order(e->d_name, k, sizeof k);
        if (order < 0 || strcmp(k, key)) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        out->v[out->n].path = strdup(path);
        out->v[out->n++].order = order;
    }
    closedir(d);
    qsort(out->v, (size_t)out->n, sizeof *out->v, by_order);
    int part = !strncmp(key, "part:", 5), first = part ? 1 : 0;
    for (int i = 0; i < out->n; i++) {
        if (out->v[i].order == first + i) continue;
        snprintf(err, errlen, "part %d of the archive is missing", i + 1);
        return -1;
    }
    if (!out->n) {
        snprintf(err, errlen, "the archive is not there any more");
        return -1;
    }
    return 0;
}

// ---------- small file helpers ----------

static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char sub[PATH_LEN];
            snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
            remove_tree(sub);
        }
        if (d) closedir(d);
        rmdir(path);
    } else unlink(path);
}

// path, or "name (2).ext" and so on if something is there already: unpacking never overwrites.
static void free_name(char *path, size_t len) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    char stem[PATH_LEN], ext[256] = "";
    snprintf(stem, sizeof stem, "%s", path);
    char *slash = strrchr(stem, '/'), *dot = strrchr(stem, '.');
    if (dot && (!slash || dot > slash + 1)) {
        snprintf(ext, sizeof ext, "%s", dot);
        *dot = 0;
    }
    for (int i = 2; i < 1000; i++) {
        snprintf(path, len, "%s (%d)%s", stem, i, ext);
        if (lstat(path, &st) != 0) return;
    }
}

// Moves everything in from into to. A file whose name is taken in to goes into fallback instead (a nested
// archive's own subfolder), and only then gets a numbered name.
static int merge_into(const char *from, const char *to, const char *fallback) {
    DIR *d = opendir(from);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char src[PATH_LEN], dst[PATH_LEN], alt[PATH_LEN] = "";
        snprintf(src, sizeof src, "%s/%s", from, e->d_name);
        snprintf(dst, sizeof dst, "%s/%s", to, e->d_name);
        if (fallback) snprintf(alt, sizeof alt, "%s/%s", fallback, e->d_name);
        struct stat s, t;
        if (lstat(src, &s) != 0) continue;
        int taken = lstat(dst, &t) == 0;
        if (taken && S_ISDIR(s.st_mode) && S_ISDIR(t.st_mode)) {
            rc = merge_into(src, dst, fallback ? alt : NULL);
            rmdir(src);
            continue;
        }
        if (taken && fallback && strcmp(fallback, to)) {
            mkdir_p(fallback);
            snprintf(dst, sizeof dst, "%s", alt);
        }
        free_name(dst, sizeof dst);
        if (rename(src, dst) != 0) rc = -1;
    }
    closedir(d);
    return rc;
}

// ---------- one set ----------

typedef struct {
    const arc_cb *cb;
    long long done, total;
} progress;

static int out_of_space(int e) { return e == ENOSPC || e == EDQUOT; }

// ---------- writing, on its own thread ----------
// Unpacking and writing each take about as long as the other on the console. Done in turn, one waits for the
// other; with the writes on a thread of their own they overlap.

#define BUFFERS 8
#define BUFFER_SIZE (4 * 1024 * 1024)

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_t thread;
    char *data[BUFFERS];
    struct {
        int fd;
        long long off;
        size_t len;
    } job[BUFFERS];
    int head, count, quit, error; // count: filled buffers, from head; error: errno of the first failed write
    size_t filling;               // bytes in the buffer after the filled ones
    int fill_fd;
    long long fill_off;
} disk;

static void *disk_thread(void *arg) {
    disk *d = arg;
    pthread_mutex_lock(&d->lock);
    for (;;) {
        while (!d->count && !d->quit) pthread_cond_wait(&d->changed, &d->lock);
        if (!d->count) break;
        int i = d->head, fd = d->job[i].fd, error = d->error;
        long long off = d->job[i].off;
        size_t len = d->job[i].len;
        pthread_mutex_unlock(&d->lock);
#ifndef __PROSPERO__
        const char *slow = getenv("DEBRID_TEST_WRITE_MBPS"); // benchmarks: a disk of this speed
        if (slow) usleep((useconds_t)((double)len / atof(slow)));
#endif
        for (size_t at = 0; !error && at < len;) { // after a failure the rest is only taken off the queue
            ssize_t n = pwrite(fd, d->data[i] + at, len - at, (off_t)(off + (long long)at));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) error = n < 0 ? errno : EIO;
            else at += (size_t)n;
        }
        pthread_mutex_lock(&d->lock);
        if (error && !d->error) d->error = error;
        d->head = (d->head + 1) % BUFFERS;
        d->count--;
        pthread_cond_broadcast(&d->changed);
    }
    pthread_mutex_unlock(&d->lock);
    return NULL;
}

static disk *disk_open(void) {
    disk *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    pthread_mutex_init(&d->lock, NULL);
    pthread_cond_init(&d->changed, NULL);
    for (int i = 0; i < BUFFERS; i++)
        if (!(d->data[i] = malloc(BUFFER_SIZE))) goto fail;
    if (pthread_create(&d->thread, NULL, disk_thread, d)) goto fail;
    return d;
fail:
    for (int i = 0; i < BUFFERS; i++) free(d->data[i]);
    free(d);
    return NULL;
}

// Hands the buffer being filled to the thread.
static void disk_submit(disk *d) {
    if (!d->filling) return;
    pthread_mutex_lock(&d->lock);
    int i = (d->head + d->count) % BUFFERS;
    d->job[i].fd = d->fill_fd, d->job[i].off = d->fill_off, d->job[i].len = d->filling;
    d->count++;
    d->filling = 0;
    pthread_cond_broadcast(&d->changed);
    pthread_mutex_unlock(&d->lock);
}

// Queues len bytes for offset off of fd. 0, or the errno of a write that failed.
static int disk_write(disk *d, int fd, const char *buf, size_t len, long long off) {
    while (len) {
        if (d->filling && (fd != d->fill_fd || off != d->fill_off + (long long)d->filling)) disk_submit(d);
        pthread_mutex_lock(&d->lock);
        while (d->count == BUFFERS) pthread_cond_wait(&d->changed, &d->lock);
        int i = (d->head + d->count) % BUFFERS, error = d->error;
        pthread_mutex_unlock(&d->lock);
        if (error) return error;
        if (!d->filling) d->fill_fd = fd, d->fill_off = off;
        size_t n = BUFFER_SIZE - d->filling < len ? BUFFER_SIZE - d->filling : len;
        memcpy(d->data[i] + d->filling, buf, n);
        d->filling += n, buf += n, off += (long long)n, len -= n;
        if (d->filling == BUFFER_SIZE) disk_submit(d);
    }
    return 0;
}

// Everything queued is on its way to the disk (a file is closed or resized only after this). 0 or an errno.
static int disk_drain(disk *d) {
    disk_submit(d);
    pthread_mutex_lock(&d->lock);
    while (d->count) pthread_cond_wait(&d->changed, &d->lock);
    int error = d->error;
    pthread_mutex_unlock(&d->lock);
    return error;
}

static void disk_close(disk *d) {
    disk_drain(d);
    pthread_mutex_lock(&d->lock);
    d->quit = 1;
    pthread_cond_broadcast(&d->changed);
    pthread_mutex_unlock(&d->lock);
    pthread_join(d->thread, NULL);
    for (int i = 0; i < BUFFERS; i++) free(d->data[i]);
    pthread_mutex_destroy(&d->lock);
    pthread_cond_destroy(&d->changed);
    free(d);
}

// Where an archive's entries are written. Both formats go through here, so the rules are the same: nothing leaves
// the folder, no links, nothing is overwritten.
typedef struct {
    const char *out;
    progress *pg;
    int fd, files, entries, rc, rar_progress;
    char rel[1024];
    long long written, size, packed, base; // base: packed bytes of the entries before this one
    disk *disk;
    char *err;
    size_t errlen;
} writer_to;

static int fail(writer_to *w, int rc, const char *what, const char *why) {
    w->rc = rc;
    snprintf(w->err, w->errlen, "%s%s%s", what, what[0] ? ": " : "", why);
    return -1;
}

// 0 = send the data, 1 = skip this entry, -1 = give up (w->rc says why).
static int entry_begin(void *ctx, const char *name, long long packed, long long size, int is_dir) {
    writer_to *w = ctx;
    if (++w->entries > MAX_ENTRIES) return fail(w, ARC_FAILED, "", "too many files in the archive");
    char full[PATH_LEN];
    if (!name || sanitize_relpath(name, w->rel, sizeof w->rel) || !w->rel[0]) return 1; // ".." parts are dropped
    snprintf(full, sizeof full, "%s/%s", w->out, w->rel);
    if (is_dir) {
        mkdir_p(full);
        return 1;
    }
    char *slash = strrchr(full, '/');
    *slash = 0;
    int dir_rc = mkdir_p(full);
    *slash = '/';
    free_name(full, sizeof full);
    w->fd = dir_rc ? -1 : open(full, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (w->fd < 0) return fail(w, out_of_space(errno) ? ARC_NOSPACE : ARC_FAILED, w->rel, strerror(errno));
    w->written = 0, w->size = size, w->packed = packed > 0 ? packed : 0;
    return 0;
}

static int write_failed(writer_to *w, int e) {
    return fail(w, out_of_space(e) ? ARC_NOSPACE : ARC_FAILED, w->rel, strerror(e));
}

static int entry_write(writer_to *w, const void *buf, size_t len, long long off) {
    int e = disk_write(w->disk, w->fd, buf, len, off);
    if (e) return write_failed(w, e);
    if (off + (long long)len > w->written) w->written = off + (long long)len;
    const arc_cb *cb = w->pg->cb;
    if (cb && cb->stop && cb->stop(cb->ctx)) return fail(w, ARC_STOPPED, "", "stopped");
    return 0;
}

static void report(writer_to *w, long long done) {
    w->pg->done = w->pg->total > 0 && done > w->pg->total ? w->pg->total : done;
    const arc_cb *cb = w->pg->cb;
    if (cb && cb->progress) cb->progress(cb->ctx, w->pg->done, w->pg->total);
}

static int seq_data(void *ctx, const void *buf, size_t len) {
    writer_to *w = ctx;
    if (entry_write(w, buf, len, w->written)) return -1;
    if (w->rar_progress) report(w, w->base + w->written);
    else {
        double part = w->size > 0 ? (double)w->written / (double)w->size : 0;
        report(w, w->base + (long long)(part * (double)w->packed));
    }
    return 0;
}

static int entry_end(void *ctx) {
    writer_to *w = ctx;
    int e = disk_drain(w->disk), fd = w->fd;
    if (e) return write_failed(w, e); // unpack_set closes the file
    w->fd = -1;
    if (close(fd) != 0) return fail(w, out_of_space(errno) ? ARC_NOSPACE : ARC_FAILED, w->rel, strerror(errno));
    w->base += w->rar_progress ? w->written : w->packed;
    w->files++;
    return 0;
}

// RAR and AES zips hand their entries over the same way.
static void read_sequential(const volumes *set, int rar, const char *password, writer_to *w) {
    rar_sink sink = {w, entry_begin, seq_data, entry_end};
    char why[300] = "";
    int rc = rar ? rar_read(set->v[0].path, password, &sink, why, sizeof why)
                 : aeszip_read(set->v[0].path, password, &sink, why, sizeof why);
    if (rc == RARR_PASSWORD) fail(w, ARC_PASSWORD, "", why);
    else if (rc == RARR_FAILED) fail(w, ARC_FAILED, "", why);
    else if (rc == RARR_MISSING) fail(w, ARC_MISSING, "", why);
}

// libarchive's words for what went wrong with a zip, turned into ours.
static void zip_error(writer_to *w, struct archive *a, const char *what, const char *password) {
    const char *why = archive_error_string(a) ? archive_error_string(a) : "damaged archive";
    if (strstr(why, "assphrase")) // "Passphrase required", "Incorrect passphrase"
        fail(w, ARC_PASSWORD, "", password && *password ? "wrong password" : "the archive needs a password");
    else fail(w, ARC_FAILED, what, why);
}

static void read_zip(const volumes *set, const char *password, writer_to *w) {
    struct archive *a = archive_read_new();
    if (!a) {
        fail(w, ARC_FAILED, "", "out of memory");
        return;
    }
    archive_read_support_format_zip(a);
    if (password && *password) archive_read_add_passphrase(a, password);
    if (archive_read_open_filename(a, set->v[0].path, 256 * 1024) != ARCHIVE_OK)
        fail(w, ARC_FAILED, "not a readable archive", archive_error_string(a));
    while (w->rc == ARC_OK) {
        struct archive_entry *e;
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) { // a warning is only a name that could not be converted
            zip_error(w, a, "", password);
            break;
        }
        if (archive_entry_is_encrypted(e) && (!password || !*password)) {
            fail(w, ARC_PASSWORD, "", "the archive needs a password");
            break;
        }
        const char *name = archive_entry_pathname_utf8(e);
        if (!name) name = archive_entry_pathname(e);
        mode_t type = archive_entry_filetype(e);
        if ((type != AE_IFREG && type != AE_IFDIR) || archive_entry_hardlink(e) || archive_entry_symlink(e))
            continue; // links and device files are not wanted from a download
        if (entry_begin(w, name, 0, 0, type == AE_IFDIR) != 0) continue; // w->rc stops the loop if it failed
        for (;;) {
            const void *buf;
            size_t len;
            la_int64_t off;
            r = archive_read_data_block(a, &buf, &len, &off);
            if (r == ARCHIVE_EOF) break;
            if (r != ARCHIVE_OK) {
                zip_error(w, a, w->rel, password);
                break;
            }
            if (entry_write(w, buf, len, (long long)off)) break;
            report(w, archive_filter_bytes(a, -1));
        }
        int werr = w->rc == ARC_OK ? disk_drain(w->disk) : 0;
        if (werr) write_failed(w, werr);
        if (w->rc == ARC_OK && archive_entry_size_is_set(e) && ftruncate(w->fd, (off_t)archive_entry_size(e)) != 0)
            fail(w, ARC_FAILED, w->rel, strerror(errno));
        if (w->rc == ARC_OK) entry_end(w);
    }
    archive_read_free(a);
}

// Unpacks the set's volumes into out. ARC_OK, or why not. rar says which of the two formats the set is.
static int unpack_set(const volumes *set, int rar, const char *out, const char *password, progress *pg, char *err,
                      size_t errlen) {
    long long packed = 0;
    for (int i = 0; i < set->n; i++) {
        struct stat st;
        if (stat(set->v[i].path, &st) == 0) packed += st.st_size;
    }
    long long space = plat_free_space(out);
    if (space >= 0 && space < packed) { // what comes out is at least about as large as what goes in
        snprintf(err, errlen, "not enough space to unpack: %lld MB free", space / 1000000);
        return ARC_NOSPACE;
    }
    long long total = rar ? rar_unpacked_size(set->v[0].path, password) : packed;
    pg->done = 0, pg->total = total > 0 ? total : 0;
    writer_to w = {.out = out, .pg = pg, .fd = -1, .rc = ARC_OK, .rar_progress = rar, .err = err, .errlen = errlen};
    w.disk = disk_open();
    if (!w.disk) fail(&w, ARC_FAILED, "", "out of memory");
    else if (rar || aeszip_is(set->v[0].path)) read_sequential(set, rar, password, &w);
    else read_zip(set, password, &w);
    if (w.disk) disk_close(w.disk);
    if (w.fd >= 0) close(w.fd);
    if (w.rc == ARC_OK && !w.files) fail(&w, ARC_FAILED, "", "there are no files in the archive");
    return w.rc;
}

// ---------- archives inside archives ----------

#define MAX_FOUND 200
typedef struct {
    struct {
        char sub[1024], key[600]; // sub: "" or "folder/folder" below the temporary folder
    } v[MAX_FOUND];
    int n;
} found_sets;

static int listed(const found_sets *s, const char *sub, const char *key) {
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->v[i].sub, sub) && !strcmp(s->v[i].key, key)) return 1;
    return 0;
}

static void find_archives(const char *root, const char *sub, found_sets *out, const found_sets *skip, int depth) {
    char dir[PATH_LEN];
    snprintf(dir, sizeof dir, "%s%s%s", root, sub[0] ? "/" : "", sub);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char path[PATH_LEN], key[600];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            char next[1024];
            snprintf(next, sizeof next, "%s%s%s", sub, sub[0] ? "/" : "", e->d_name);
            if (depth < 16) find_archives(root, next, out, skip, depth + 1);
        } else if (arc_kind(e->d_name, key, sizeof key) && out->n < MAX_FOUND && !listed(out, sub, key) &&
                   !listed(skip, sub, key)) {
            snprintf(out->v[out->n].sub, sizeof out->v[0].sub, "%s", sub);
            snprintf(out->v[out->n++].key, sizeof out->v[0].key, "%s", key);
        }
    }
    closedir(d);
}

// Removes folders that unpacking left empty.
static void prune_empty(const char *path) {
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[PATH_LEN];
        struct stat st;
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode)) {
            prune_empty(sub);
            rmdir(sub); // fails while it holds something
        }
    }
    closedir(d);
}

// Unpacks the archives found below tmp, their results going to tmp's top. warn gets the first one that failed.
static int unpack_nested(const char *tmp, const char *password, progress *pg, char *warn, size_t warnlen,
                         char *err, size_t errlen) {
    static __thread found_sets found, failed;
    static __thread volumes set;
    failed.n = 0;
    for (int level = 1; level < NEST_MAX; level++) {
        found.n = 0;
        find_archives(tmp, "", &found, &failed, 0);
        if (!found.n) return ARC_OK;
        for (int i = 0; i < found.n; i++) {
            char dir[PATH_LEN], stage[PATH_LEN], why[300] = "";
            snprintf(dir, sizeof dir, "%s%s%s", tmp, found.v[i].sub[0] ? "/" : "", found.v[i].sub);
            snprintf(stage, sizeof stage, "%s/.stage", tmp);
            remove_tree(stage);
            int rc = find_set(dir, found.v[i].key, &set, why, sizeof why) ? ARC_FAILED : ARC_OK;
            int rar = strncmp(found.v[i].key, "zip:", 4) != 0;
            if (rc == ARC_OK)
                rc = mkdir_p(stage) ? ARC_FAILED : unpack_set(&set, rar, stage, password, pg, why, sizeof why);
            // These stop the whole job, so it can be run again: with a password, or with room.
            if (rc == ARC_NOSPACE || rc == ARC_STOPPED || rc == ARC_PASSWORD) {
                snprintf(err, errlen, "%s", why);
                free_volumes(&set);
                return rc;
            }
            if (rc == ARC_OK) {
                for (int v = 0; v < set.n; v++) unlink(set.v[v].path);
                if (merge_into(stage, tmp, dir)) {
                    snprintf(err, errlen, "cannot move the unpacked files: %s", strerror(errno));
                    free_volumes(&set);
                    return ARC_FAILED;
                }
            } else {
                if (!warn[0]) {
                    const char *name = set.n ? strrchr(set.v[0].path, '/') + 1 : found.v[i].key;
                    snprintf(warn, warnlen, "%s inside could not be unpacked: %s", name, why);
                }
                if (failed.n < MAX_FOUND) failed.v[failed.n++] = found.v[i];
            }
            remove_tree(stage);
            free_volumes(&set);
        }
    }
    return ARC_OK;
}

int arc_unpack(const char *dir, const char *key, const char *password, int delete_after, const arc_cb *cb,
               char *err, size_t errlen) {
    static __thread volumes set;
    static __thread int locale_set;
    if (!locale_set) { // so names that are not plain ASCII come out as UTF-8
        if (!setlocale(LC_CTYPE, "C.UTF-8")) setlocale(LC_CTYPE, "en_US.UTF-8");
        locale_set = 1;
    }
    err[0] = 0;
    if (find_set(dir, key, &set, err, errlen)) {
        free_volumes(&set);
        return ARC_MISSING;
    }
    char tmp[PATH_LEN], warn[400] = "";
    unsigned h = 5381;
    for (const char *p = key; *p; p++) h = h * 33 + (unsigned char)*p;
    snprintf(tmp, sizeof tmp, "%s/.unpack-%08x", dir, h);
    remove_tree(tmp); // what an interrupted run left
    progress pg = {cb, 0, 0};
    int rc = ARC_FAILED, rar = strncmp(key, "zip:", 4) != 0;
    if (mkdir_p(tmp)) snprintf(err, errlen, "cannot create a folder in %s: %s", dir, strerror(errno));
    else rc = unpack_set(&set, rar, tmp, password, &pg, err, errlen);
    if (rc == ARC_OK) rc = unpack_nested(tmp, password, &pg, warn, sizeof warn, err, errlen);
    if (rc == ARC_OK) {
        prune_empty(tmp);
        if (merge_into(tmp, dir, NULL)) {
            snprintf(err, errlen, "cannot move the unpacked files: %s", strerror(errno));
            rc = ARC_FAILED;
        }
    }
    remove_tree(tmp);
    if (rc == ARC_OK) {
        if (warn[0]) snprintf(err, errlen, "%s", warn); // unpacked, but keep the download: something is left to do
        else if (delete_after)
            for (int i = 0; i < set.n; i++) unlink(set.v[i].path);
    }
    free_volumes(&set);
    return rc;
}
