/* Banker's algorithm backend. Serves index.html and answers /safety and /request. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
typedef int socklen_t;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <signal.h>
typedef int SOCKET;
#define CLOSESOCK close
#endif

#define MAXP 8
#define MAXR 5
#define PORT 8080

typedef struct {
    int n, m;
    int avail[MAXR], alloc[MAXP][MAXR], max[MAXP][MAXR];
} State;

typedef struct {
    int safe, count, seq[MAXP];
    int steps, proc[MAXP * MAXP], ok[MAXP * MAXP];
} Result;

/* ---------- Banker's algorithm ---------- */

static int fits(const State *s, int p, const int *work) {
    for (int j = 0; j < s->m; j++)
        if (s->max[p][j] - s->alloc[p][j] > work[j]) return 0;
    return 1;
}

/* Safety algorithm. Records every process checked so the page can animate it. */
static Result safety(const State *s) {
    Result r = {0};
    int work[MAXR], finish[MAXP] = {0}, p = 0, fails = 0;
    memcpy(work, s->avail, sizeof work);

    while (r.count < s->n && fails < s->n - r.count) {
        while (finish[p]) p = (p + 1) % s->n;
        int ok = fits(s, p, work);
        r.proc[r.steps] = p;
        r.ok[r.steps++] = ok;
        if (ok) {
            for (int j = 0; j < s->m; j++) work[j] += s->alloc[p][j];
            finish[p] = 1;
            r.seq[r.count++] = p;
            fails = 0;
        } else {
            fails++;
        }
        p = (p + 1) % s->n;
    }
    r.safe = r.count == s->n;
    return r;
}

/* Resource-request algorithm. s is a copy, so nothing needs rolling back. */
static const char *request(State s, int p, const int *req, Result *out) {
    for (int j = 0; j < s.m; j++)
        if (req[j] > s.max[p][j] - s.alloc[p][j]) return "over_need";
    for (int j = 0; j < s.m; j++)
        if (req[j] > s.avail[j]) return "wait";
    for (int j = 0; j < s.m; j++) {
        s.avail[j] -= req[j];
        s.alloc[p][j] += req[j];
    }
    *out = safety(&s);
    return out->safe ? "granted" : "unsafe";
}

/* ---------- query parsing ---------- */

/* Reads "key=1,2,3" into out. Returns 1 only if exactly count values in 0..99. */
static int get_list(const char *q, const char *key, int *out, int count) {
    size_t len = strlen(key);
    for (const char *p = q; p; p = strchr(p, '&')) {
        if (*p == '&') p++;
        if (strncmp(p, key, len) || p[len] != '=') continue;
        p += len + 1;
        for (int i = 0; i < count; i++) {
            char *end;
            long v = strtol(p, &end, 10);
            if (end == p || v < 0 || v > 99) return 0;
            out[i] = (int)v;
            if (i < count - 1) {
                if (*end != ',') return 0;
                p = end + 1;
            } else if (*end && *end != '&') return 0;
        }
        return 1;
    }
    return 0;
}

static int parse_state(const char *q, State *s) {
    int a[MAXP * MAXR], mx[MAXP * MAXR];
    memset(s, 0, sizeof *s);
    if (!get_list(q, "n", &s->n, 1) || !get_list(q, "m", &s->m, 1)) return 0;
    if (s->n < 1 || s->n > MAXP || s->m < 1 || s->m > MAXR) return 0;
    if (!get_list(q, "v", s->avail, s->m) || !get_list(q, "a", a, s->n * s->m) ||
        !get_list(q, "x", mx, s->n * s->m)) return 0;
    for (int i = 0; i < s->n; i++)
        for (int j = 0; j < s->m; j++) {
            s->alloc[i][j] = a[i * s->m + j];
            s->max[i][j] = mx[i * s->m + j];
            if (s->alloc[i][j] > s->max[i][j]) return 0;
        }
    return 1;
}

/* ---------- HTTP ---------- */

static void send_all(SOCKET c, const char *data, size_t len) {
    while (len > 0) {
        int sent = send(c, data, (int)len, 0);
        if (sent <= 0) return;
        data += sent;
        len -= sent;
    }
}

static void reply(SOCKET c, const char *status, const char *type, const char *body, size_t len) {
    char head[256];
    int n = snprintf(head, sizeof head,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
        status, type, (unsigned long)len);
    send_all(c, head, n);
    send_all(c, body, len);
}

static void reply_json(SOCKET c, const char *status, const Result *r) {
    char b[4096];
    int n = sprintf(b, "{\"status\":\"%s\",\"safe\":%s,\"seq\":[", status, r->safe ? "true" : "false");
    for (int i = 0; i < r->count; i++) n += sprintf(b + n, "%s%d", i ? "," : "", r->seq[i]);
    n += sprintf(b + n, "],\"trace\":[");
    for (int i = 0; i < r->steps; i++)
        n += sprintf(b + n, "%s{\"p\":%d,\"ok\":%d}", i ? "," : "", r->proc[i], r->ok[i]);
    n += sprintf(b + n, "]}");
    reply(c, "200 OK", "application/json", b, n);
}

static void serve_page(SOCKET c) {
    static char page[200000];
    FILE *f = fopen("index.html", "rb");
    if (!f) {
        reply(c, "404 Not Found", "text/plain", "index.html not found", 20);
        return;
    }
    size_t n = fread(page, 1, sizeof page, f);
    fclose(f);
    reply(c, "200 OK", "text/html; charset=utf-8", page, n);
}

static void handle(SOCKET c) {
    char buf[8192], method[8], path[4096];
    int n = recv(c, buf, sizeof buf - 1, 0);
    if (n <= 0) return;
    buf[n] = '\0';
    if (sscanf(buf, "%7s %4095s", method, path) != 2 || strcmp(method, "GET")) return;

    char *q = strchr(path, '?');
    if (q) *q++ = '\0';

    if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
        serve_page(c);
        return;
    }

    State s;
    Result r = {0};
    int p, req[MAXR] = {0};
    if (q && !strcmp(path, "/safety") && parse_state(q, &s)) {
        r = safety(&s);
        reply_json(c, "ok", &r);
    } else if (q && !strcmp(path, "/request") && parse_state(q, &s) &&
               get_list(q, "p", &p, 1) && p < s.n && get_list(q, "r", req, s.m)) {
        const char *status = request(s, p, req, &r);
        reply_json(c, status, &r);
    } else {
        reply(c, "400 Bad Request", "text/plain", "bad request", 11);
    }
}

int main(void) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 1;
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    SOCKET server = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof yes);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    /* Hosting services set PORT and need the server to listen on all interfaces. */
    const char *env = getenv("PORT");
    int port = env ? atoi(env) : PORT;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = inet_addr(env ? "0.0.0.0" : "127.0.0.1");

    if (bind(server, (struct sockaddr *)&addr, sizeof addr) || listen(server, 10)) {
        perror("Could not start server (is the port already in use?)");
        return 1;
    }
    printf("Open http://localhost:%d in your browser. Ctrl+C to stop.\n", port);
    fflush(stdout);

    for (;;) {
        SOCKET c = accept(server, NULL, NULL);
#ifdef _WIN32
        if (c == INVALID_SOCKET) continue;
        DWORD tv = 2000;
#else
        if (c < 0) continue;
        struct timeval tv = {2, 0};
#endif
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
        handle(c);
        CLOSESOCK(c);
    }
}
