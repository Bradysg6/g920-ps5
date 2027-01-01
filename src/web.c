/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static const unsigned char PAGE[] = {
#include "webpage.inc"
};

#define CLIENTS 8
#define REQUEST 8192

typedef struct {
    int fd;
    size_t len;
    uint64_t used;
    char b[REQUEST + 1];
} client;

static web_shared *g_w;
static char g_dir[96];
static int g_listen = -1, g_running;
static volatile int g_quit;
static pthread_t g_thread;
static client g_c[CLIENTS];
static tuning g_loaded; /* the profile as it was loaded or saved */
static uint64_t g_save_at;

static uint64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/* ---- files ---- */

int web_name_ok(const char *s)
{
    const size_t n = strlen(s);
    if (!n || n >= WEB_NAME || s[0] == ' ' || s[n - 1] == ' ')
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') || s[i] == ' ' ||
              s[i] == '-' || s[i] == '_'))
            return 0;
    return 1;
}

static const tuning_profile *builtin(const char *name)
{
    for (size_t i = 0; i < TUNING_PROFILE_COUNT; i++)
        if (!strcasecmp(TUNING_PROFILES[i].name, name))
            return &TUNING_PROFILES[i];
    return NULL;
}

static void profile_path(char *p, size_t cap, const char *name) { snprintf(p, cap, "%s/profiles/%s.conf", g_dir, name); }

static int read_text(const char *path, char *b, size_t cap)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    const ssize_t n = read(fd, b, cap - 1);
    close(fd);
    b[n > 0 ? n : 0] = 0;
    return n < 0 ? -1 : 0;
}

static int write_text(const char *path, const char *text) /* whole or not at all */
{
    char tmp[200];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    const size_t n = strlen(text);
    const int ok = write(fd, text, n) == (ssize_t)n && fsync(fd) == 0;
    close(fd);
    if (ok && rename(tmp, path) == 0)
        return 0;
    unlink(tmp);
    return -1;
}

static int load_profile(const char *name, tuning *t)
{
    char p[160], b[1024];
    const tuning_profile *in = builtin(name);
    tuning_first(t);
    if (in) {
        tuning_parse(t, in->text);
        return 0;
    }
    profile_path(p, sizeof(p), name);
    if (!web_name_ok(name) || read_text(p, b, sizeof(b)))
        return -1;
    tuning_parse(t, b);
    return 0;
}

static void save_current(void)
{
    char p[160], b[1100];
    pthread_mutex_lock(&g_w->lock);
    const tuning t = g_w->t;
    size_t n = (size_t)snprintf(b, sizeof(b), "profile=%s\n", g_w->profile);
    pthread_mutex_unlock(&g_w->lock);
    tuning_format(&t, b + n, sizeof(b) - n);
    snprintf(p, sizeof(p), "%s/settings.conf", g_dir);
    (void)write_text(p, b);
}

static void load_current(void)
{
    char p[160], b[1100];
    snprintf(g_w->profile, sizeof(g_w->profile), "%s", "Boosted");
    snprintf(p, sizeof(p), "%s/settings.conf", g_dir);
    tuning_first(&g_w->t);
    if (read_text(p, b, sizeof(b)) == 0) {
        char name[WEB_NAME] = "";
        if (!strncmp(b, "profile=", 8)) {
            const size_t n = strcspn(b + 8, "\n");
            snprintf(name, sizeof(name), "%.*s", (int)n, b + 8);
        }
        tuning_parse(&g_w->t, b);
        if (load_profile(name, &g_loaded) == 0)
            snprintf(g_w->profile, sizeof(g_w->profile), "%s", name);
    } else { /* version 4 kept only the strength */
        snprintf(p, sizeof(p), "%s/strength.txt", g_dir);
        if (read_text(p, b, sizeof(b)) == 0 && atoi(b) >= 50 && atoi(b) <= 300)
            g_w->t.strength = atoi(b);
    }
    (void)load_profile(g_w->profile, &g_loaded);
}

/* ---- answers ---- */

typedef struct {
    char *b;
    size_t cap, len;
} text;

static void add(text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(text *t, const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    const int n = vsnprintf(t->b + t->len, t->cap - t->len, fmt, a);
    va_end(a);
    if (n > 0)
        t->len = t->len + (size_t)n < t->cap ? t->len + (size_t)n : t->cap - 1;
}

static int send_all(int fd, const void *p, size_t n)
{
    for (size_t at = 0; at < n;) {
        const ssize_t k = send(fd, (const char *)p + at, n - at, MSG_NOSIGNAL);
        if (k <= 0) {
            if (k < 0 && errno == EINTR)
                continue;
            return -1; /* also a phone that stopped reading: SO_SNDTIMEO */
        }
        at += (size_t)k;
    }
    return 0;
}

static int answer(int fd, const char *status, const char *type, const void *body, size_t n)
{
    char h[512];
    const int k = snprintf(h, sizeof(h),
                           "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                           "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
                           "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                           "connect-src 'self'; img-src data:\r\n\r\n",
                           status, type, n);
    return send_all(fd, h, (size_t)k) || send_all(fd, body, n) ? -1 : 0;
}

static int refuse(int fd, const char *status, const char *why) { return answer(fd, status, "text/plain", why, strlen(why)); }

static int cmp(const void *a, const void *b) { return strcasecmp(a, b); }

static int own_profiles(char names[WEB_PROFILES][WEB_NAME])
{
    char p[160];
    int n = 0;
    snprintf(p, sizeof(p), "%s/profiles", g_dir);
    DIR *d = opendir(p);
    for (struct dirent *e; d && n < WEB_PROFILES && (e = readdir(d));) {
        const size_t len = strlen(e->d_name);
        if (len < 6 || len - 5 >= WEB_NAME || strcmp(e->d_name + len - 5, ".conf"))
            continue;
        memcpy(names[n], e->d_name, len - 5);
        names[n][len - 5] = 0;
        n += web_name_ok(names[n]) && !builtin(names[n]);
    }
    if (d)
        closedir(d);
    qsort(names, (size_t)n, WEB_NAME, cmp);
    return n;
}

static int send_state(int fd)
{
    static char b[8192];
    char names[WEB_PROFILES][WEB_NAME], profile[WEB_NAME];
    text o = {b, sizeof(b), 0};
    pthread_mutex_lock(&g_w->lock);
    tuning t = g_w->t;
    const unsigned version = g_w->version;
    const int stopped = g_w->stopped;
    memcpy(profile, g_w->profile, sizeof(profile));
    pthread_mutex_unlock(&g_w->lock);
    add(&o, "{\"version\":%u,\"stopped\":%d,\"profile\":\"%s\",\"edited\":%d,\"builtin\":[", version, stopped, profile,
        memcmp(&t, &g_loaded, sizeof(t)) != 0);
    for (size_t i = 0; i < TUNING_PROFILE_COUNT; i++)
        add(&o, "%s\"%s\"", i ? "," : "", TUNING_PROFILES[i].name);
    add(&o, "],\"own\":[");
    const int n = own_profiles(names);
    for (int i = 0; i < n; i++)
        add(&o, "%s\"%s\"", i ? "," : "", names[i]);
    add(&o, "],\"settings\":{");
    for (size_t i = 0; i < TUNING_COUNT; i++)
        add(&o, "%s\"%s\":[%d,%d,%d,%d]", i ? "," : "", TUNING[i].key, *(int *)(void *)((char *)&t + TUNING[i].at), TUNING[i].lo,
            TUNING[i].hi, TUNING[i].first);
    add(&o, "}}");
    return answer(fd, "200 OK", "application/json", b, o.len);
}

static int send_live(int fd, unsigned long since)
{
    static char b[8192];
    text o = {b, sizeof(b), 0};
    pthread_mutex_lock(&g_w->lock);
    const uint32_t end = g_w->forces;
    uint32_t from = (uint32_t)since;
    if (from > end || end - from > WEB_FORCES)
        from = end > WEB_FORCES ? end - WEB_FORCES : 0;
    add(&o, "{\"version\":%u,\"stopped\":%d,\"playing\":%d,\"steer\":%d,\"raw\":[%u,%u,%u],\"out\":[%u,%u,%u],\"buttons\":%u,"
            "\"gear\":%u,\"n\":%u,\"force\":[",
        g_w->version, g_w->stopped, g_w->playing, ((int)g_w->steer - 32768) * g_w->t.range * 10 / 65536, g_w->raw[0], g_w->raw[1],
        g_w->raw[2], g_w->out[0], g_w->out[1], g_w->out[2], g_w->buttons, g_w->gear, end);
    for (uint32_t i = from; i != end; i++)
        add(&o, "%s%d,%d", i == from ? "" : ",", g_w->asked[i % WEB_FORCES], g_w->sent[i % WEB_FORCES]);
    pthread_mutex_unlock(&g_w->lock);
    add(&o, "]}");
    return answer(fd, "200 OK", "application/json", b, o.len);
}

static void changed(const tuning *t, const char *profile) /* what the driver chose is now this */
{
    pthread_mutex_lock(&g_w->lock);
    if (t)
        g_w->t = *t;
    if (profile)
        snprintf(g_w->profile, sizeof(g_w->profile), "%s", profile);
    g_w->version++;
    pthread_mutex_unlock(&g_w->lock);
}

static int post(int fd, const char *path, const char *body)
{
    tuning t;
    char p[160], b[1024];
    if (!strcmp(path, "/api/set")) {
        pthread_mutex_lock(&g_w->lock); /* only the named ones, as the wheel's buttons can change the strength too */
        const int n = tuning_parse(&g_w->t, body);
        g_w->version += n > 0;
        pthread_mutex_unlock(&g_w->lock);
        return n ? send_state(fd) : refuse(fd, "400 Bad Request", "No such setting");
    }
    if (!strcmp(path, "/api/stop") || !strcmp(path, "/api/go")) {
        pthread_mutex_lock(&g_w->lock);
        g_w->stopped = path[5] == 's';
        g_w->version++;
        pthread_mutex_unlock(&g_w->lock);
        return send_state(fd);
    }
    if (!strcmp(path, "/api/load")) {
        if (load_profile(body, &t))
            return refuse(fd, "404 Not Found", "That profile is gone");
        g_loaded = t;
        const tuning_profile *in = builtin(body);
        changed(&t, in ? in->name : body);
        return send_state(fd);
    }
    if (!strcmp(path, "/api/save")) {
        char names[WEB_PROFILES][WEB_NAME];
        if (!web_name_ok(body))
            return refuse(fd, "400 Bad Request", "Use 1 to 23 letters, numbers, spaces, - or _");
        if (builtin(body))
            return refuse(fd, "400 Bad Request", "That name belongs to a built-in profile. Pick another");
        profile_path(p, sizeof(p), body);
        if (access(p, F_OK) && own_profiles(names) >= WEB_PROFILES)
            return refuse(fd, "400 Bad Request", "There is no room for more profiles. Delete one first");
        pthread_mutex_lock(&g_w->lock);
        t = g_w->t;
        pthread_mutex_unlock(&g_w->lock);
        tuning_format(&t, b, sizeof(b));
        if (write_text(p, b))
            return refuse(fd, "500 Internal Server Error", "The PS5 could not save the profile");
        g_loaded = t;
        changed(NULL, body);
        return send_state(fd);
    }
    if (!strcmp(path, "/api/delete")) {
        profile_path(p, sizeof(p), body);
        if (!web_name_ok(body) || builtin(body) || unlink(p))
            return refuse(fd, "404 Not Found", "That profile is gone");
        if (!strcmp(body, g_w->profile)) { /* its settings stay, as changes to Boosted */
            (void)load_profile("Boosted", &g_loaded);
            changed(NULL, "Boosted");
        } else {
            changed(NULL, NULL);
        }
        return send_state(fd);
    }
    return refuse(fd, "404 Not Found", "Not found");
}

/* ---- requests ---- */

/* The value of a header in the head (which ends before "\r\n\r\n"), or NULL. */
static const char *header(const char *head, const char *name, char *out, size_t cap)
{
    const size_t n = strlen(name);
    for (const char *l = strstr(head, "\r\n"); l; l = strstr(l, "\r\n")) {
        l += 2;
        if (strncasecmp(l, name, n) || l[n] != ':')
            continue;
        l += n + 1;
        l += strspn(l, " \t");
        snprintf(out, cap, "%.*s", (int)strcspn(l, "\r\n"), l);
        return out;
    }
    return NULL;
}

/* An address, or this computer: a host name could be another site's, pointed here. */
static int host_ok(const char *h)
{
    if (!h)
        return 0;
    const size_t n = strcspn(h, ":");
    if (n == 9 && !strncmp(h, "localhost", 9))
        return 1;
    return n > 0 && strspn(h, "0123456789.") == n;
}

/* Answers the first request in c, if it is all there. 1 = did, 0 = wait for more, -1 = close. */
static int serve(client *c)
{
    char *end = strstr(c->b, "\r\n\r\n");
    char v[64], method[8], path[128];
    if (!end)
        return c->len >= REQUEST ? -1 : 0;
    *end = 0;
    const size_t head = (size_t)(end - c->b) + 4;
    char *stop = NULL;
    const unsigned long length = header(c->b, "Content-Length", v, sizeof(v)) ? strtoul(v, &stop, 10) : 0;
    const int parsed = sscanf(c->b, "%7s %127s", method, path) == 2;
    if (!parsed || (stop && (*stop || stop == v)) || length > 1024 || head + length > REQUEST ||
        header(c->b, "Transfer-Encoding", v, sizeof(v))) {
        (void)refuse(c->fd, "400 Bad Request", "Bad request");
        return -1;
    }
    if (c->len < head + length) {
        *end = '\r';
        return 0;
    }
    char body[1025];
    memcpy(body, c->b + head, length);
    body[length] = 0;
    int rc;
    if (!host_ok(header(c->b, "Host", v, sizeof(v))))
        rc = refuse(c->fd, "403 Forbidden", "Open this page by the PS5's address");
    else if (!strcmp(method, "POST"))
        rc = header(c->b, "X-Wheel", v, sizeof(v)) ? post(c->fd, path, body) : refuse(c->fd, "403 Forbidden", "Not from the page");
    else if (strcmp(method, "GET"))
        rc = refuse(c->fd, "405 Method Not Allowed", "Not allowed");
    else if (!strcmp(path, "/"))
        rc = answer(c->fd, "200 OK", "text/html; charset=utf-8", PAGE, sizeof(PAGE));
    else if (!strcmp(path, "/api/state"))
        rc = send_state(c->fd);
    else if (!strncmp(path, "/api/live", 9) && (!path[9] || path[9] == '?'))
        rc = send_live(c->fd, strncmp(path + 9, "?since=", 7) ? 0 : strtoul(path + 16, NULL, 10));
    else
        rc = refuse(c->fd, "404 Not Found", "Not found");
    c->len -= head + length;
    memmove(c->b, c->b + head + length, c->len);
    c->b[c->len] = 0;
    return rc ? -1 : 1;
}

static void drop(client *c)
{
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->len = 0;
    c->b[0] = 0;
}

static void welcome(void)
{
    const int fd = accept(g_listen, NULL, NULL);
    if (fd < 0)
        return;
    client *c = &g_c[0];
    for (int i = 0; i < CLIENTS; i++) { /* a free place, or the one quiet for longest */
        if (g_c[i].fd < 0) {
            c = &g_c[i];
            break;
        }
        if (g_c[i].used < c->used)
            c = &g_c[i];
    }
    drop(c);
    (void)fcntl(fd, F_SETFL, 0); /* BSD hands on the listener's O_NONBLOCK */
    const struct timeval wait = {2, 0};
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    c->fd = fd;
    c->used = ms();
}

static void *run(void *arg)
{
    (void)arg;
    unsigned saved = 0;
    while (!g_quit) {
        struct pollfd p[CLIENTS + 1];
        for (int i = 0; i < CLIENTS; i++)
            p[i] = (struct pollfd){g_c[i].fd, POLLIN, 0};
        p[CLIENTS] = (struct pollfd){g_listen, POLLIN, 0};
        const int n = poll(p, CLIENTS + 1, 200);
        for (int i = 0; n > 0 && i < CLIENTS; i++) {
            client *c = &g_c[i];
            if (c->fd < 0 || !p[i].revents)
                continue;
            const ssize_t k = recv(c->fd, c->b + c->len, REQUEST - c->len, 0);
            if (k <= 0) {
                drop(c);
                continue;
            }
            c->len += (size_t)k;
            c->b[c->len] = 0;
            c->used = ms();
            int rc;
            while ((rc = serve(c)) > 0)
                ;
            if (rc < 0)
                drop(c);
        }
        if (n > 0 && p[CLIENTS].revents)
            welcome();
        if (n < 0 && errno != EINTR)
            usleep(200000);
        /* keep the settings a moment after the last change */
        pthread_mutex_lock(&g_w->lock);
        const unsigned version = g_w->version;
        pthread_mutex_unlock(&g_w->lock);
        if (version != saved) {
            saved = version;
            g_save_at = ms() + 1000;
        } else if (g_save_at && ms() >= g_save_at) {
            g_save_at = 0;
            save_current();
        }
    }
    return NULL;
}

int web_start(web_shared *w, const char *dir, int port)
{
    char p[160];
    g_w = w;
    memset(w, 0, sizeof(*w));
    pthread_mutex_init(&w->lock, NULL);
    snprintf(g_dir, sizeof(g_dir), "%s", dir);
    snprintf(p, sizeof(p), "%s/profiles", dir);
    mkdir(dir, 0777);
    mkdir(p, 0777);
    load_current();
    for (int i = 0; i < CLIENTS; i++)
        g_c[i].fd = -1;
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen < 0)
        return -errno;
    const int one = 1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    int rc = 0;
    if (bind(g_listen, (struct sockaddr *)&a, sizeof(a)) || listen(g_listen, 8) ||
        fcntl(g_listen, F_SETFL, O_NONBLOCK) < 0)
        rc = -errno;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    g_quit = 0;
    if (!rc)
        rc = -pthread_create(&g_thread, &at, run, NULL);
    pthread_attr_destroy(&at);
    if (rc) {
        close(g_listen);
        g_listen = -1;
        return rc;
    }
    g_running = 1;
    return 0;
}

void web_stop(void)
{
    if (!g_w)
        return;
    if (g_running) {
        g_quit = 1;
        pthread_join(g_thread, NULL);
        g_running = 0;
        for (int i = 0; i < CLIENTS; i++)
            drop(&g_c[i]);
        close(g_listen);
        g_listen = -1;
    }
    if (g_w->version)
        save_current();
}
