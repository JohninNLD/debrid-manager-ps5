// Minimal HTTP/1.1 server: one short-lived thread per connection, "Connection: close".
// Every socket wait goes through poll(): the console ignores O_NONBLOCK/FIONBIO on sockets.
#include "app.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CONNS 24
#define MAX_HEADER 16384
#define MAX_BODY (256 * 1024)

static volatile int g_stop;
static int g_conns;
static pthread_mutex_t g_conn_lock = PTHREAD_MUTEX_INITIALIZER;

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static int wait_fd(int fd, short ev, int ms) {
    struct pollfd p = {fd, ev, 0};
    int r;
    do r = poll(&p, 1, ms);
    while (r < 0 && errno == EINTR);
    return r;
}

int http_send_raw(int fd, const void *data, size_t len);
static int send_all(int fd, const void *data, size_t len) { return http_send_raw(fd, data, len); }

int http_send_raw(int fd, const void *data, size_t len) {
    const char *p = data;
    while (len) {
        if (wait_fd(fd, POLLOUT, 30000) <= 0) return -1;
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -1;
        }
        p += n, len -= n;
    }
    return 0;
}

static const char *status_text(int s) {
    switch (s) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 206: return "Partial Content";
    case 416: return "Range Not Satisfiable";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 507: return "Insufficient Storage";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    default: return "Status";
    }
}

void http_send(int fd, int status, const char *ctype, const void *body, size_t len, const char *extra) {
    char head[1024];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n%s\r\n",
                     status, status_text(status), ctype, len, extra ? extra : "");
    if (send_all(fd, head, n) == 0 && len) send_all(fd, body, len);
}

void http_send_json(int fd, int status, const sbuf *b) {
    http_send(fd, status, "application/json; charset=utf-8", b->data ? b->data : "{}", b->data ? b->len : 2, NULL);
}

static void handle(int fd) {
    char *head = malloc(MAX_HEADER + 1);
    http_req req;
    memset(&req, 0, sizeof req);
    req.fd = fd;
    size_t got = 0;
    char *end = NULL;
    while (head && got < MAX_HEADER) {
        if (wait_fd(fd, POLLIN, 15000) <= 0) goto out;
        ssize_t n = recv(fd, head + got, MAX_HEADER - got, 0);
        if (n <= 0) goto out;
        got += n;
        head[got] = 0;
        if ((end = strstr(head, "\r\n\r\n"))) break;
    }
    if (!end) {
        if (head) http_send(fd, 400, "text/plain", "bad request", 11, NULL);
        goto out;
    }
    *end = 0;
    char *body_start = end + 4;
    size_t body_have = got - (body_start - head);
    // request line
    char target[sizeof req.path + sizeof req.query];
    if (sscanf(head, "%7s %5119s", req.method, target) != 2) {
        http_send(fd, 400, "text/plain", "bad request", 11, NULL);
        goto out;
    }
    char *q = strchr(target, '?');
    if (q) {
        *q = 0;
        snprintf(req.query, sizeof req.query, "%s", q + 1);
    }
    snprintf(req.path, sizeof req.path, "%s", target);
    size_t clen = 0;
    for (char *line = strstr(head, "\r\n"); line; line = strstr(line + 2, "\r\n")) {
        char *h = line + 2;
        if (!strncasecmp(h, "Content-Length:", 15)) clen = strtoul(h + 15, NULL, 10);
        // The old name is accepted too: a page left open across the update still sends it.
        else if (!strncasecmp(h, "X-Debrid-Manager:", 17) || !strncasecmp(h, "X-TorBox-PS5:", 13)) req.has_app_header = 1;
        else if (!strncasecmp(h, "Range:", 6)) {
            const char *v = h + 6;
            while (*v == ' ' || *v == '\t') v++;
            size_t n = strcspn(v, "\r\n");
            if (n >= sizeof req.range) n = sizeof req.range - 1;
            memcpy(req.range, v, n);
            req.range[n] = 0;
        }
    }
    if (clen > MAX_BODY) {
        http_send(fd, 413, "text/plain", "too large", 9, NULL);
        goto out;
    }
    req.body = calloc(1, clen + 1);
    if (!req.body) goto out;
    memcpy(req.body, body_start, body_have < clen ? body_have : clen);
    size_t blen = body_have < clen ? body_have : clen;
    while (blen < clen) {
        if (wait_fd(fd, POLLIN, 15000) <= 0) goto out;
        ssize_t n = recv(fd, req.body + blen, clen - blen, 0);
        if (n <= 0) goto out;
        blen += n;
    }
    req.body_len = blen;
    api_handle(&req);
out:
    if (req.body) {
        memset(req.body, 0, req.body_len); // may hold the API key
        free(req.body);
    }
    if (head) {
        memset(head, 0, MAX_HEADER + 1);
        free(head);
    }
}

static void *conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    handle(fd);
    shutdown(fd, SHUT_WR);
    // Drain briefly so the client gets the whole answer before the close.
    char tmp[512];
    for (int i = 0; i < 4 && wait_fd(fd, POLLIN, 200) > 0 && recv(fd, tmp, sizeof tmp, 0) > 0; i++) {}
    close(fd);
    pthread_mutex_lock(&g_conn_lock);
    g_conns--;
    pthread_mutex_unlock(&g_conn_lock);
    return NULL;
}

static volatile int g_resumed; // SIGCONT: the console resumed (rest mode)
static unsigned g_wakes;      // how often the server reopened its socket after a rest mode
static int g_port = APP_PORT;

// A handler may only set a flag; the loops do the actual work.
static void on_stop(int sig) {
    (void)sig;
    g_stop = 1;
}

static void on_resume(int sig) {
    (void)sig;
    g_resumed = 1;
}

static void catch_signal(int sig, void (*handler)(int)) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, NULL); // the signal also cuts short a wait in progress, so a stop is noticed at once
}

// SIGTERM/SIGINT ask for a stop (the loop then ends and the downloads save their state); SIGCONT says the
// console resumed. Called at start-up, so a stop is noticed from the first moment.
void httpd_init_signals(void) {
    signal(SIGPIPE, SIG_IGN); // a browser that hangs up mid-answer must not end the process
    catch_signal(SIGTERM, on_stop);
    catch_signal(SIGINT, on_stop);
    catch_signal(SIGCONT, on_resume);
}

int httpd_listen(int port) {
    signal(SIGPIPE, SIG_IGN); // a browser that hangs up mid-answer must not end the process
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 32)) {
        plat_log("cannot listen on port %d: %s", port, strerror(errno));
        close(s);
        return -1;
    }
    plat_log("listening on port %d", port);
    g_port = port;
    return s;
}

// Waits up to ms for a connection. 1 = one is waiting, 0 = the time passed, -1 = a stop was asked for,
// -2 = the socket is dead.
static int wait_visitor(int s, int ms) {
    struct pollfd p = {s, POLLIN, 0};
    int r;
    do r = poll(&p, 1, ms);
    while (r < 0 && errno == EINTR); // a signal: asked again below
    if (g_stop) return -1;
    if (r < 0 || (r > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)))) return -2;
    return r > 0 && (p.revents & POLLIN) ? 1 : 0;
}

int httpd_run(int listen_fd) {
    int one = 1, s = listen_fd;
    g_wakes = 0, g_resumed = 0;
    // Rest mode: the process keeps running, but the system closes the listening socket (without an error) and
    // the network goes away until the console wakes. Two signs of a wake-up, either one is enough: SIGCONT, and
    // the console's address having changed (it disappears into rest mode and comes back on waking).
    char addr[INET_ADDRSTRLEN] = "", shown[INET_ADDRSTRLEN] = "";
    plat_local_ipv4(addr, sizeof addr);
    memcpy(shown, addr, sizeof shown);
    int64_t reopen_ms = 0, last_check_ms = 0; // reopen_ms: when to open the socket again, 0 = not planned yet
    int failures = 0;                         // accept() calls in a row that gave nothing
    while (!g_stop) {
        int ready = s >= 0 ? wait_visitor(s, 500) : 0; // while there is no socket, this is just the loop's tick
        if (g_stop) break;
        dl_maintenance();
#ifndef __PROSPERO__
        const char *kill_file = getenv("DEBRID_TEST_KILL_SOCKET_FILE"); // tests: the system kills the socket
        if (s >= 0 && kill_file && !access(kill_file, F_OK)) {
            int dead = open("/dev/null", O_RDONLY); // the descriptor stays, and is no socket any more
            dup2(dead, s);
            close(dead);
            unlink(kill_file);
        }
#endif
        if (s < 0) plat_sleep_ms(500);
        else if (ready > 0) {
            int c = accept(s, NULL, NULL);
            if (c >= 0) failures = 0;
            else if (errno != EINTR) {
                failures++;
                plat_sleep_ms(100); // a socket that only ever fails must not become a busy loop
            }
            if (c >= 0) {
                setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                pthread_mutex_lock(&g_conn_lock);
                int busy = g_conns >= MAX_CONNS;
                if (!busy) g_conns++;
                pthread_mutex_unlock(&g_conn_lock);
                if (busy || plat_start_thread(conn_thread, (void *)(intptr_t)c)) {
                    if (!busy) {
                        pthread_mutex_lock(&g_conn_lock);
                        g_conns--;
                        pthread_mutex_unlock(&g_conn_lock);
                    }
                    http_send(c, 500, "text/plain", "busy", 4, NULL);
                    close(c);
                }
            }
        }
        // The system can also kill the socket with no wake-up to go by (it happened on the console): without this the
        // loop would spin on it forever and the page would never answer again.
        if (s >= 0 && (ready == -2 || failures >= 10)) {
            plat_log("the page's socket stopped working: opening it again");
            close(s);
            s = -1;
            reopen_ms = 0;
            failures = 0;
        }
        // Once a second: the address, and whether the console resumed.
        int64_t now = plat_now_ms();
        int woke = g_resumed;
        g_resumed = 0;
        if (now - last_check_ms >= 1000) {
            last_check_ms = now;
            char was[INET_ADDRSTRLEN];
            memcpy(was, addr, sizeof was);
            plat_local_ipv4(addr, sizeof addr);
            if (strcmp(was, addr) != 0) {
                plat_log("network address '%s' -> '%s'", was, addr);
                woke = 1;
            }
        }
        if (woke && s >= 0) {
            plat_log("the console woke up: closing the page's socket until the network is back");
            close(s);
            s = -1;
            reopen_ms = 0;
            g_wakes++;
        }
        // Open again 2 s after the console has an address (the network needs a moment after waking); if that
        // fails (the port is busy), try again every 10 s.
        if (s < 0 && addr[0]) {
            if (!reopen_ms) reopen_ms = now + 2000;
            else if (now >= reopen_ms) {
                s = httpd_listen(g_port);
                reopen_ms = s >= 0 ? 0 : now + 10000;
                if (s >= 0 && strcmp(shown, addr) != 0) { // a new address: say where the page is now
                    plat_notify(APP_NAME " is still running: http://%s:%d", addr, g_port);
                    memcpy(shown, addr, sizeof shown);
                }
            }
        }
    }
    if (s >= 0) close(s);
    for (int i = 0; i < 50 && g_conns; i++) plat_sleep_ms(100);
    return 0;
}

void httpd_stop(void) { g_stop = 1; }
int httpd_stopped(void) { return g_stop; }
unsigned httpd_wakes(void) { return g_wakes; }
int httpd_port(void) { return g_port; }
