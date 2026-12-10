// TorBox REST client (https://api.torbox.app/v1/api).
#include "app.h"

#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static char g_api_base[256];

void tb_init(void) {
    const char *base = getenv("TORBOX_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_api_base, sizeof g_api_base, "%s", base ? base : "https://api.torbox.app/v1/api");
}

int tb_get(const char *path_and_query, const char *key, sbuf *body, char *err, size_t errlen) {
    char url[2048];
    snprintf(url, sizeof url, "%s/%s", g_api_base, path_and_query);
    int status = net_request("GET", url, key, NULL, body, NULL, err, errlen);
    memset(url, 0, sizeof url); // may hold the key (requestdl)
    return status;
}

// Puts TorBox's "detail" (or "error") of a failed response into err.
static void api_error(const sbuf *b, int status, char *err, size_t errlen) {
    char detail[300] = "", code[64] = "";
    if (b->data) {
        json_string(json_find(b->data, "detail"), detail, sizeof detail);
        json_string(json_find(b->data, "error"), code, sizeof code);
    }
    if (detail[0]) snprintf(err, errlen, "%s%s%s", detail, code[0] ? " " : "", code);
    else snprintf(err, errlen, "TorBox answered HTTP %d", status);
}

int tb_check_key(const char *key, sbuf *user, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    int status = tb_get("user/me", key, &b, err, errlen);
    int rc = -1;
    if (status == 200 && b.data && json_bool(json_find(b.data, "success")) == 1) {
        const char *d = json_find(b.data, "data");
        char email[200] = "", expires[64] = "";
        json_string(json_find(d, "email"), email, sizeof email);
        json_string(json_find(d, "premium_expires_at"), expires, sizeof expires);
        sb_puts(user, "{\"name\":");
        sb_json_str(user, email);
        sb_printf(user, ",\"plan\":%lld,\"expires\":", json_int(json_find(d, "plan"), -1));
        sb_json_str(user, expires);
        sb_puts(user, "}");
        rc = 1;
    } else if (status) {
        api_error(&b, status, err, errlen);
        rc = status == 401 || status == 403 ? 0 : -1;
    }
    sb_free(&b);
    return rc;
}

int tb_request_link(const char *kind, long long item_id, long long file_id, char *url, size_t urllen, char *err,
                    size_t errlen) {
    char key[256];
    if (cred_get(PROV_TORBOX, key, sizeof key)) {
        snprintf(err, errlen, "not logged in to TorBox");
        return -1;
    }
    const char *idname = !strcmp(kind, "torrents") ? "torrent_id" : !strcmp(kind, "webdl") ? "web_id" : "usenet_id";
    char q[600], ekey[400];
    url_encode(key, ekey, sizeof ekey);
    if (file_id >= 0)
        snprintf(q, sizeof q, "%s/requestdl?token=%s&%s=%lld&file_id=%lld&redirect=false&zip_link=false", kind, ekey,
                 idname, item_id, file_id);
    else snprintf(q, sizeof q, "%s/requestdl?token=%s&%s=%lld&zip_link=true", kind, ekey, idname, item_id);
    sbuf b;
    sb_init(&b);
    int status = tb_get(q, key, &b, err, errlen);
    memset(key, 0, sizeof key), memset(ekey, 0, sizeof ekey), memset(q, 0, sizeof q);
    int rc = -1;
    if (status == 200 && b.data && json_bool(json_find(b.data, "success")) == 1 &&
        !json_string(json_find(b.data, "data"), url, urllen) && !strncmp(url, "http", 4))
        rc = 0;
    else if (status) {
        api_error(&b, status, err, errlen);
        plat_log("torbox requestdl (%s id=%lld file=%lld): HTTP %d %s", kind, item_id, file_id, status, err);
    }
    sb_free(&b);
    return rc;
}

// ---------- signing in with a device code ----------
// TorBox's device code flow: GET user/auth/device/start, then POST user/auth/device/token until the user has
// approved the code on torbox.app. The answer to the second call is the account's API key.

int tb_signin_start(sign_code *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    sbuf b;
    sb_init(&b);
    err[0] = 0;
    int status = tb_get("user/auth/device/start?app=DebridManager", NULL, &b, err, errlen);
    const char *d = b.data ? json_find(b.data, "data") : NULL;
    char verify[400] = "";
    int ok = status == 200 && d && json_bool(json_find(b.data, "success")) == 1 &&
             !json_string(json_find(d, "device_code"), c->device_code, sizeof c->device_code) &&
             !json_string(json_find(d, "code"), c->user_code, sizeof c->user_code) && c->device_code[0] &&
             c->user_code[0];
    if (ok) {
        // The page with the code already filled in, when TorBox's answer is its own page without the device code.
        json_string(json_find(d, "verification_url_complete"), verify, sizeof verify);
        safe_device_url(verify, "torbox.app tor.box", "https://tor.box/link", c->device_code, c->verify, sizeof c->verify);
        c->expires_in = json_num(json_find(d, "expires_in"), 600);
        c->interval = (int)json_num(json_find(d, "interval"), 5);
    }
    sb_free(&b);
    if (ok) return 0;
    memset(c, 0, sizeof *c);
    if (!status) snprintf(err, errlen, "could not reach TorBox (check the console's internet connection)");
    else if (status == 429) snprintf(err, errlen, "TorBox is busy: try again in a minute");
    else snprintf(err, errlen, "TorBox could not start the sign-in: try again");
    plat_log("sign-in: TorBox gave no code (HTTP %d)", status);
    return -1;
}

int tb_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen) {
    sbuf b, req;
    sb_init(&b);
    sb_init(&req);
    sb_puts(&req, "{\"device_code\":");
    sb_json_str(&req, c->device_code);
    sb_puts(&req, "}");
    char url[2048];
    snprintf(url, sizeof url, "%s/user/auth/device/token", g_api_base);
    err[0] = 0;
    int status = net_json(url, req.data, &b, err, errlen);
    if (req.data) memset(req.data, 0, req.len); // it holds the device code
    sb_free(&req);
    int r = POLL_ERROR;
    char error[64] = "";
    if (!status) r = POLL_NETWORK;
    else {
        if (b.data) json_string(json_find(b.data, "error"), error, sizeof error);
        for (char *e = error; *e; e++) *e = (char)tolower((unsigned char)*e); // TorBox's codes are upper case
        const char *d = b.data ? json_find(b.data, "data") : NULL;
        if (status == 200 && json_bool(json_find(b.data, "success")) == 1 && !error[0]) {
            // Where the key sits in "data" is not documented: a string, or an object with a token field.
            static const char *const fields[] = {"access_token", "token", "api_key", "apikey", "key"};
            int have = d && *d == '"' && !json_string(d, key, keylen) && key[0];
            for (unsigned i = 0; d && *d == '{' && !have && i < sizeof fields / sizeof *fields; i++)
                have = !json_string(json_find(d, fields[i]), key, keylen) && key[0];
            if (have) r = POLL_OK;
            else snprintf(err, errlen, "TorBox approved the sign-in, but its answer holds no key");
        } else if (status == 429) r = POLL_SLOW_DOWN;
        else if (status >= 500) r = POLL_NETWORK;
        else if (!strcmp(error, "device_code_not_used")) r = POLL_PENDING;
        else if (status == 404 || !strcmp(error, "item_not_found")) r = POLL_EXPIRED;
        else if (!strcmp(error, "device_code_used")) snprintf(err, errlen, "this code was already used: start again");
        else if (!strcmp(error, "access_denied")) r = POLL_DENIED;
        else snprintf(err, errlen, "TorBox stopped the sign-in: try again");
    }
    if (r != POLL_OK) memset(key, 0, keylen);
    sb_free(&b);
    return r;
}
