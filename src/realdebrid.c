// Real-Debrid REST client (https://api.real-debrid.com/rest/1.0), with the account's token as Bearer.
//
// The token comes from a sign-in with a device code (Real-Debrid's flow for open-source apps): it runs out after a
// few hours, so what refreshes it (this user's own OAuth client and a refresh token) is kept next to it and the
// token is renewed before it runs out, or when Real-Debrid refuses it.
//
// Real-Debrid allows about 250 requests a minute (refused ones count too): calls are spaced and an HTTP 429 is
// waited out. Errors come as {"error": "...", "error_code": N} and are turned into readable text.
#include "app.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RD_MIN_GAP_MS 260 // at most ~230 requests a minute
#define RD_CLIENT_ID "X245A4XAIBGVM" // the client ID Real-Debrid gives open-source apps for the sign-in
#define RD_GRANT "http://oauth.net/grant_type/device/1.0"
#define RD_REFRESH_MARGIN_S 300 // renewed this long before it runs out

static char g_base[256], g_oauth[256], g_refresh_path[600];
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_refresh_lock = PTHREAD_MUTEX_INITIALIZER; // one refresh at a time
static int64_t g_last_call_ms;

void rd_init(void) {
    const char *base = getenv("RD_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_base, sizeof g_base, "%s", base ? base : "https://api.real-debrid.com/rest/1.0");
    const char *oauth = getenv("RD_OAUTH_BASE"); // the sign-in's endpoints
    snprintf(g_oauth, sizeof g_oauth, "%s", oauth ? oauth : "https://api.real-debrid.com/oauth/v2");
}

static const char *code_text(long code) {
    switch (code) {
    case -1: return "Real-Debrid internal error";
    case 1: return "missing parameter";
    case 2: return "bad parameter value";
    case 5: return "slow down (too many requests)";
    case 6: return "resource unreachable";
    case 7: return "not found";
    case 8: return "bad or expired API token: log in again";
    case 9: return "permission denied (is the account premium?)";
    case 14: return "account locked";
    case 15: return "account not activated";
    case 16: return "unsupported hoster";
    case 17: return "hoster in maintenance";
    case 18: return "hoster limit reached";
    case 19: return "hoster temporarily unavailable";
    case 20: return "hoster not available for free users";
    case 21: return "too many active downloads";
    case 22: return "IP address not allowed";
    case 23: return "traffic exhausted";
    case 24: return "file unavailable on the hoster";
    case 25: return "Real-Debrid service unavailable";
    case 34: return "too many requests";
    case 35: return "infringing file";
    case 36: return "fair usage limit reached";
    case 37: return "endpoint disabled";
    default: return NULL;
    }
}

static void rd_error(const sbuf *b, int status, long *code_out, char *err, size_t errlen) {
    char msg[200] = "";
    long code = 0;
    if (b->data) {
        json_string(json_find(b->data, "error"), msg, sizeof msg);
        code = (long)json_int(json_find(b->data, "error_code"), 0);
    }
    if (code_out) *code_out = code;
    const char *text = code_text(code);
    if (text) snprintf(err, errlen, "Real-Debrid: %s (error %ld)", text, code);
    else if (msg[0]) snprintf(err, errlen, "Real-Debrid: %s", msg);
    else snprintf(err, errlen, "Real-Debrid answered HTTP %d", status);
}

// ---------- the token of a sign-in and what refreshes it ----------

static long long now_s(void) { return plat_now_ms() / 1000; } // when a token runs out is kept in seconds

// realdebrid-refresh.txt, one line each: the OAuth client ID and secret of this user's sign-in, the refresh token,
// and when the current token runs out (unix seconds; 0 = not said). A token that was stored by an earlier version
// of the app has no such file: it is used as it is.
static const char *refresh_path(void) {
    if (!g_refresh_path[0])
        snprintf(g_refresh_path, sizeof g_refresh_path, "%s/realdebrid-refresh.txt", plat_app_dir());
    return g_refresh_path;
}

static int read_refresh(char *cid, char *secret, char *refresh, long long *expires_at) {
    FILE *f = fopen(refresh_path(), "r");
    if (!f) return -1;
    int n = 0;
    if (fgets(cid, 128, f)) cid[strcspn(cid, "\r\n")] = 0, n++;
    if (fgets(secret, 256, f)) secret[strcspn(secret, "\r\n")] = 0, n++;
    if (fgets(refresh, 256, f)) refresh[strcspn(refresh, "\r\n")] = 0, n++;
    long long at = 0;
    if (n == 3 && fscanf(f, "%lld", &at) == 1) n++;
    fclose(f);
    if (n == 4 && cid[0] && secret[0] && refresh[0]) {
        *expires_at = at;
        return 0;
    }
    memset(cid, 0, 128), memset(secret, 0, 256), memset(refresh, 0, 256);
    return -1;
}

static int write_refresh(const char *cid, const char *secret, const char *refresh, long long expires_at) {
    char tmp[620];
    snprintf(tmp, sizeof tmp, "%s.tmp", refresh_path());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        return -1;
    }
    int ok = fprintf(f, "%s\n%s\n%s\n%lld\n", cid, secret, refresh, expires_at) > 0;
    if (fclose(f)) return -1;
    return ok && !rename(tmp, refresh_path()) ? 0 : -1;
}

int rd_signin_save(const sign_code *c) {
    if (cred_set(PROV_RD, c->access)) return -1;
    long long at = c->expires_in > 0 ? now_s() + c->expires_in : 0;
    return write_refresh(c->client_id, c->client_secret, c->refresh, at);
}

// Logging out: what refreshed the token goes with it.
void rd_signout(void) {
    pthread_mutex_lock(&g_refresh_lock);
    unlink(refresh_path());
    pthread_mutex_unlock(&g_refresh_lock);
}

// Asks for a new token with the refresh token and stores it. 0 = the stored token is fresh again; -1 with err
// (saying "sign in again" when Real-Debrid refused for good, "busy" when trying later can still work).
static int rd_refresh(char *err, size_t errlen) {
    pthread_mutex_lock(&g_refresh_lock);
    char cid[128] = "", secret[256] = "", refresh[256] = "", egrant[160];
    long long at = 0;
    int rc = -1;
    err[0] = 0;
    if (read_refresh(cid, secret, refresh, &at)) {
        snprintf(err, errlen, "not signed in to Real-Debrid");
        goto out;
    }
    size_t n = strlen(refresh) * 3 + 4096;
    char *form = malloc(n);
    if (!form) {
        snprintf(err, errlen, "out of memory");
        goto out;
    }
    url_encode(RD_GRANT, egrant, sizeof egrant);
    snprintf(form, n, "client_id=%s&client_secret=", cid);
    url_encode(secret, form + strlen(form), n - strlen(form));
    strcat(form, "&code=");
    url_encode(refresh, form + strlen(form), n - strlen(form));
    snprintf(form + strlen(form), n - strlen(form), "&grant_type=%s", egrant);
    char url[1024];
    snprintf(url, sizeof url, "%s/token", g_oauth);
    sbuf b;
    sb_init(&b);
    int status = net_request("POST", url, NULL, form, &b, NULL, err, errlen);
    memset(form, 0, n); // it holds the refresh token and the client secret
    free(form);
    char access[256] = "", newrefresh[256] = "";
    long long expires_in = 0;
    if (status == 200 && b.data) {
        json_string(json_find(b.data, "access_token"), access, sizeof access);
        json_string(json_find(b.data, "refresh_token"), newrefresh, sizeof newrefresh);
        expires_in = json_num(json_find(b.data, "expires_in"), 0);
    }
    if (status == 200 && access[0]) {
        // A new refresh token replaces the old one only when one came.
        long long now = now_s();
        rc = cred_set(PROV_RD, access) ||
             write_refresh(cid, secret, newrefresh[0] ? newrefresh : refresh, expires_in > 0 ? now + expires_in : 0);
        if (rc) snprintf(err, errlen, "could not save the Real-Debrid token on the console");
        else plat_log("Real-Debrid: token refreshed");
    } else if (!status || status == 429 || status >= 500) {
        snprintf(err, errlen, "Real-Debrid is busy: the token was not renewed (tried again later)");
    } else {
        snprintf(err, errlen, "Real-Debrid refused to renew the token: sign in again");
        plat_log("Real-Debrid: the token was refused for good (HTTP %d)", status);
    }
    memset(access, 0, sizeof access), memset(newrefresh, 0, sizeof newrefresh);
    memset(refresh, 0, sizeof refresh), memset(secret, 0, sizeof secret); // no longer needed: wipe the secrets
    sb_free(&b);
out:
    pthread_mutex_unlock(&g_refresh_lock);
    return rc;
}

// The stored token, renewed first when it is about to run out. refreshable: a sign-in's token (0 for one that
// cannot be renewed). 0 = token copied out.
static int rd_stored_token(char *out, size_t len, int *refreshable) {
    char cid[128] = "", secret[256] = "", refresh[256] = "";
    long long at = 0;
    *refreshable = !read_refresh(cid, secret, refresh, &at);
    memset(secret, 0, sizeof secret), memset(refresh, 0, sizeof refresh);
    if (*refreshable && at > 0 && now_s() >= at - RD_REFRESH_MARGIN_S) {
        char err[300] = "";
        if (rd_refresh(err, sizeof err)) plat_log("Real-Debrid: %s", err);
    }
    return cred_get(PROV_RD, out, len);
}

// ---------- API calls ----------

// One API call with one given token: spaced to stay under the rate limit, HTTP 429 retried with back-off.
// Returns the HTTP status (0 = no answer, err set); on an error status err and *code hold Real-Debrid's error.
static int rd_call_once(const char *method, const char *path, const char *key, const char *form, sbuf *body,
                        long long *total, long *code, char *err, size_t errlen) {
    char url[4096];
    snprintf(url, sizeof url, "%s/%s", g_base, path);
    int status = 0;
    for (int attempt = 0; attempt < 5; attempt++) {
        pthread_mutex_lock(&g_rate_lock);
        int64_t wait = g_last_call_ms + RD_MIN_GAP_MS - plat_now_ms();
        if (wait > 0) plat_sleep_ms((int)wait);
        g_last_call_ms = plat_now_ms();
        pthread_mutex_unlock(&g_rate_lock);
        body->len = 0;
        if (body->data) body->data[0] = 0;
        status = net_request(method, url, key, form, body, total, err, errlen);
        if (status != 429) break;
        plat_log("Real-Debrid rate limit (HTTP 429), waiting");
        plat_sleep_ms(2000 << attempt);
    }
    if (status >= 400) rd_error(body, status, code, err, errlen);
    return status;
}

// One API call with the stored token (renewed when it ran out: then the call is made again once).
// A key that is the stored token counts as stored too. key NULL = the stored token.
static int rd_call(const char *method, const char *path, const char *key, const char *form, sbuf *body,
                   long long *total, long *code, char *err, size_t errlen) {
    char stored[256];
    if (code) *code = 0;
    if (key) { // the stored token given by a caller: treat it as stored, so it can be renewed
        char cur[256];
        if (!cred_get(PROV_RD, cur, sizeof cur) && !strcmp(cur, key)) key = NULL;
    }
    int refreshable = 0;
    if (!key) {
        if (rd_stored_token(stored, sizeof stored, &refreshable)) {
            snprintf(err, errlen, "not logged in to Real-Debrid");
            return 0;
        }
        key = stored;
    }
    int status = rd_call_once(method, path, key, form, body, total, code, err, errlen);
    if (status == 401 && refreshable) { // it ran out between two calls
        char rerr[300] = "";
        plat_log("Real-Debrid refused the token (HTTP 401): renewing it");
        if (!rd_refresh(rerr, sizeof rerr) && !rd_stored_token(stored, sizeof stored, &refreshable))
            status = rd_call_once(method, path, stored, form, body, total, code, err, errlen);
        else if (rerr[0]) plat_log("Real-Debrid: %s", rerr);
    }
    memset(stored, 0, sizeof stored);
    return status;
}

// ---------- signing in with a device code ----------
// Real-Debrid's flow for open-source apps: /oauth/v2/device/code gives the codes; once the user has entered the
// code on real-debrid.com/device, /oauth/v2/device/credentials gives this user's own OAuth client and
// /oauth/v2/token the access and refresh tokens.

int rd_signin_start(sign_code *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    char url[1024];
    snprintf(url, sizeof url, "%s/device/code?client_id=%s&new_auth=yes", g_oauth, RD_CLIENT_ID);
    sbuf b;
    sb_init(&b);
    err[0] = 0;
    int status = net_request("GET", url, NULL, NULL, &b, NULL, err, errlen);
    int ok = status == 200 && b.data &&
             !json_string(json_find(b.data, "device_code"), c->device_code, sizeof c->device_code) &&
             !json_string(json_find(b.data, "user_code"), c->user_code, sizeof c->user_code) && c->device_code[0] &&
             c->user_code[0];
    if (ok) {
        // The plain address of the code page: "direct_verification_url" carries the device code (a secret).
        char verify[400] = "";
        json_string(json_find(b.data, "verification_url"), verify, sizeof verify);
        safe_device_url(verify, "real-debrid.com", "https://real-debrid.com/device", c->device_code, c->verify,
                        sizeof c->verify);
        c->expires_in = json_num(json_find(b.data, "expires_in"), 900);
        c->interval = (int)json_num(json_find(b.data, "interval"), 5);
    }
    sb_free(&b);
    if (ok) return 0;
    memset(c, 0, sizeof *c);
    if (!status) snprintf(err, errlen, "could not reach Real-Debrid (check the console's internet connection)");
    else if (status == 429) snprintf(err, errlen, "Real-Debrid is busy: try again in a minute");
    else snprintf(err, errlen, "Real-Debrid could not start the sign-in: try again");
    plat_log("sign-in: Real-Debrid gave no code (HTTP %d)", status);
    return -1;
}

int rd_signin_poll(sign_code *c, char *err, size_t errlen) {
    err[0] = 0;
    sbuf b;
    sb_init(&b);
    if (!c->client_id[0]) { // first this user's own OAuth client: not there until the code is approved
        char url[1024], edc[600];
        url_encode(c->device_code, edc, sizeof edc);
        snprintf(url, sizeof url, "%s/device/credentials?client_id=%s&code=%s", g_oauth, RD_CLIENT_ID, edc);
        memset(edc, 0, sizeof edc);
        int status = net_request("GET", url, NULL, NULL, &b, NULL, err, errlen);
        memset(url, 0, sizeof url);
        int have = status == 200 && b.data &&
                   !json_string(json_find(b.data, "client_id"), c->client_id, sizeof c->client_id) &&
                   !json_string(json_find(b.data, "client_secret"), c->client_secret, sizeof c->client_secret) &&
                   c->client_id[0] && c->client_secret[0];
        if (!have) {
            memset(c->client_id, 0, sizeof c->client_id), memset(c->client_secret, 0, sizeof c->client_secret);
            sb_free(&b);
            // Seen on the service: HTTP 403 while the code waits to be entered.
            return !status || status >= 500 ? POLL_NETWORK : status == 429 ? POLL_SLOW_DOWN : POLL_PENDING;
        }
    }
    size_t n = strlen(c->client_id) * 3 + strlen(c->client_secret) * 3 + strlen(c->device_code) * 3 + 4096;
    char *form = malloc(n), egrant[160];
    if (!form) {
        sb_free(&b);
        return POLL_NETWORK;
    }
    url_encode(RD_GRANT, egrant, sizeof egrant);
    snprintf(form, n, "client_id=");
    url_encode(c->client_id, form + strlen(form), n - strlen(form));
    strcat(form, "&client_secret=");
    url_encode(c->client_secret, form + strlen(form), n - strlen(form));
    strcat(form, "&code=");
    url_encode(c->device_code, form + strlen(form), n - strlen(form));
    snprintf(form + strlen(form), n - strlen(form), "&grant_type=%s", egrant);
    char url[1024];
    snprintf(url, sizeof url, "%s/token", g_oauth);
    int status = net_request("POST", url, NULL, form, &b, NULL, err, errlen);
    memset(form, 0, n);
    free(form);
    int r = POLL_PENDING; // a 4xx: not approved yet (the sign-in's clock ends the wait)
    c->access[0] = 0, c->refresh[0] = 0;
    if (!status || status >= 500) r = POLL_NETWORK;
    else if (status == 429) r = POLL_SLOW_DOWN;
    else if (status >= 200 && status < 300) {
        json_string(json_find(b.data, "access_token"), c->access, sizeof c->access);
        json_string(json_find(b.data, "refresh_token"), c->refresh, sizeof c->refresh);
        c->expires_in = json_num(json_find(b.data, "expires_in"), 0);
        if (c->access[0]) r = POLL_OK;
        else r = POLL_NETWORK; // an answer without a token: asked again
    }
    if (r != POLL_OK) memset(c->access, 0, sizeof c->access), memset(c->refresh, 0, sizeof c->refresh);
    sb_free(&b);
    return r;
}

int rd_check_key(const char *key, sbuf *user, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    long code = 0;
    int status = rd_call("GET", "user", key, NULL, &b, NULL, &code, err, errlen);
    int rc = -1;
    if (status == 200 && b.data) {
        char name[200] = "", type[32] = "", expires[64] = "";
        json_string(json_find(b.data, "username"), name, sizeof name);
        json_string(json_find(b.data, "type"), type, sizeof type);
        json_string(json_find(b.data, "expiration"), expires, sizeof expires);
        sb_puts(user, "{\"name\":");
        sb_json_str(user, name);
        sb_puts(user, ",\"type\":");
        sb_json_str(user, type);
        sb_puts(user, ",\"expires\":");
        sb_json_str(user, expires);
        sb_printf(user, ",\"premium_seconds\":%lld}", json_int(json_find(b.data, "premium"), 0));
        rc = name[0] ? 1 : -1;
        if (rc < 0) snprintf(err, errlen, "unexpected answer from Real-Debrid");
    } else if (status == 401 || status == 403) rc = 0;
    sb_free(&b);
    return rc;
}

int rd_list(const char *what, int page, int limit, sbuf *out, char *err, size_t errlen) {
    char path[128];
    snprintf(path, sizeof path, "%s?page=%d&limit=%d", what, page < 1 ? 1 : page, limit < 1 ? 100 : limit);
    sbuf b;
    sb_init(&b);
    long long total = -1;
    int status = rd_call("GET", path, NULL, NULL, &b, &total, NULL, err, errlen);
    if (status == 200 || status == 204) {
        int empty = !b.data || !*b.data;
        sb_printf(out, "{\"ok\":true,\"page\":%d,\"total\":%lld,\"data\":%s}", page, total, empty ? "[]" : b.data);
    }
    sb_free(&b);
    return status;
}

// Torrent details with each selected file paired with its link. Real-Debrid lists one link per selected file, in
// file order; when the counts differ (files packed into an archive) the links are returned on their own.
int rd_info(const char *id, sbuf *out, char *err, size_t errlen) {
    for (const char *p = id; *p; p++)
        if (!isalnum((unsigned char)*p)) {
            snprintf(err, errlen, "bad torrent id");
            return 400;
        }
    char path[128];
    snprintf(path, sizeof path, "torrents/info/%s", id);
    sbuf b;
    sb_init(&b);
    int status = rd_call("GET", path, NULL, NULL, &b, NULL, NULL, err, errlen);
    if (status != 200 || !b.data) {
        sb_free(&b);
        return status;
    }
    const char *files = json_find(b.data, "files"), *links = json_find(b.data, "links");
    int nsel = 0, nlinks = 0;
    for (const char *f = json_array_first(files); f; f = json_array_next(f))
        nsel += json_int(json_find(f, "selected"), 0) == 1;
    for (const char *l = json_array_first(links); l; l = json_array_next(l)) nlinks++;
    int paired = nsel == nlinks;
    char *s = malloc(8192);
    if (!s) {
        sb_free(&b);
        return 500;
    }
    static const char *copy[] = {"id", "filename", "status", "hash"};
    sb_puts(out, "{\"ok\":true");
    for (unsigned i = 0; i < sizeof copy / sizeof *copy; i++) {
        s[0] = 0;
        json_string(json_find(b.data, copy[i]), s, 8192);
        sb_printf(out, ",\"%s\":", copy[i]);
        sb_json_str(out, s);
    }
    sb_printf(out, ",\"bytes\":%lld,\"progress\":%lld,\"paired\":%s,\"files\":[",
              json_int(json_find(b.data, "bytes"), 0), json_int(json_find(b.data, "progress"), 0),
              paired ? "true" : "false");
    const char *l = json_array_first(links);
    int first = 1;
    for (const char *f = json_array_first(files); f; f = json_array_next(f)) {
        if (json_int(json_find(f, "selected"), 0) != 1) continue;
        sb_puts(out, first ? "{\"id\":" : ",{\"id\":");
        first = 0;
        sb_printf(out, "%lld,\"bytes\":%lld,\"path\":", json_int(json_find(f, "id"), -1), json_int(json_find(f, "bytes"), 0));
        s[0] = 0;
        json_string(json_find(f, "path"), s, 8192);
        sb_json_str(out, s);
        sb_puts(out, ",\"link\":");
        if (paired && l) {
            s[0] = 0;
            json_string(l, s, 8192);
            sb_json_str(out, s);
            l = json_array_next(l);
        } else sb_puts(out, "null");
        sb_puts(out, "}");
    }
    sb_puts(out, "],\"links\":[");
    first = 1;
    for (l = paired ? NULL : json_array_first(links); l; l = json_array_next(l)) {
        s[0] = 0;
        json_string(l, s, 8192);
        if (!first) sb_puts(out, ",");
        first = 0;
        sb_json_str(out, s);
    }
    sb_puts(out, "]}");
    free(s);
    sb_free(&b);
    return 200;
}

int rd_unrestrict(const char *link, char *url, size_t urllen, char *name, size_t namelen, int *chunks, int *permanent,
                  char *err, size_t errlen) {
    *permanent = 0;
    *chunks = 0;
    size_t n = strlen(link) * 3 + 8;
    char *form = malloc(n);
    if (!form) return -1;
    memcpy(form, "link=", 5);
    url_encode(link, form + 5, n - 5);
    sbuf b;
    sb_init(&b);
    long code = 0;
    int status = rd_call("POST", "unrestrict/link", NULL, form, &b, NULL, &code, err, errlen);
    free(form);
    int rc = -1;
    if (status == 200 && b.data && !json_string(json_find(b.data, "download"), url, urllen) &&
        !strncmp(url, "http", 4)) {
        if (name) json_string(json_find(b.data, "filename"), name, namelen);
        *chunks = (int)json_int(json_find(b.data, "chunks"), 0);
        rc = 0;
    } else if (status == 200) snprintf(err, errlen, "Real-Debrid gave no download link");
    else if (!status && !strncmp(err, "not logged in", 13)) *permanent = 1;
    // Retrying cannot fix these: token, account, hoster support, missing file.
    if (rc && (code == 8 || code == 9 || code == 14 || code == 15 || code == 16 || code == 20 || code == 22 ||
               code == 23 || code == 24 || code == 28 || code == 35 || code == 36 || status == 401))
        *permanent = 1;
    sb_free(&b);
    return rc;
}
