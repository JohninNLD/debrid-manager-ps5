// Debrid Manager for PS5: shared declarations.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define APP_NAME "Debrid Manager" // shown in the page, the notifications and the home-screen tile
#define APP_VERSION "1.7.0"
#define APP_TITLE_ID "PPSA97630"
#define APP_REPO "JohninNLD/debrid-manager-ps5" // GitHub repository whose releases the update check reads
#define APP_PORT 8089
#define APP_PORT_TRIES 10 // a busy port: the next one is taken, up to this many (the title looks in the same range)
#define APP_LEGACY_PORT 8080 // versions before 1.1.1 listened here: a new server stops such an old one first
#define THREAD_STACK (1024 * 1024) // below 2 MiB: titles take bigger stacks from the small flexible pool

// ---- platform (platform.c) ----
void plat_init(void);
void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void plat_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *plat_app_dir(void);        // where the key, the queue and the log live
const char *plat_default_folder(void); // default download folder
const char *plat_mode(void);           // "payload", "title" or "host"
int plat_path_allowed(const char *path); // may the web UI browse/write this path?
void plat_local_ip(char *out, size_t len);
int plat_start_thread(void *(*fn)(void *), void *arg); // detached, THREAD_STACK
int64_t plat_now_ms(void);
int64_t plat_now_us(void);
void plat_sleep_ms(int ms);
int plat_is_usb_path(const char *path);
// The console's IPv4 address, "" when it has none: it goes away on the way into rest mode and comes back on
// waking, which is how the server notices a rest mode (the process itself keeps running).
void plat_local_ipv4(char *out, size_t len);
int plat_net_online(void); // 0 while the console has no network address
void plat_set_process_name(const char *name); // so process lists show the app's name, not "payload.elf"

// ---- small string buffer (util.c) ----
typedef struct {
    char *data;
    size_t len, cap;
} sbuf;
void sb_init(sbuf *b);
void sb_free(sbuf *b);
int sb_add(sbuf *b, const void *data, size_t len);
int sb_puts(sbuf *b, const char *s);
int sb_printf(sbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_json_str(sbuf *b, const char *s); // appends a quoted, escaped JSON string
int mkdir_p(const char *path);
void sanitize_name(char *s);              // a safe file name component (also for exFAT)
int sanitize_relpath(const char *in, char *out, size_t len); // "a/b/c" made of sanitized components
int url_decode(char *s);
const char *form_get(const char *form, const char *key, char *out, size_t len); // x-www-form-urlencoded
void url_encode(const char *in, char *out, size_t len);
void safe_device_url(const char *url, const char *hosts, const char *fallback, const char *device_code, char *out,
                     size_t len); // a sign-in's address for the QR code: the service's own page, never one with the code
int sha256_file(const char *path, char hex[65], long long *size); // sha256.c

// ---- minimal JSON reading (json.c) ----
// Finds key in the object that starts at obj (top level of it only); returns a pointer to the value or NULL.
const char *json_find(const char *obj, const char *key);
int json_string(const char *val, char *out, size_t len); // 0 on success
int json_bool(const char *val);                          // 1 true, 0 false, -1 not a bool
long long json_int(const char *val, long long def);
long long json_num(const char *val, long long def); // the same, for a number that may come as a string
const char *json_array_first(const char *arr); // first element of the array at arr, or NULL
const char *json_array_next(const char *elem); // element after elem, or NULL
const char *json_end(const char *val);         // just past the value at val, or NULL

// ---- providers, stored keys and HTTPS (net.c) ----
enum { PROV_TORBOX, PROV_RD, PROV_PM, PROV_COUNT };
typedef struct {
    const char *id, *title, *key_file;
} provider;
extern const provider providers[PROV_COUNT];
int prov_find(const char *id); // -1 if unknown
const char *cred_path(int prov);
int cred_get(int prov, char *out, size_t len); // 0 = stored key copied out
int cred_set(int prov, const char *key);
void cred_clear(int prov);
typedef struct {
    int before, after, err;
} net_sock_info;
void net_apply(void *curl_handle); // CA bundle, socket tuning and common options for every curl handle
void net_apply_dl(void *curl_handle, net_sock_info *si); // download-tuned options (HTTP/1.1, identity, keepalive, SO_RCVBUF)
int net_is_debrid_cdn(const char *url);
void net_host_of(const char *url, char *out, size_t len);
// method "GET" or "POST" (form = x-www-form-urlencoded body); bearer may be NULL; total gets X-Total-Count (or -1).
// Returns the HTTP status, 0 on a transport error (err set).
int net_request(const char *method, const char *url, const char *bearer, const char *form, sbuf *body,
                long long *total, char *err, size_t errlen);
// POST with a JSON body and no account: returns the HTTP status (0 = no answer, err set).
int net_json(const char *url, const char *json, sbuf *body, char *err, size_t errlen);

// ---- TorBox (torbox.c) ----
void tb_init(void);
int tb_get(const char *path_and_query, const char *key, sbuf *body, char *err, size_t errlen);
// Validates key with user/me: 1 valid (user gets {"name","plan","expires"}), 0 refused, -1 could not ask.
int tb_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// Requests a download link. kind: "torrents", "webdl", "usenet". file_id < 0 = zip of the item.
int tb_request_link(const char *kind, long long item_id, long long file_id, char *url, size_t urllen, char *err,
                    size_t errlen);

// ---- Real-Debrid (realdebrid.c) ----
void rd_init(void);
// Validates key with /user: 1 valid (user gets {"name","type","expires","premium_seconds"}), 0 refused, -1 error.
int rd_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// what: "torrents" or "downloads". out gets {"ok":true,"page","total","data":[...]}. Returns the HTTP status.
int rd_list(const char *what, int page, int limit, sbuf *out, char *err, size_t errlen);
// out gets the torrent with selected files paired to their links. Returns the HTTP status.
int rd_info(const char *id, sbuf *out, char *err, size_t errlen);
// Hoster link -> direct download URL (+ file name, max chunks). *permanent: retrying will not help.
int rd_unrestrict(const char *link, char *url, size_t urllen, char *name, size_t namelen, int *chunks, int *permanent,
                  char *err, size_t errlen);

// ---- Premiumize (premiumize.c) ----
void pm_init(void);
int pm_available(void); // 0 when this build has no Premiumize OAuth client ID
// Validates the token with /api/account/info: 1 valid (user gets {"name","premium","premium_until","limit_used"}),
// 0 refused, -1 error.
int pm_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// what: "folder" (the folder id, "" = the cloud's root) or "transfers". out gets {"ok":true,...}.
// Returns the HTTP status (200 on success).
int pm_list(const char *what, const char *id, sbuf *out, char *err, size_t errlen);
// A file in the cloud (by id) -> a fresh download link (+ file name).
int pm_file_link(const char *id, char *url, size_t urllen, char *name, size_t namelen, int *permanent, char *err,
                 size_t errlen);
// A hoster link -> what Premiumize would download for it: out gets {"ok":true,"content":[{"path","size"}]}.
int pm_directdl(const char *link, sbuf *out, char *err, size_t errlen);
// The direct download link for entry idx (0-based) of that answer (+ file name).
int pm_unlock(const char *link, long long idx, char *url, size_t urllen, char *name, size_t namelen, int *permanent,
              char *err, size_t errlen);

// ---- signing in with a device code (signin.c; each service's part is in its own file) ----
// This is the only way an account is added: no API key is typed or pasted. The console asks the service for a
// code, the page shows it (as text and as a QR code), the user approves it on the service's site and the console
// polls until the service hands out the key or token.
// Phases of a sign-in: nothing running, asking the service for a code, waiting for the user to approve it on the
// service's site, stopped with an error.
enum { SIGN_IDLE, SIGN_STARTING, SIGN_WAITING, SIGN_FAILED };
// What one poll of a sign-in got.
enum { POLL_OK, POLL_PENDING, POLL_SLOW_DOWN, POLL_DENIED, POLL_EXPIRED, POLL_NETWORK, POLL_ERROR };
typedef struct {
    char device_code[512]; // secret: polled with, never shown, logged or sent to the browser
    char user_code[64];     // the code to type or scan: shown, never logged
    char verify[400];       // the service's page: the QR code's address and the page's link
    char client_id[128], client_secret[256], access[256], refresh[256]; // Real-Debrid's sign-in
    long long expires_in;   // seconds; 0 = not said
    int interval;           // seconds between polls
} sign_code;
// Each service: start asks for a code (0 ok, -1 refused or unreachable: err says which, in plain words); poll is
// one request that answers with a POLL_ value (the key or tokens go into c or key).
int tb_signin_start(sign_code *c, char *err, size_t errlen);
int tb_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen);
int rd_signin_start(sign_code *c, char *err, size_t errlen);
int rd_signin_poll(sign_code *c, char *err, size_t errlen); // POLL_OK: c->access and c->refresh are set
int rd_signin_save(const sign_code *c); // stores the token and what refreshes it: 0 ok
void rd_signout(void); // forgets what refreshed the token (logging out)
int pm_signin_start(sign_code *c, char *err, size_t errlen);
int pm_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen);

int signin_available(int p); // Premiumize needs this build's OAuth client ID
// Starts a sign-in for provider p (one at a time per provider): 0 started, -1 one runs already, -2 it cannot here.
int signin_start(int p);
void signin_cancel(int p); // stops a running sign-in; a late approval is not stored
// out gets {"ok":true,"provider","phase","user_code","verification_url","message","available","logged_in"}.
// The device code itself never leaves the console.
void signin_json(int p, sbuf *out);

// ---- update check (update.c) ----
void update_init(void);
int update_install(char *version, size_t version_len, char *err, size_t errlen);
// out gets {"ok":true,"current","latest","newer","url","name","published","checked"}; fresh skips the cache.
void update_json(sbuf *out, int fresh);

// ---- async disk writer (writer.c) ----
#define WBLOCK_SIZE (128 * 1024)
#define WPOOL_MAX 128
#define WPOOL_COMPACT 64

typedef struct wblock {
    char *data;
} wblock;

typedef struct writer writer;
typedef void (*writer_commit_fn)(void *ctx, int seg_idx, int64_t new_pos);
typedef void (*writer_state_fn)(void *ctx);

writer *writer_start(int fd, int pool_blocks, void *wakeup_multi, writer_commit_fn on_commit, writer_state_fn on_state,
                     void *cb_ctx);
wblock *writer_take(writer *w);
void writer_release(writer *w, wblock *b);
void writer_enqueue(writer *w, wblock *b, int seg_idx, int64_t offset, size_t len);
int writer_has_free(writer *w);
int writer_disk_error(writer *w);
void writer_stats(writer *w, int64_t *written, size_t *buffered, unsigned *write_max_ms, uint64_t *write_calls);
int writer_finish(writer *w, int do_fsync);

// ---- disk space (platform.c) ----
long long plat_free_space(const char *path); // free bytes where path is, or would be; -1 = cannot tell

// ---- unpacking archives (extract.c) ----
// A zip or rar, or one part of a split rar? key then says which set it belongs to (same folder and key).
int arc_kind(const char *name, char *key, size_t len);
typedef struct {
    void (*progress)(void *ctx, long long done, long long total); // bytes of the archive read
    int (*stop)(void *ctx);                                       // 1 = give up
    void *ctx;
} arc_cb;
// PASSWORD: one is needed, or is wrong. MISSING: not all parts of the set are there (yet).
enum { ARC_OK, ARC_FAILED, ARC_NOSPACE, ARC_STOPPED, ARC_PASSWORD, ARC_MISSING };
// Unpacks the set key found in dir into dir, with the archives inside it. ARC_OK with a message in err means it
// was unpacked but something inside could not be: the downloaded archive is then kept.
int arc_unpack(const char *dir, const char *key, const char *password, int delete_after, const arc_cb *cb,
               char *err, size_t errlen);

// ---- downloads (dl.c) ----
void dl_init(int workers);
// kind: "torrents", "webdl", "usenet", "url", "rd" (a Real-Debrid hoster link), "pm" (a hoster link Premiumize
// downloads directly: file_id = which entry of its answer, -1 = the first) or "pmfile" (a file in the Premiumize
// cloud: url = its id). Returns the job id or -1 (err set).
int dl_add(const char *kind, long long item_id, long long file_id, const char *url, const char *folder,
           const char *subdir, const char *name, long long size, long long *need, long long *left, char *err,
           size_t errlen); // size > 0: refused (-2, need and left set) when it cannot fit in folder
// A waiting, paused or failed job goes to another folder, with what it has downloaded. -2 = it will not fit.
int dl_move(int id, const char *folder, char *err, size_t errlen);
int dl_password(int id, const char *password); // for a job whose archive needs one: unpacks again
void dl_settings_json(sbuf *out);
void dl_space_json(sbuf *out, const char *folder, long long need, long long archive);
void dl_default_folder(char *out, size_t len);
void dl_jobs_json(sbuf *out);
int dl_busy(void);
int dl_cancel(int id);
int dl_pause(int id);
// -1 (or NULL) leaves a setting as it is.
void dl_settings(const char *folder, int unpack, int delete_after, int parallel, int connections, int auto_remove, int date_order);
void dl_maintenance(void); // safe, successful completion cleanup on the server tick (independent of the UI)
int dl_retry(int id);
int dl_remove(int id);
void dl_clear_finished(void);
void dl_shutdown(void);
int dl_active_count(void);

// ---- web server (httpd.c / api.c) ----
typedef struct {
    int fd;
    char method[8];
    char path[1024];
    char query[4096];
    char *body;
    size_t body_len;
    int has_app_header; // X-Debrid-Manager present (refuses cross-site form posts)
    char range[128];    // the Range header's value, "" if none
} http_req;
int httpd_listen(int port); // binds and listens: the socket, or -1 if the port is taken
int httpd_port(void);       // the port the page is served on

// ---- home-screen app (tile.c) ----
void tile_install(int port); // installs or updates the app that opens http://127.0.0.1:port on the TV
int httpd_run(int listen_fd); // serves until httpd_stop() is called or the process is asked to stop (SIGTERM)
void httpd_stop(void);
void httpd_init_signals(void); // from start-up: SIGTERM/SIGINT stop, SIGCONT marks a resume
int httpd_stopped(void); // 1 once a stop was asked for
// Rest mode closes the listening socket without telling the process: the server notices the console waking up
// (a SIGCONT, or its network address going away and coming back), closes that socket and opens a new one. This
// counts the times it did, so downloads can start their retries over after each one.
unsigned httpd_wakes(void);

void http_send(int fd, int status, const char *ctype, const void *body, size_t len, const char *extra_headers);
void http_send_json(int fd, int status, const sbuf *body);
int http_send_raw(int fd, const void *data, size_t len); // 0 = all sent
void api_handle(http_req *req);

// ---- streaming to the PS5 package installer (stream.c) ----
// Makes a link servable at /stream/<token>/<name> (kind rd, ad, url, or a TorBox kind with link "item:file");
// name may be NULL (the provider's or the link's name). out gets the stream as JSON, token_out (33) its token.
int stream_create(const char *kind, const char *link, const char *name, sbuf *out, char *token_out, char *err,
                  size_t errlen);
// Streams the file into the PS5 installer: a stream, started through shsrv's pkg_install (port 2323).
int stream_install(const char *kind, const char *link, const char *name, sbuf *out, char *err, size_t errlen);
// A finished/failed install or idle stream, by token or its first 8 characters; force also stops a running one.
int stream_remove(const char *id, int force);
void stream_handle(http_req *req); // GET/HEAD /stream/<token>/...
void stream_list_json(sbuf *out);
int stream_busy(void);
void stream_init(void); // restores streams saved before a restart

// ---- embedded files (assets.c, generated by tools/embed.py) ----
typedef struct {
    const char *name;
    const char *ctype;
    const unsigned char *data;
    size_t len;
} asset;
const asset *asset_find(const char *name);
extern const unsigned char cacert_pem[];
extern const size_t cacert_pem_len;
