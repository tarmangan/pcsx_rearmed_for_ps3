/* Text and boxes on the 1280x720 overlay (ARGB, alpha blended over the picture). */
#include <stdio.h>
#include "common.h"
#include "font_data.h"
#include "font_ext.h"

static inline uint32_t blend(uint32_t dst, uint32_t src, unsigned a)
{
    /* src colour with alpha a (0..255) over dst (premultiplied-free, keeps max alpha) */
    unsigned da = dst >> 24, oa = a > da ? a : da;
    unsigned r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * (255 - a)) / 255;
    unsigned g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * (255 - a)) / 255;
    unsigned b = ((src & 255) * a + (dst & 255) * (255 - a)) / 255;
    return oa << 24 | r << 16 | g << 8 | b;
}

void ovl_fill(int x, int y, int w, int h, uint32_t argb)
{
    uint32_t *o = video_overlay();
    unsigned a = argb >> 24;
    int i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > OVL_W) w = OVL_W - x;
    if (y + h > OVL_H) h = OVL_H - y;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            uint32_t *p = &o[(y + j) * OVL_W + x + i];
            *p = a == 255 ? argb : blend(*p, argb, a);
        }
}

/* the texts are UTF-8: the next character of s (ASCII, or one of the extra
   letters of font_ext.h; anything else shows as '?'), and s moved past it */
static const unsigned char *glyph_of(const char **s)
{
    const unsigned char *u = (const unsigned char *)*s;
    unsigned cp;
    int i;
    if (u[0] < 0x80) { *s += 1; return font_data[(u[0] < 32 || u[0] > 126 ? '?' : u[0]) - 32]; }
    if ((u[0] & 0xe0) == 0xc0 && (u[1] & 0xc0) == 0x80) { cp = (u[0] & 0x1f) << 6 | (u[1] & 0x3f); *s += 2; }
    else { *s += 1; while (((unsigned char)**s & 0xc0) == 0x80) *s += 1; return font_data['?' - 32]; }
    for (i = 0; i < FONT_EXT_N; i++) if (font_ext_cp[i] == cp) return font_ext_data[i];
    return font_data['?' - 32];
}

/* characters (not bytes) in a UTF-8 text */
int ovl_text_chars(const char *s)
{
    int n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xc0) != 0x80) n++;
    return n;
}

/* cuts s after at most n characters (never inside one) */
void ovl_text_cut(char *s, int n)
{
    int k = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xc0) != 0x80 && k++ == n) { *s = 0; return; }
}

int ovl_text_width(const char *s) { return ovl_text_chars(s) * FONT_W; }

int ovl_text(int x, int y, const char *s, uint32_t argb)
{
    uint32_t *o = video_overlay();
    unsigned ca = argb >> 24;
#ifdef OVL_CHECK      /* host UI harness: text running into the right TV margin */
    if (x + ovl_text_width(s) > OVL_W - 50) fprintf(stderr, "OVL_CHECK: text too wide at x %d: %s\n", x, s);
#endif
    while (*s) {
        int r, k;
        const unsigned char *g = glyph_of(&s);
        x += FONT_W;
        if (x > OVL_W) break;
        if (x - FONT_W < 0 || y < 0 || y + FONT_H > OVL_H) continue;
        for (r = 0; r < FONT_H; r++)
            for (k = 0; k < FONT_W; k++) {
                unsigned v = g[(r * FONT_W + k) >> 1];
                unsigned a = (k & 1) ? (v & 15) : (v >> 4);
                if (a) {
                    uint32_t *p = &o[(y + r) * OVL_W + x - FONT_W + k];
                    *p = blend(*p, argb, a * 17 * ca / 255);
                }
            }
    }
    return x;
}
