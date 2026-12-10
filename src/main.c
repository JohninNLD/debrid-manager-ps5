// Debrid Manager for PS5: a web UI on port 8089 that browses TorBox, Real-Debrid and Premiumize and downloads
// to the console.
#include "app.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

// One HTTP request to 127.0.0.1:port; out gets the start of the answer. -1 = nothing listening.
static int local_http(int port, const char *req, char *out, size_t len) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) {
        close(s);
        return -1;
    }
    for (size_t at = 0, n = strlen(req); at < n;) { // poll() first: the console ignores O_NONBLOCK on sockets
        struct pollfd p = {s, POLLOUT, 0};
        ssize_t w = poll(&p, 1, 3000) > 0 ? send(s, req + at, n - at, 0) : -1;
        if (w <= 0) break;
        at += (size_t)w;
    }
    size_t got = 0;
    while (got + 1 < len) {
        struct pollfd p = {s, POLLIN, 0};
        ssize_t r = poll(&p, 1, 3000) > 0 ? recv(s, out + got, len - 1 - got, 0) : -1;
        if (r <= 0) break;
        got += (size_t)r;
    }
    out[got] = 0;
    close(s);
    return (int)got;
}

// Sleeps ms, unless a stop is asked for meanwhile (a newer copy is taking over). 0 = slept, 1 = stop.
static int sleep_unless_stopping(int ms) {
    for (int t = 0; t < ms && !httpd_stopped(); t += 100) plat_sleep_ms(ms - t < 100 ? ms - t : 100);
    return httpd_stopped();
}

// Versions before 1.1.1 listened on APP_LEGACY_PORT. If one of them still runs, two servers would work on the
// same queue and partial files: ask it to quit, wait until its port closes, then give its downloads time to stop
// and save their state (its shutdown waits up to 10 s for them). Only a server that says it is TorBox for PS5
// (its /api/status) is asked; any other app on that port just sees one GET.
static void stop_legacy_server(int own_port) {
    int port = APP_LEGACY_PORT, settle_ms = 11000;
#ifndef __PROSPERO__
    const char *env = getenv("TORBOX_LEGACY_PORT"); // tests; 0 = don't look
    if (env) port = atoi(env);
    env = getenv("TORBOX_LEGACY_SETTLE_MS");
    if (env) settle_ms = atoi(env);
#endif
    if (port <= 0 || port == own_port) return;
    static char buf[8192];
    if (local_http(port, "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", buf, sizeof buf) <= 0)
        return;
    if (!strstr(buf, "\"providers\"") || !strstr(buf, "\"default_folder\"") || !strstr(buf, "\"title\":\"TorBox\""))
        return; // not a TorBox for PS5 server
    plat_log("an older TorBox server answers on port %d: stopping it", port);
    local_http(port,
               "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1\r\nX-TorBox-PS5: 1\r\nContent-Length: 0\r\n"
               "Connection: close\r\n\r\n",
               buf, sizeof buf);
    for (int i = 0; i < 100; i++) {
        if (local_http(port, "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", buf,
                       sizeof buf) < 0)
            break;
        if (sleep_unless_stopping(100)) return; // a newer copy is taking over
    }
    if (sleep_unless_stopping(settle_ms)) return;
    plat_log("older server on port %d stopped", port);
}

// ---------- one copy at a time ----------
// The lock file holds the running copy's pid. A flock() lock is released by the system when its process ends,
// however it ends, so a crash never leaves it stuck. A new copy asks the old one to stop (SIGTERM: it saves the
// state of its downloads first), waits for the lock and takes over: sending the payload again replaces the
// running server, and its downloads continue in the new copy.
#define LOCK_CANT_OPEN -2

static int take_lock(void) {
    char path[600];
    snprintf(path, sizeof path, "%s/server.lock", plat_app_dir());
    int fd = open(path, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return LOCK_CANT_OPEN;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        char buf[16] = {0};
        int pid = pread(fd, buf, sizeof buf - 1, 0) > 0 ? atoi(buf) : 0;
        if (pid > 1 && pid != getpid()) {
            plat_log("replacing the running copy (pid %d)", pid);
            kill(pid, SIGTERM);
        }
        int waited = 0;
        while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (httpd_stopped() || waited >= 15000) { // it was asked to stop itself, or 15 s: the old one did not stop
                close(fd);
                return -1;
            }
            plat_sleep_ms(100);
            waited += 100;
        }
    }
    char buf[16];
    int n = snprintf(buf, sizeof buf, "%d\n", (int)getpid());
    if (ftruncate(fd, 0) == 0) {
        if (pwrite(fd, buf, (size_t)n, 0) < 0) { /* the lock is what counts */ }
    }
    return fd; // kept open: closing it would release the lock
}

int debrid_main(void) {
    plat_init();
    tb_init();
    rd_init();
    pm_init();
    update_init();
    plat_log("%s %s (%s) starting, data in %s", APP_NAME, APP_VERSION, plat_mode(), plat_app_dir());
    plat_set_process_name("DebridManager.elf");
    httpd_init_signals();
    int port = APP_PORT;
    const char *env = getenv("TORBOX_PORT");
    if (env && atoi(env) > 0) port = atoi(env);
    // One copy at a time: this copy replaces an older one of this version (which saves its downloads' state on
    // the way out) before anything of this copy is loaded or started.
    int lock = take_lock();
    if (lock == LOCK_CANT_OPEN) {
        plat_notify(APP_NAME ": cannot open %s/server.lock", plat_app_dir());
        return 1;
    }
    if (lock < 0) {
        plat_notify(APP_NAME ": another copy is running and would not stop");
        return 1;
    }
    int lfd = -1;
    for (int i = 0; i < APP_PORT_TRIES && lfd < 0; i++) lfd = httpd_listen(port + i); // another program may use it
    if (lfd >= 0) port = httpd_port();
    if (lfd < 0) {
        plat_notify(APP_NAME ": ports %d to %d are all busy", port, port + APP_PORT_TRIES - 1);
        return 1;
    }
    stop_legacy_server(port); // before the queue is loaded; connections wait in the listen backlog meanwhile
    if (httpd_stopped()) { // asked to stop while it waited: a newer copy is taking over, and nothing was loaded yet
        close(lfd);
        close(lock);
        plat_log("stopped before anything was started: a newer copy takes over");
        return 0;
    }
    stream_init();
    dl_init(3);
    char ip[64];
    plat_local_ip(ip, sizeof ip);
    plat_notify(APP_NAME ": open http://%s:%d in a browser", ip, port);
    tile_install(port); // the app on the home screen, pointing at the port in use
    httpd_run(lfd);
    dl_shutdown();
    plat_notify(APP_NAME ": server stopped");
    char path[600];
    snprintf(path, sizeof path, "%s/server.lock", plat_app_dir());
    (void)ftruncate(lock, 0); // no pid left behind for anything to act on
    close(lock); // releases the lock: a waiting new copy takes over now
    return 0;
}

int main(void) { return debrid_main(); }
