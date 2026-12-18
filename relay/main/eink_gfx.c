// See eink_gfx.h.
#include "eink_gfx.h"
#include <string.h>
#include "qrcodegen.h"

void gfx_clear(uint8_t *fb) { memset(fb, 0, GFX_BYTES); }

void gfx_pixel(uint8_t *fb, int x, int y, bool black)
{
    if (x < 0 || y < 0 || x >= GFX_W || y >= GFX_H) return;
    uint8_t m = 0x80 >> (x & 7);
    if (black) fb[y * GFX_STRIDE + x / 8] |= m;
    else fb[y * GFX_STRIDE + x / 8] &= ~m;
}

bool gfx_get(const uint8_t *fb, int x, int y)
{
    if (x < 0 || y < 0 || x >= GFX_W || y >= GFX_H) return false;
    return fb[y * GFX_STRIDE + x / 8] & (0x80 >> (x & 7));
}

void gfx_fill(uint8_t *fb, int x, int y, int w, int h, bool black)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) gfx_pixel(fb, i, j, black);
}

void gfx_invert(uint8_t *fb, int x, int y, int w, int h)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) gfx_pixel(fb, i, j, !gfx_get(fb, i, j));
}

void gfx_frame(uint8_t *fb, int x, int y, int w, int h)
{
    gfx_fill(fb, x, y, w, 1, true);
    gfx_fill(fb, x, y + h - 1, w, 1, true);
    gfx_fill(fb, x, y, 1, h, true);
    gfx_fill(fb, x + w - 1, y, 1, h, true);
}

static int glyph_of(const eink_font_t *f, unsigned char c)
{
    if (c < f->first || c > f->last) c = '?';
    if (c < f->first || c > f->last) c = f->first;
    return c - f->first;
}

static int char_width(const eink_font_t *f, unsigned char c) { return f->width[glyph_of(f, c)]; }

int gfx_text_width(const eink_font_t *f, const char *s)
{
    int w = 0;
    for (; *s; s++) w += char_width(f, (unsigned char)*s);
    return w;
}

static int draw_char(uint8_t *fb, const eink_font_t *f, int x, int y, unsigned char c, bool black)
{
    int g = glyph_of(f, c), w = f->width[g];
    uint32_t bit = f->offset[g] * 8u;
    for (int j = 0; j < f->line; j++)
        for (int i = 0; i < w; i++, bit++)
            if (f->bits[bit / 8] & (0x80 >> (bit % 8))) gfx_pixel(fb, x + i, y + j, black);
    return w;
}

int gfx_text(uint8_t *fb, const eink_font_t *f, int x, int y, const char *s, bool black)
{
    for (; *s; s++) x += draw_char(fb, f, x, y, (unsigned char)*s, black);
    return x;
}

int gfx_text_fit(uint8_t *fb, const eink_font_t *f, int x, int y, int max_w, const char *s, bool black)
{
    if (gfx_text_width(f, s) <= max_w) return gfx_text(fb, f, x, y, s, black);
    int dots = gfx_text_width(f, "..."), w = 0;
    for (; *s; s++) {
        int cw = char_width(f, (unsigned char)*s);
        if (w + cw + dots > max_w) break;
        w += cw;
        x += draw_char(fb, f, x, y, (unsigned char)*s, black);
    }
    return gfx_text(fb, f, x, y, "...", black);
}

void gfx_text_right(uint8_t *fb, const eink_font_t *f, int x_right, int y, const char *s, bool black)
{
    gfx_text(fb, f, x_right - gfx_text_width(f, s), y, s, black);
}

void gfx_text_center(uint8_t *fb, const eink_font_t *f, int x, int w, int y, const char *s, bool black)
{
    int tw = gfx_text_width(f, s);
    if (tw > w) gfx_text_fit(fb, f, x, y, w, s, black);
    else gfx_text(fb, f, x + (w - tw) / 2, y, s, black);
}

// The longest start of s (up to n bytes) that fits max_w, ending with "..." when cut.
static void ellipsize(const eink_font_t *f, char *line, int max_w)
{
    int dots = gfx_text_width(f, "...");
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == ' ' || gfx_text_width(f, line) + dots > max_w)) line[--n] = 0;
    strcat(line, "...");
}

int gfx_wrap(const eink_font_t *f, const char *s, int max_w, char lines[][GFX_LINE_MAX], int max_lines)
{
    int n = 0;
    while (*s == ' ') s++;
    while (*s && n < max_lines) {
        char *line = lines[n];
        size_t len = 0;
        line[0] = 0;
        const char *p = s;
        // Whole words while they fit.
        while (*p) {
            const char *e = p;
            while (*e && *e != ' ' && *e != '\n') e++;
            size_t wl = (size_t)(e - p), need = len + (len ? 1 : 0) + wl;
            if (need >= GFX_LINE_MAX) break;
            char tmp[GFX_LINE_MAX];
            memcpy(tmp, line, len);
            size_t t = len;
            if (len) tmp[t++] = ' ';
            memcpy(tmp + t, p, wl);
            tmp[t + wl] = 0;
            if (gfx_text_width(f, tmp) > max_w) break;
            memcpy(line, tmp, t + wl + 1);
            len = t + wl;
            p = e;
            if (*p == '\n') break;
            while (*p == ' ') p++;
        }
        if (!len) {                                  // one word wider than the line: break it
            while (*p && *p != '\n' && len + 1 < GFX_LINE_MAX) {
                line[len] = *p; line[len + 1] = 0;
                if (gfx_text_width(f, line) > max_w) { line[len] = 0; break; }
                len++; p++;
            }
            if (!len && *p) { line[0] = *p++; line[1] = 0; len = 1; }
        }
        if (*p == '\n') p++;
        while (*p == ' ') p++;
        s = p;
        n++;
    }
    if (*s && n > 0) ellipsize(f, lines[n - 1], max_w);
    return n;
}

int gfx_paragraph(uint8_t *fb, const eink_font_t *f, int x, int y, int max_w, int max_lines, const char *s, bool black)
{
    char lines[6][GFX_LINE_MAX];
    if (max_lines > 6) max_lines = 6;
    int n = gfx_wrap(f, s, max_w, lines, max_lines);
    for (int i = 0; i < n; i++, y += f->line) gfx_text(fb, f, x, y, lines[i], black);
    return y;
}

enum { QR_MAX_VER = 6, QR_QUIET = 2 };

static bool qr_encode(const char *text, uint8_t *qr)
{
    uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VER)];
    return qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, QR_MAX_VER, qrcodegen_Mask_AUTO, true);
}

static int qr_dot(int size, int max_side) { return max_side / (size + 2 * QR_QUIET); }

int gfx_qr_side(const char *text, int max_side)
{
    uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VER)];
    if (!qr_encode(text, qr)) return 0;
    int size = qrcodegen_getSize(qr), dot = qr_dot(size, max_side);
    return dot < 2 ? 0 : dot * (size + 2 * QR_QUIET);
}

int gfx_qr(uint8_t *fb, const char *text, int x, int y, int max_side)
{
    uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VER)];
    if (!qr_encode(text, qr)) return 0;
    int size = qrcodegen_getSize(qr), dot = qr_dot(size, max_side);
    if (dot < 2) return 0;                           // one dot a module is too small to read here
    int side = dot * (size + 2 * QR_QUIET);
    gfx_fill(fb, x, y, side, side, false);
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++)
            if (qrcodegen_getModule(qr, i, j))
                gfx_fill(fb, x + (QR_QUIET + i) * dot, y + (QR_QUIET + j) * dot, dot, dot, true);
    return side;
}

// Latin-1 Supplement and Latin Extended-A letters without their accents.
static char fold(unsigned cp)
{
    static const char l1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"      // U+00C0..U+00DF
                             "aaaaaaaceeeeiiiidnooooo-ouuuuyty";     // U+00E0..U+00FF
    if (cp >= 0xC0 && cp <= 0xFF) return l1[cp - 0xC0];
    if (cp >= 0x100 && cp <= 0x17F) {
        static const char ea[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";  // pragma: allowlist secret
        return ea[cp - 0x100];
    }
    switch (cp) {
    case 0xA0: return ' ';
    case 0xB0: return 'o';                           // degree
    case 0xB7: case 0x2013: case 0x2014: case 0x2022: return '-';
    case 0xD7: return 'x';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: return '"';
    default: return '?';
    }
}

void gfx_ascii(char *dst, size_t n, const char *utf8)
{
    const unsigned char *s = (const unsigned char *)utf8;
    size_t o = 0;
    if (!n) return;
    while (*s && o + 1 < n) {
        unsigned cp = *s;
        int more = cp < 0x80 ? 0 : (cp & 0xE0) == 0xC0 ? 1 : (cp & 0xF0) == 0xE0 ? 2 : (cp & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0) { s++; dst[o++] = '?'; continue; }
        if (more) cp &= 0x3F >> more;
        s++;
        for (int i = 0; i < more; i++) {
            if ((*s & 0xC0) != 0x80) { more = -1; break; }
            cp = cp << 6 | (*s++ & 0x3F);
        }
        char c = more < 0 ? '?' : cp < 0x80 ? (char)cp : fold(cp);
        if (c == '\t' || c == '\r') c = ' ';
        if ((unsigned char)c < 0x20 && c != '\n') continue;
        dst[o++] = c;
    }
    dst[o] = 0;
}

void gfx_to_ram(const uint8_t *fb, uint8_t *ram, int first_bit)
{
    memset(ram, 0xFF, GFX_RAM_BYTES);               // 1 = white in there
    if (first_bit < 0 || first_bit > GFX_RAM_STRIDE * 8 - GFX_H) first_bit = 0;
    for (int y = 0; y < GFX_H; y++) {
        int b = y + first_bit;
        for (int x = 0; x < GFX_W; x++)
            if (fb[y * GFX_STRIDE + x / 8] & (0x80 >> (x % 8)))
                ram[(GFX_W - 1 - x) * GFX_RAM_STRIDE + b / 8] &= ~(0x80 >> (b % 8));
    }
}

uint32_t gfx_hash(const uint8_t *fb)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < GFX_BYTES; i++) {
        c ^= fb[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    c = ~c;
    return c ? c : 1;
}
