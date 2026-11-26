/* HTTP/HTTPS client and local file fetcher. No curl, no wget. */
#include "thigh.h"
#include "tls.h"

#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <unistd.h>
#include <errno.h>
#include <strings.h>

static void *fetch_url_depth(const char *url, size_t *out_len, char **err, int depth);
static void *parse_http_response(char *resp, size_t total, size_t *out_len,
                                 char **err, int depth);

/* HTTP/1.1 chunked bodies are common on GitHub codeload. Reassemble them. */
static char *dechunk(const char *buf, size_t len, size_t *out_len)
{
    char *out = malloc(len ? len : 1);
    if (!out) return NULL;
    size_t n = 0, i = 0;
    while (i < len) {
        size_t j = i;
        while (j < len && buf[j] != '\n') j++;
        if (j >= len) break;
        size_t llen = j - i;
        if (llen && buf[j - 1] == '\r') llen--;
        char line[32];
        if (llen == 0 || llen >= sizeof(line)) break;
        memcpy(line, buf + i, llen);
        line[llen] = 0;
        unsigned long size = strtoul(line, NULL, 16);
        i = j + 1;
        if (size == 0) break;                 /* last-chunk */
        if (size > len - i) size = len - i;
        memcpy(out + n, buf + i, size);
        n += (size_t)size;
        i += (size_t)size;
        if (i < len && buf[i] == '\r') i++;
        if (i < len && buf[i] == '\n') i++;
    }
    *out_len = n;
    return out;
}

static void *read_all_fd(int fd, size_t *len)
{
    size_t cap = 65536, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        if (n + 8192 > cap) {
            cap *= 2;
            char *tmp = realloc(buf, cap);
            if (!tmp) { free(buf); return NULL; }
            buf = tmp;
        }
        ssize_t got = read(fd, buf + n, 8192);
        if (got < 0) { if (errno == EINTR) continue; free(buf); return NULL; }
        if (got == 0) break;
        n += (size_t)got;
    }
    *len = n;
    return buf;
}

static void *http_get(const char *host, const char *port, const char *path,
                      size_t *out_len, char **err, int depth)
{
    if (depth > 5) { *err = strdup("too many redirects"); return NULL; }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) {
        *err = strdup("DNS lookup failed"); return NULL;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) { *err = strdup("connect failed"); return NULL; }

    char req[8192];
    int rn = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: thigh/%s\r\n"
        "Connection: close\r\nAccept: */*\r\n\r\n",
        path, host, THIGH_VERSION);
    if (write(fd, req, (size_t)rn) != rn) { close(fd); *err = strdup("send failed"); return NULL; }

    size_t total = 0;
    char *resp = read_all_fd(fd, &total);
    close(fd);
    if (!resp) { *err = strdup("read failed"); return NULL; }

    return parse_http_response(resp, total, out_len, err, depth);
}

/* Shared by plain HTTP and TLS: parse status, follow redirects, return body.
   Takes ownership of resp. */
static void *parse_http_response(char *resp, size_t total, size_t *out_len,
                                 char **err, int depth)
{
    char *sep = strstr(resp, "\r\n\r\n");
    if (!sep) { free(resp); *err = strdup("malformed HTTP response"); return NULL; }
    size_t hlen = (size_t)(sep - resp) + 4;
    int code = 0;
    if (sscanf(resp, "HTTP/%*s %d", &code) != 1) code = 0;

    if (code >= 300 && code < 400) {
        char *loc = NULL;
        size_t remaining = hlen;
        for (char *line = resp; remaining > 0;) {
            char *e = strchr(line, '\n');
            size_t ll = e ? (size_t)(e - line) : remaining;
            if (ll > 10 && strncasecmp(line, "Location:", 9) == 0) {
                /* Trim works on a NUL-terminated string: cut this header line
                   first, otherwise it would chew through the whole response. */
                if (e) *e = 0;
                loc = trim(line + 9);
                break;
            }
            if (!e) break;
            line = e + 1;
            remaining -= ll + 1;
        }
        if (loc) {
            char *redirect = strdup(loc);
            free(resp);
            void *r = fetch_url_depth(redirect, out_len, err, depth + 1);
            free(redirect);
            return r;
        }
    }
    if (code != 200) {
        free(resp);
        if (asprintf(err, "HTTP %d", code) < 0) *err = strdup("HTTP error");
        return NULL;
    }

    size_t body_len = total - hlen;
    int chunked = 0;
    for (size_t i = 0; i + 7 <= hlen; i++) {
        if (strncasecmp(resp + i, "chunked", 7) == 0) { chunked = 1; break; }
    }
    if (chunked) {
        char *body = dechunk(resp + hlen, body_len, &body_len);
        free(resp);
        if (!body) { *err = strdup("dechunk failed"); return NULL; }
        *out_len = body_len;
        return body;
    }

    char *body = malloc(body_len + 1);
    if (!body) { free(resp); return NULL; }
    memcpy(body, resp + hlen, body_len);
    body[body_len] = 0;
    free(resp);
    *out_len = body_len;
    return body;
}

void *fetch_url(const char *url, size_t *out_len, char **err)
{
    /* Offline/mirror mode: THIGH_TARBALL_DIR/<basename(url)> wins.
       This keeps HTTPS-only release assets reproducible without adding
       TLS (and thus a dependency) to thigh itself. */
    const char *dir = getenv("THIGH_TARBALL_DIR");
    if (dir && *dir) {
        const char *q = strchr(url, '?');
        size_t ulen = q ? (size_t)(q - url) : strlen(url);
        char *tmp = strndup(url, ulen);
        const char *base = strrchr(tmp, '/');
        base = base ? base + 1 : tmp;
        size_t n = 0;
        char *local = NULL;
        if (asprintf(&local, "%s/%s", dir, base) > 0) {
            char *buf = read_file(local, &n);
            free(local);
            if (buf) { free(tmp); *out_len = n; return buf; }
        }
        free(tmp);
    }
    return fetch_url_depth(url, out_len, err, 0);
}

/* Wrapper with redirect depth (declared locally to keep header small). */
void *fetch_url_depth(const char *url, size_t *out_len, char **err, int depth)
{
    if (!url || !*url) { *err = strdup("empty URL"); return NULL; }
    if (strncmp(url, "http://", 7) == 0) {
        const char *rest = url + 7;
        const char *slash = strchr(rest, '/');
        size_t hostlen = slash ? (size_t)(slash - rest) : strlen(rest);
        char *hostport = strndup(rest, hostlen);
        char *host = hostport, *port = "80";
        char *colon = strchr(hostport, ':');
        if (colon) { *colon = 0; host = hostport; port = colon + 1; }
        const char *path = slash ? slash : "/";
        void *r = http_get(host, port, path, out_len, err, depth);
        free(hostport);
        return r;
    }
    if (strncmp(url, "https://", 8) == 0) {
        const char *rest = url + 8;
        const char *slash = strchr(rest, '/');
        size_t hostlen = slash ? (size_t)(slash - rest) : strlen(rest);
        char *hostport = strndup(rest, hostlen);
        char *host = hostport, *port = "443";
        char *colon = strchr(hostport, ':');
        if (colon) { *colon = 0; host = hostport; port = colon + 1; }
        const char *path = slash ? slash : "/";
        size_t total = 0;
        char *resp = https_get_raw(host, port, path, &total, err);
        free(hostport);
        if (!resp) return NULL;
        return parse_http_response(resp, total, out_len, err, depth);
    }
    if (strncmp(url, "file://", 7) == 0) url += 7;
    size_t n = 0;
    char *buf = read_file(url, &n);
    if (!buf) {
        if (asprintf(err, "cannot read %s: %s", url, strerror(errno)) < 0)
            *err = strdup("cannot read file");
        return NULL;
    }
    *out_len = n;
    return buf;
}
