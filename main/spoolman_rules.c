// NuVoxel Panel — what the Spoolman relay may do. See spoolman_rules.h.
#include "spoolman_rules.h"
#include <stdio.h>
#include <string.h>

static bool alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
static bool digit(char c) { return c >= '0' && c <= '9'; }

bool sm_parse_addr(const char *url, sm_addr_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!url || strncmp(url, "http://", 7)) return false;
    const char *p = url + 7;
    size_t n = 0;
    while (alnum(*p) || *p == '.' || *p == '-') {
        if (n + 1 >= sizeof(out->host)) return false;
        out->host[n++] = *p++;
    }
    if (!n) return false;
    out->port = 80;
    if (*p == ':') {
        long v = 0;
        int d = 0;
        for (p++; digit(*p) && d < 6; p++, d++) v = v * 10 + (*p - '0');
        if (!d || v < 1 || v > 65535) return false;
        out->port = (int)v;
    }
    n = 0;
    if (*p && *p != '/') return false;
    while (*p) {
        bool ok = alnum(*p) || *p == '/' || *p == '-' || *p == '_' || *p == '.';
        if (!ok || (p[0] == '.' && p[1] == '.') || n + 1 >= sizeof(out->base)) return false;
        out->base[n++] = *p++;
    }
    while (n && out->base[n - 1] == '/') out->base[--n] = 0;
    return true;
}

// "/name" and, with an id, "/name/12". Returns what follows, or NULL.
static const char *under(const char *path, const char *name, bool *id)
{
    size_t n = strlen(name);
    if (strncmp(path, name, n)) return NULL;
    path += n;
    *id = false;
    if (*path == '/' && digit(path[1])) {
        for (path++; digit(*path); path++) {}
        *id = true;
    }
    return path;
}

bool sm_allowed(const char *method, const char *path)
{
    if (!method || !path || strlen(path) > 200) return false;
    bool get = !strcmp(method, "GET"), post = !strcmp(method, "POST"), patch = !strcmp(method, "PATCH");
    if (get && (!strcmp(path, "/info") || !strcmp(path, "/health"))) return true;
    static const char *const KIND[] = { "/spool", "/filament", "/vendor" };
    for (int i = 0; i < 3; i++) {
        bool id;
        const char *rest = under(path, KIND[i], &id);
        if (!rest) continue;
        if (get) {
            if (!*rest) return true;
            if (*rest != '?') return false;
            for (rest++; *rest; rest++)
                if (!alnum(*rest) && !strchr("_=&.,%+-", *rest)) return false;
            return true;
        }
        if (*rest) return false;
        if (post) return !id;
        return patch && id && i == 0;      // only a spool is ever changed
    }
    return false;
}

bool sm_private_ip(uint32_t ip)
{
    return (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;
}

bool sm_id_ok(const char *id)
{
    size_t n = id ? strlen(id) : 0;
    if (!n || n > 40) return false;
    for (; *id; id++) if (!alnum(*id) && *id != '-') return false;
    return true;
}
