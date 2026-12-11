// Premiumize API client (https://www.premiumize.me/api), with the account's token as Bearer.
//
// The token comes from a sign-in with a device code (the only way in: Premiumize's OAuth client ID is compiled
// into the build, its client secret is not used). Premiumize answers {"status":"success",...} or, also with HTTP
// 200, {"status":"error","code":"...","message":"..."}; the codes are turned into readable text.
//
// The cloud: /api/folder/list lists a folder (the root when no id is given), /api/item/details gives a file's
// download link and /api/transfer/list the transfers. A hoster link becomes direct download links with
// /api/transfer/directdl. Direct links are never stored or logged: a download asks for its link when it starts.
#include "app.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PM_CLIENT_ID
#define PM_CLIENT_ID "" // this app's OAuth client ID for the sign-in (a build setting, see build.sh)
#endif

#define PM_MIN_GAP_MS 110 // a small pause between calls, so a list never arrives as a burst
#define PM_DEVICE_PAGE "https://www.premiumize.me/device"

static char g_client_id[128] = PM_CLIENT_ID; // this build's; a host test may give its own

static char g_base[256];
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t g_last_call_ms;

void pm_init(void) {
    const char *base = getenv("PM_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_base, sizeof g_base, "%s", base ? base : "https://www.premiumize.me");
#ifndef __PROSPERO__
    const char *cid = getenv("PM_CLIENT_ID"); // host tests give their own
    if (cid && *cid) snprintf(g_client_id, sizeof g_client_id, "%s", cid);
#endif
}

int pm_available(void) { return g_client_id[0] != 0; }

static const char *code_text(const char *code) {
    static const char *const table[][2] = {
        {"authentication_failed", "sign in again"},
        {"permission_denied", "not allowed (is the account restricted?)"},
        {"not_found", "not found on Premiumize"},
        {"invalid_request", "Premiumize did not understand the request"},
        {"service_unsupported", "unsupported host"},
        {"service_down", "host temporarily unavailable"},
        {"service_limit_reached", "Premiumize's limit for this host is reached"},
        {"account_limit_reached", "Premiumize account limit reached (fair-use points or active jobs)"},
        {"rate_limit_reached", "too many requests to Premiumize: try again in a moment"},
        {"link_generation_failed", "Premiumize could not generate the link right now"},
        {"transient_error", "Premiumize had a transient error: try again"},
        {"permanent_error", "Premiumize could not process this link"},
        {"semi_permanent_error", "Premiumize cannot do this right now: try again later"},
        {"unknown_error", "Premiumize did not complete the request: try again"},
    };
    for (unsigned i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(code, table[i][0])) return table[i][1];
    return NULL;
}

// (strcasestr is not exported to every program on the console)
static int has_phrase(const char *text, const char *phrase) {
    size_t k = strlen(phrase), n = text ? strlen(text) : 0;
    for (size_t i = 0; i + k <= n; i++)
        if (!strncasecmp(text + i, phrase, k)) return 1;
    return 0;
}

// True when an answer means the token is no good: then the only way back is signing in again.
static int auth_refusal(int status, const char *code, const char *message) {
    if (status == 401 || status == 403 || !strcmp(code, "authentication_failed")) return 1;
    static const char *const phrases[] = {"not logged in", "login required", "please log in", "unauthorized",
                                          "unauthorised", "invalid api key", "invalid token", "token expired",
                                          "authentication failed"};
    for (unsigned i = 0; i < sizeof phrases / sizeof *phrases; i++)
        if (has_phrase(message, phrases[i])) return 1;
    return 0;
}

// Copies the string field key of obj into out ("" when it is missing). Returns 1 when it is there and not empty.
static int field(const char *obj, const char *key, char *out, size_t len) {
    out[0] = 0;
    return obj && !json_string(json_find(obj, key), out, len) && out[0];
}

// Appends "key":<string> to out, with a comma before it only when lead_comma is set.
static void put_str(sbuf *out, const char *key, const char *val, int lead_comma) {
    sb_printf(out, "%s\"%s\":", lead_comma ? "," : "", key);
    sb_json_str(out, val);
}

// Appends ,"key":<the value of obj's field, as it is; null when missing> to out.
static void put_val(sbuf *out, const char *key, const char *obj) {
    sb_printf(out, ",\"%s\":", key);
    const char *v = obj ? json_find(obj, key) : NULL;
    const char *end = json_end(v);
    if (v && end && end > v) sb_add(out, v, (size_t)(end - v));
    else sb_puts(out, "null");
}

static int is_id(const char *id) { // a folder's or a file's id
    size_t n = strlen(id);
    if (!n || n > 128) return 0;
    for (const char *p = id; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return 0;
    return 1;
}

// An error answer into readable text; code gets Premiumize's own code. Returns 1 for an authentication failure.
static int pm_error(int status, const sbuf *b, char *code, size_t codelen, char *err, size_t errlen) {
    char msg[200] = "";
    code[0] = 0;
    field(b ? b->data : NULL, "code", code, codelen);
    field(b ? b->data : NULL, "message", msg, sizeof msg);
    int auth = auth_refusal(status, code, msg);
    const char *text = code_text(code);
    if (auth) snprintf(err, errlen, "Premiumize: sign in again");
    else if (text) snprintf(err, errlen, "Premiumize: %s (%s)", text, code);
    else if (msg[0]) snprintf(err, errlen, "Premiumize: %s", msg);
    else if (status) snprintf(err, errlen, "Premiumize answered HTTP %d", status);
    else snprintf(err, errlen, "could not reach Premiumize (check the console's internet connection)");
    return auth;
}

// One API call with the stored token; HTTP 429/5xx are tried again. Returns 200 when the answer is a success (body
// holds it), 401 when the token was refused, 0 when there is no answer, and another 4xx/5xx for any other error (err
// and code are set). Premiumize reports most errors with HTTP 200: those give 400.
static int pm_call(const char *method, const char *pathq, const char *form, sbuf *body, int *auth, char *code,
                   size_t codelen, char *err, size_t errlen) {
    char tok[256];
    if (code) code[0] = 0;
    if (auth) *auth = 0;
    if (cred_get(PROV_PM, tok, sizeof tok)) {
        snprintf(err, errlen, "not logged in to Premiumize");
        return 401;
    }
    char url[4096];
    snprintf(url, sizeof url, "%s%s", g_base, pathq);
    int status = 0;
    for (int attempt = 0; attempt < 4; attempt++) {
        pthread_mutex_lock(&g_rate_lock);
        int64_t wait = g_last_call_ms + PM_MIN_GAP_MS - plat_now_ms();
        if (wait > 0) plat_sleep_ms((int)wait);
        g_last_call_ms = plat_now_ms();
        pthread_mutex_unlock(&g_rate_lock);
        body->len = 0;
        if (body->data) body->data[0] = 0;
        status = net_request(method, url, tok, form, body, NULL, err, errlen);
        if (status != 429 && status < 500) break;
        plat_log("Premiumize did not answer (HTTP %d), trying again", status);
        plat_sleep_ms(1000 << attempt);
    }
    memset(tok, 0, sizeof tok);
    if (!status) return 0; // transport error, err set
    char st[16] = "";
    field(body->data, "status", st, sizeof st);
    if (status == 200 && !strcmp(st, "success")) return 200;
    if (auth) *auth = pm_error(status, body, code, codelen, err, errlen);
    else pm_error(status, body, code, codelen, err, errlen);
    if (status == 200) return auth ? 401 : 400;
    return status;
}

// ---------- the account ----------

// Validates the token with /api/account/info: 1 valid (user gets {"name","premium","premium_until"}), 0 refused, -1 error.
int pm_check_key(const char *key, sbuf *user, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    char url[512], code[64], name[128], st[16] = "";
    snprintf(url, sizeof url, "%s/api/account/info", g_base);
    int status = net_request("GET", url, key, NULL, &b, NULL, err, errlen), rc = -1;
    field(b.data, "status", st, sizeof st);
    if (status == 200 && !strcmp(st, "success") && field(b.data, "customer_id", name, sizeof name)) {
        long long until = json_num(json_find(b.data, "premium_until"), 0); // null for a free account
        sb_puts(user, "{\"name\":");
        sb_json_str(user, name);
        sb_printf(user, ",\"premium\":%s,\"premium_until\":%lld}", until > 0 ? "true" : "false", until);
        rc = 1;
    } else if (pm_error(status, &b, code, sizeof code, err, errlen)) rc = 0;
    else if (!err[0]) snprintf(err, errlen, "unexpected answer from Premiumize");
    sb_free(&b);
    return rc;
}

// ---------- lists ----------

// out gets {"ok":true,"id","name","parent_id","breadcrumbs":[{id,name}],"folders":[{id,name,created_at}],
// "files":[{id,name,size,mime_type,created_at}]}. Download links are not in it: a download asks for its own.
static int list_folder(const char *id, int search, sbuf *out, char *err, size_t errlen) {
    char pathq[2600], eid[2400] = "";
    url_encode(id, eid, sizeof eid);
    if (search) snprintf(pathq, sizeof pathq, "/api/folder/search?q=%s", eid);
    else snprintf(pathq, sizeof pathq, "/api/folder/list?includebreadcrumbs=true%s%s", id[0] ? "&id=" : "", id[0] ? eid : "");
    sbuf b;
    sb_init(&b);
    char code[64], v[256];
    int auth = 0;
    int status = pm_call("GET", pathq, NULL, &b, &auth, code, sizeof code, err, errlen);
    if (status != 200) {
        int out_status = auth ? 401 : status ? status : 502; // 0 (no answer) becomes 502
        sb_free(&b);
        return out_status;
    }
    sb_puts(out, "{\"ok\":true");
    field(b.data, "folder_id", v, sizeof v), put_str(out, "id", v, 1); // "{"ok":true" is already there
    field(b.data, "name", v, sizeof v), put_str(out, "name", v, 1);
    put_val(out, "parent_id", b.data);
    const char *content = json_find(b.data, "content");
    sb_puts(out, ",\"breadcrumbs\":[");
    int first = 1;
    for (const char *c = json_array_first(json_find(b.data, "breadcrumbs")); c; c = json_array_next(c)) {
        if (!first) sb_puts(out, ",");
        first = 0;
        sb_puts(out, "{");
        field(c, "id", v, sizeof v), put_str(out, "id", v, 0);
        field(c, "name", v, sizeof v), put_str(out, "name", v, 1);
        sb_puts(out, "}");
    }
    // Two passes over the folder's content: the folders first, then the files.
    for (int pass = 0; pass < 2; pass++) {
        sb_puts(out, pass ? ",\"files\":[" : "],\"folders\":[");
        first = 1;
        for (const char *c = json_array_first(content); c; c = json_array_next(c)) {
            char type[16] = "";
            field(c, "type", type, sizeof type);
            int is_folder = !strcmp(type, "folder");
            // pass 0 takes the folders, pass 1 the files; anything else in the list is left out
            if (is_folder != (pass == 0) || (!is_folder && strcmp(type, "file"))) continue;
            if (!first) sb_puts(out, ",");
            first = 0;
            sb_puts(out, "{");
            field(c, "id", v, sizeof v), put_str(out, "id", v, 0);
            field(c, "name", v, sizeof v), put_str(out, "name", v, 1);
            if (pass) { // a file
                put_val(out, "size", c);
                field(c, "mime_type", v, sizeof v), put_str(out, "mime_type", v, 1);
            }
            put_val(out, "created_at", c);
            put_val(out, "parent_id", c);
            field(c, "path", v, sizeof v), put_str(out, "path", v, 1);
            sb_puts(out, "}");
        }
        sb_puts(out, "]");
    }
    sb_puts(out, "}");
    sb_free(&b);
    return 200;
}

// out gets {"ok":true,"transfers":[{id,name,status,progress,message,folder_id,file_id,created_at}...]}.
static int list_transfers(sbuf *out, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    char code[64], v[256];
    int auth = 0;
    int status = pm_call("GET", "/api/transfer/list", NULL, &b, &auth, code, sizeof code, err, errlen);
    if (status != 200) {
        int out_status = auth ? 401 : status ? status : 502; // 0 (no answer) becomes 502
        sb_free(&b);
        return out_status;
    }
    sb_puts(out, "{\"ok\":true,\"transfers\":[");
    int first = 1;
    for (const char *t = json_array_first(json_find(b.data, "transfers")); t; t = json_array_next(t)) {
        if (!first) sb_puts(out, ",");
        first = 0;
        sb_puts(out, "{");
        field(t, "id", v, sizeof v), put_str(out, "id", v, 0);
        field(t, "name", v, sizeof v), put_str(out, "name", v, 1);
        field(t, "status", v, sizeof v), put_str(out, "status", v, 1);
        field(t, "message", v, sizeof v), put_str(out, "message", v, 1);
        put_val(out, "progress", t);
        put_val(out, "folder_id", t);
        put_val(out, "file_id", t);
        put_val(out, "created_at", t);
        sb_puts(out, "}");
    }
    sb_puts(out, "]}");
    sb_free(&b);
    return 200;
}

int pm_list(const char *what, const char *id, sbuf *out, char *err, size_t errlen) {
    if (!strcmp(what, "folder")) {
        if (id[0] && !is_id(id)) { // no id: the cloud's root
            snprintf(err, errlen, "bad folder id");
            return 400;
        }
        return list_folder(id, 0, out, err, errlen);
    }
    if (!strcmp(what, "search")) return list_folder(id, 1, out, err, errlen);
    if (!strcmp(what, "transfers")) return list_transfers(out, err, errlen);
    snprintf(err, errlen, "unknown list");
    return 404;
}

// ---------- links ----------

// Whether the code of an error means that asking again cannot help.
static int permanent_code(const char *code) {
    static const char *const codes[] = {"authentication_failed", "permission_denied", "not_found", "invalid_request",
                                        "service_unsupported", "permanent_error"};
    for (unsigned i = 0; i < sizeof codes / sizeof *codes; i++)
        if (!strcmp(code, codes[i])) return 1;
    return 0;
}

// A file in the cloud (by id) -> a fresh download link (+ file name).
int pm_file_link(const char *id, char *url, size_t urllen, char *name, size_t namelen, int *permanent, char *err,
                 size_t errlen) {
    *permanent = 0;
    url[0] = 0;
    if (!is_id(id)) {
        snprintf(err, errlen, "bad file id");
        *permanent = 1;
        return -1;
    }
    char pathq[512], eid[384];
    url_encode(id, eid, sizeof eid);
    snprintf(pathq, sizeof pathq, "/api/item/details?id=%s", eid);
    sbuf b;
    sb_init(&b);
    char code[64];
    int auth = 0;
    int status = pm_call("GET", pathq, NULL, &b, &auth, code, sizeof code, err, errlen);
    int ok = status == 200 && field(b.data, "link", url, urllen) && !strncmp(url, "http", 4);
    if (ok && name) field(b.data, "name", name, namelen);
    sb_free(&b);
    if (!ok) {
        url[0] = 0;
        if (!err[0]) snprintf(err, errlen, "Premiumize gave no download link for this file");
        *permanent = auth || permanent_code(code) || status == 200;
    }
    return ok ? 0 : -1;
}

// Asks Premiumize what a hoster link downloads. out (may be NULL) gets the answer's "content" entries:
// [{"path","size","link"}...]. Returns the HTTP status (200 = success).
static int directdl(const char *link, sbuf *out, char *code, size_t codelen, int *auth, char *err, size_t errlen) {
    size_t n = strlen(link) * 3 + 16;
    char *form = malloc(n);
    if (!form) {
        snprintf(err, errlen, "out of memory");
        return 500;
    }
    memcpy(form, "src=", 4);
    url_encode(link, form + 4, n - 4);
    sbuf b;
    sb_init(&b);
    int status = pm_call("POST", "/api/transfer/directdl", form, &b, auth, code, codelen, err, errlen);
    free(form);
    if (status == 200 && out) {
        const char *content = json_find(b.data, "content");
        sb_puts(out, "{\"ok\":true,\"content\":[");
        int first = 1;
        for (const char *c = json_array_first(content); c; c = json_array_next(c)) {
            if (!first) sb_puts(out, ",");
            first = 0;
            sb_puts(out, "{\"path\":");
            char v[1024];
            field(c, "path", v, sizeof v), sb_json_str(out, v);
            sb_printf(out, ",\"size\":%lld}", json_int(json_find(c, "size"), 0));
        }
        sb_puts(out, "]}");
    }
    sb_free(&b);
    return status;
}

// A hoster link -> what Premiumize would download for it (names and sizes: the page offers them one by one).
int pm_directdl(const char *link, sbuf *out, char *err, size_t errlen) {
    char code[64];
    int auth = 0;
    int status = directdl(link, out, code, sizeof code, &auth, err, errlen);
    return status == 200 ? 0 : status ? status : 502; // 401 when the token was refused
}

// The direct download link of entry idx (0-based; -1 = the first) of that answer, asked for again when the
// download starts (+ the file's name). Direct links are kept in memory only.
int pm_unlock(const char *link, long long idx, char *url, size_t urllen, char *name, size_t namelen, int *permanent,
              char *err, size_t errlen) {
    *permanent = 0;
    url[0] = 0;
    if (idx < 0) idx = 0;
    size_t n = strlen(link) * 3 + 16;
    char *form = malloc(n);
    if (!form) return -1;
    memcpy(form, "src=", 4);
    url_encode(link, form + 4, n - 4);
    sbuf b;
    sb_init(&b);
    char code[64], path[1024];
    int auth = 0;
    int status = pm_call("POST", "/api/transfer/directdl", form, &b, &auth, code, sizeof code, err, errlen);
    free(form);
    const char *c = status == 200 ? json_array_first(json_find(b.data, "content")) : NULL;
    for (long long i = 0; c && i < idx; i++) c = json_array_next(c);
    int ok = c && field(c, "link", url, urllen) && !strncmp(url, "http", 4);
    if (ok && name && field(c, "path", path, sizeof path)) {
        const char *base = strrchr(path, '/');
        snprintf(name, namelen, "%s", base ? base + 1 : path);
    }
    sb_free(&b);
    if (!ok) {
        url[0] = 0;
        if (!err[0]) snprintf(err, errlen, "Premiumize gave no download link for this file");
        *permanent = auth || permanent_code(code) || status == 200;
    }
    return ok ? 0 : -1;
}

// ---------- signing in with a device code ----------
// POST /token with response_type=device_code gives the codes; the user enters the code on premiumize.me/device
// (or scans it: the page takes the code as user_code) and approves; POST /token with grant_type=device_code then
// answers with the access token.

int pm_signin_start(sign_code *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    err[0] = 0;
    if (!pm_available()) {
        snprintf(err, errlen, "Premiumize is not available in this build (it needs the app's Premiumize client ID)");
        return -1;
    }
    char url[512], form[600], ecid[512], everify[400] = "";
    snprintf(url, sizeof url, "%s/token", g_base);
    url_encode(g_client_id, ecid, sizeof ecid);
    snprintf(form, sizeof form, "response_type=device_code&client_id=%s", ecid);
    sbuf b;
    sb_init(&b);
    int status = net_request("POST", url, NULL, form, &b, NULL, err, errlen);
    char error[64] = "";
    field(b.data, "error", error, sizeof error);
    int ok = !error[0] && field(b.data, "device_code", c->device_code, sizeof c->device_code) &&
             field(b.data, "user_code", c->user_code, sizeof c->user_code);
    if (ok) {
        // The QR code's address: Premiumize's own page, the code already filled in.
        field(b.data, "verification_uri", everify, sizeof everify);
        safe_device_url(everify, "www.premiumize.me premiumize.me", PM_DEVICE_PAGE, c->device_code, c->verify,
                        sizeof c->verify);
        int clean = 1;
        for (const char *p = c->user_code; *p; p++)
            if (!isalnum((unsigned char)*p) && *p != '-') clean = 0;
        if (clean) {
            url_encode(c->user_code, ecid, sizeof ecid);
            snprintf(c->verify + strlen(c->verify), sizeof c->verify - strlen(c->verify), "?user_code=%s", ecid);
        }
        c->expires_in = json_num(json_find(b.data, "expires_in"), 600);
        c->interval = (int)json_num(json_find(b.data, "interval"), 5);
    }
    sb_free(&b);
    if (ok) return 0;
    memset(c, 0, sizeof *c);
    if (!status) snprintf(err, errlen, "could not reach Premiumize (check the console's internet connection)");
    else if (!strcmp(error, "invalid_client") || !strcmp(error, "unauthorized_client"))
        snprintf(err, errlen, "Premiumize did not accept this app's sign-in");
    else if (status == 429) snprintf(err, errlen, "Premiumize is busy: try again in a minute");
    else snprintf(err, errlen, "Premiumize could not start the sign-in: try again");
    plat_log("sign-in: Premiumize gave no code (HTTP %d)", status);
    return -1;
}

int pm_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen) {
    err[0] = 0;
    size_t n = strlen(c->device_code) * 3 + strlen(g_client_id) * 3 + 96;
    char *form = malloc(n), ecid[512];
    if (!form) return POLL_NETWORK;
    url_encode(g_client_id, ecid, sizeof ecid);
    snprintf(form, n, "grant_type=device_code&code=");
    url_encode(c->device_code, form + strlen(form), n - strlen(form));
    snprintf(form + strlen(form), n - strlen(form), "&client_id=%s", ecid);
    char url[512];
    snprintf(url, sizeof url, "%s/token", g_base);
    sbuf b;
    sb_init(&b);
    int status = net_request("POST", url, NULL, form, &b, NULL, err, errlen);
    memset(form, 0, n); // it holds the device code
    free(form);
    char error[64] = "";
    field(b.data, "error", error, sizeof error);
    int r = POLL_ERROR;
    if (!status) r = POLL_NETWORK;
    else if (status >= 200 && status < 300 && field(b.data, "access_token", key, keylen)) r = POLL_OK;
    else if (status >= 500) r = POLL_NETWORK;
    else if (!strcmp(error, "authorization_pending")) r = POLL_PENDING;
    else if (!strcmp(error, "slow_down")) r = POLL_SLOW_DOWN;
    else if (!strcmp(error, "access_denied")) r = POLL_DENIED;
    else if (!strcmp(error, "invalid_grant") || !strcmp(error, "expired_token")) r = POLL_EXPIRED;
    else snprintf(err, errlen, "Premiumize stopped the sign-in: try again");
    if (r != POLL_OK) memset(key, 0, keylen);
    sb_free(&b);
    return r;
}
