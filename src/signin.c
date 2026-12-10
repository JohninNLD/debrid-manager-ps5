// Signing in with a device code: the only way an account is added to this console.
//
// The console asks the service for a code and the page shows it (as text and as a QR code). The user enters or
// scans it on the service's site and approves it; the console asks the service every few seconds until it hands
// out the key or token, which is stored on the console as before. Nothing is typed on the console: there is no
// API key to paste any more. What each service answers is in torbox.c, realdebrid.c and premiumize.c.
//
// The device code is a secret (whoever holds it is signed in once the user approves): it stays in the console's
// memory, is never logged and never sent to the browser. The user code is shown, never logged.
#include "app.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SILENT_POLLS 6 // polls in a row without an answer before the sign-in gives up
#define MAX_INTERVAL_MS 60000

typedef struct {
    int run;     // the sign-in that counts: a cancel or a new start moves it, so a worker that is late drops its result
    int running; // a worker is on run
    int phase;   // SIGN_...
    char user_code[64], verify[400], message[200];
} slot;

static slot g_slot[PROV_COUNT]; // under g_lock
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
// Held by a worker while it checks that its sign-in still counts and stores the key, and by a cancel or a logout
// before that: a cancel that lands first stops the store. (Always taken before g_lock.)
static pthread_mutex_t g_save_lock = PTHREAD_MUTEX_INITIALIZER;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

int signin_available(int p) { return p >= 0 && p < PROV_COUNT && (p != PROV_PM || pm_available()); }

// Waits ms in short steps. 0 when the sign-in was cancelled meanwhile.
static int wait_ms(int p, int run, int ms) {
    for (int waited = 0; waited < ms;) {
        pthread_mutex_lock(&g_lock);
        int cancelled = g_slot[p].run != run;
        pthread_mutex_unlock(&g_lock);
        if (cancelled) return 0;
        int step = ms - waited < 250 ? ms - waited : 250;
        plat_sleep_ms(step);
        waited += step;
    }
    return 1;
}

// Sets what the page shows; 0 when the sign-in was cancelled and a newer one (or none) counts.
static int set_phase(int p, int run, int phase, const char *user_code, const char *verify, const char *message) {
    pthread_mutex_lock(&g_lock);
    slot *s = &g_slot[p];
    int current = s->run == run;
    if (current) {
        s->phase = phase;
        snprintf(s->user_code, sizeof s->user_code, "%s", user_code ? user_code : "");
        snprintf(s->verify, sizeof s->verify, "%s", verify ? verify : "");
        snprintf(s->message, sizeof s->message, "%s", message ? message : "");
        if (phase != SIGN_STARTING && phase != SIGN_WAITING) s->running = 0;
    }
    pthread_mutex_unlock(&g_lock);
    return current;
}

static int interval_ms_of(const sign_code *c) {
#ifndef __PROSPERO__
    const char *env = getenv("DEBRID_SIGNIN_INTERVAL_MS"); // host tests: poll faster than the services ask
    if (env && atoi(env) >= 100) return atoi(env);
#endif
    return clampi(c->interval, 1, 60) * 1000;
}

static void *sign_worker(void *arg) { // arg: the provider and the number of the sign-in it works for
    int p = (int)((intptr_t)arg & 15), run = (int)((intptr_t)arg >> 4);
    const char *title = providers[p].title;
    sign_code c;
    char err[300] = "", key[256] = "";
    memset(&c, 0, sizeof c);
    int r = p == PROV_TORBOX ? tb_signin_start(&c, err, sizeof err)
             : p == PROV_RD  ? rd_signin_start(&c, err, sizeof err)
                             : pm_signin_start(&c, err, sizeof err);
    if (r) {
        plat_log("sign-in: %s could not start (%s)", title, err);
        set_phase(p, run, SIGN_FAILED, "", "", err);
        memset(&c, 0, sizeof c);
        return NULL;
    }
    if (!set_phase(p, run, SIGN_WAITING, c.user_code, c.verify, "")) {
        memset(&c, 0, sizeof c); // cancelled: drop the codes
        return NULL;
    }
    plat_log("sign-in: %s is waiting for the code to be approved", title);
    int interval_ms = interval_ms_of(&c), silent = 0;
    int64_t deadline_ms = plat_now_ms() + (int64_t)clampi((int)c.expires_in, 30, 3600) * 1000;
    for (;;) {
        if (!wait_ms(p, run, interval_ms)) goto cancelled;
        err[0] = 0;
        r = p == PROV_RD ? rd_signin_poll(&c, err, sizeof err)
            : p == PROV_TORBOX ? tb_signin_poll(&c, key, sizeof key, err, sizeof err)
                               : pm_signin_poll(&c, key, sizeof key, err, sizeof err);
        if (r == POLL_OK) break;
        if (r == POLL_SLOW_DOWN) interval_ms = clampi(interval_ms + 5000, 0, MAX_INTERVAL_MS); // the service asks for more time between polls
        if (r == POLL_PENDING || r == POLL_SLOW_DOWN) silent = 0;
        if (r == POLL_NETWORK && ++silent >= MAX_SILENT_POLLS) {
            snprintf(err, sizeof err, "could not reach %s (check the console's internet connection)", title);
            break;
        }
        if (r == POLL_DENIED) {
            snprintf(err, sizeof err, "the sign-in was declined on %s", title);
            break;
        }
        if (r == POLL_EXPIRED || plat_now_ms() + interval_ms > deadline_ms) {
            snprintf(err, sizeof err, "the code expired: try again");
            break;
        }
        if (r == POLL_ERROR) break; // err says why
    }
    if (r != POLL_OK) {
        if (!err[0]) snprintf(err, sizeof err, "%s stopped the sign-in: try again", title);
        plat_log("sign-in: %s ended (%s)", title, err);
        set_phase(p, run, SIGN_FAILED, "", "", err);
        memset(&c, 0, sizeof c), memset(key, 0, sizeof key);
        return NULL;
    }
    pthread_mutex_lock(&g_save_lock);
    pthread_mutex_lock(&g_lock);
    int still = g_slot[p].run == run;
    pthread_mutex_unlock(&g_lock);
    int failed = -1; // both give 0 when the key is stored
    if (still) failed = p == PROV_RD ? rd_signin_save(&c) : cred_set(p, key);
    pthread_mutex_unlock(&g_save_lock);
    if (!still) goto cancelled;
    plat_log("sign-in: %s signed in (%s)", title, failed ? "NOT saved" : "saved");
    set_phase(p, run, SIGN_IDLE, "", "", failed ? "signed in, but the key could not be saved: is /data writable?" : "");
    memset(&c, 0, sizeof c), memset(key, 0, sizeof key);
    return NULL;
cancelled:
    memset(&c, 0, sizeof c), memset(key, 0, sizeof key);
    plat_log("sign-in: %s cancelled", title);
    return NULL;
}

int signin_start(int p) {
    if (!signin_available(p)) return -2;
    pthread_mutex_lock(&g_save_lock); // a store under way finishes first
    pthread_mutex_lock(&g_lock);
    if (g_slot[p].running) {
        pthread_mutex_unlock(&g_lock);
        pthread_mutex_unlock(&g_save_lock);
        return -1;
    }
    slot *s = &g_slot[p];
    if (++s->run <= 0) s->run = 1;
    int run = s->run;
    s->running = 1;
    s->phase = SIGN_STARTING;
    s->user_code[0] = s->verify[0] = s->message[0] = 0;
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_unlock(&g_save_lock);
    plat_log("sign-in: %s started", providers[p].title);
    if (plat_start_thread(sign_worker, (void *)(intptr_t)(p | (run << 4)))) {
        set_phase(p, run, SIGN_FAILED, "", "", "could not start signing in");
        return -1;
    }
    return 0;
}

void signin_cancel(int p) {
    if (p < 0 || p >= PROV_COUNT) return;
    pthread_mutex_lock(&g_save_lock); // a store that did not begin yet never starts
    pthread_mutex_lock(&g_lock);
    slot *s = &g_slot[p];
    int was_running = s->running;
    if (++s->run <= 0) s->run = 1;
    s->running = 0;
    s->phase = SIGN_IDLE;
    s->user_code[0] = s->verify[0] = s->message[0] = 0;
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_unlock(&g_save_lock);
    if (was_running) plat_log("sign-in: %s cancelled", providers[p].title);
}

void signin_json(int p, sbuf *out) {
    static const char *const names[] = {"idle", "starting", "waiting", "failed"};
    if (p < 0 || p >= PROV_COUNT) {
        sb_puts(out, "{\"ok\":false,\"error\":\"unknown provider\"}");
        return;
    }
    char key[256];
    int logged = cred_get(p, key, sizeof key) == 0;
    memset(key, 0, sizeof key);
    pthread_mutex_lock(&g_lock);
    slot s = g_slot[p];
    pthread_mutex_unlock(&g_lock);
    sb_printf(out, "{\"ok\":true,\"provider\":\"%s\",\"phase\":\"%s\",\"user_code\":", providers[p].id,
              names[s.phase]);
    sb_json_str(out, s.user_code);
    sb_puts(out, ",\"verification_url\":");
    sb_json_str(out, s.verify);
    sb_puts(out, ",\"message\":");
    sb_json_str(out, s.message);
    sb_printf(out, ",\"available\":%s,\"logged_in\":%s}", signin_available(p) ? "true" : "false",
              logged ? "true" : "false");
}
