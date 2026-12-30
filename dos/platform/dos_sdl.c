/* Video, input and software rendering for 32-bit DOS (see SDL.h).
 * Everything is drawn into a 32-bit back buffer in RAM and copied to a VESA
 * linear framebuffer (32/24/16/15 bpp) on present. */
#include "SDL.h"
#include "SDL_ttf.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <time.h>
#include <dpmi.h>
#include <go32.h>
#include <bios.h>
#include <crt0.h>
#include <sys/movedata.h>
#include <sys/farptr.h>
#include <sys/exceptn.h>

int _stklen = 2 * 1024 * 1024;       /* the game was written for 8 MB stacks */
int _crt0_startup_flags = _CRT0_FLAG_FILL_SBRK_MEMORY;

struct SDL_Texture {
    int w, h, opaque; Uint32 *px; SDL_BlendMode mode; Uint8 r, g, b, a; SDL_Rect clip; int target;
};
struct SDL_Renderer { SDL_Texture *t; Uint32 col; SDL_BlendMode mode; };
struct SDL_Window { int w, h; };
struct SDL_Cursor { int hx, hy, w, h; const char *const *rows; };

static struct SDL_Window win;
static struct SDL_Renderer ren;
static SDL_Texture back;
static char err[128] = "";
static unsigned n_loops, n_drawn; static uclock_t t_start;      /* pace report */

const char *SDL_GetError(void) { return err; }
Uint32 SDL_WasInit(Uint32 f) { return f; }
int  SDL_InitSubSystem(Uint32 f) { (void)f; return 0; }
void SDL_QuitSubSystem(Uint32 f) { (void)f; }
int  SDL_setenv(const char *k, const char *v, int ow) { (void)k; (void)v; (void)ow; return 0; }
int  SDL_OpenURL(const char *u) { (void)u; return -1; }

/* ================= VESA ================= */
static struct {
    int mode, w, h, bpp, pitch, sel, active, shown; unsigned long phys, lin;
    int rs, gs, bs, rl, gl, bl;                 /* field position / loss */
} vid;

static Uint16 tbw(int o) { return _farpeekw(_dos_ds, __tb + o); }
static Uint32 tbl(int o) { return _farpeekl(_dos_ds, __tb + o); }
static Uint8  tbb(int o) { return _farpeekb(_dos_ds, __tb + o); }

static int vesa(int ax, int bx, int cx)
{
    __dpmi_regs r; memset(&r, 0, sizeof r);
    r.x.ax = ax; r.x.bx = bx; r.x.cx = cx;
    r.x.es = __tb >> 4; r.x.di = __tb & 15;
    __dpmi_int(0x10, &r);
    return r.x.ax == 0x004F ? 0 : -1;
}

static void text_mode(void)
{
    if (!vid.active) return;
    vid.active = 0;
    if (!vid.shown) return;                     /* never left text mode */
    __dpmi_regs r; memset(&r, 0, sizeof r); r.x.ax = 3; __dpmi_int(0x10, &r);
}

static int find_mode(int w, int h)
{
    static const int pref[] = { 32, 16, 15, 24 };
    Uint16 list[256]; int n = 0, best = 99;
    dosmemput("VBE2", 4, __tb);
    if (vesa(0x4F00, 0, 0) || tbw(4) < 0x200) return -1;
    unsigned long lp = tbw(14 + 2) * 16ul + tbw(14);
    for (; n < 256; n++) if ((list[n] = _farpeekw(_dos_ds, lp + n * 2)) == 0xFFFF) break;
    for (int i = 0; i < n; i++) {
        if (vesa(0x4F01, 0, list[i])) continue;
        if ((tbw(0) & 0x91) != 0x91 || tbw(18) != w || tbw(20) != h) continue;
        if (tbb(27) != 6 && tbb(27) != 4) continue;
        int bpp = tbb(25), rank = 99;
        if (bpp == 16 && tbb(31) == 5 && tbb(33) == 5) bpp = 15;
        for (int k = 0; k < 4; k++) if (pref[k] == bpp) rank = k;
        if (rank >= best) continue;
        best = rank;
        vid.mode = list[i]; vid.w = w; vid.h = h; vid.bpp = bpp; vid.pitch = tbw(16);
        vid.phys = tbl(40);
        vid.rl = 8 - tbb(31); vid.rs = tbb(32); vid.gl = 8 - tbb(33); vid.gs = tbb(34);
        vid.bl = 8 - tbb(35); vid.bs = tbb(36);
        if (bpp == 15 && tbb(31) == 0) { vid.rl = vid.gl = vid.bl = 3; vid.rs = 10; vid.gs = 5; vid.bs = 0; }
    }
    return best == 99 ? -1 : 0;
}

/* ================= mouse ================= */
static int has_mouse, has_wheel, mx, my, mbtn, cursor_on = 1;
static SDL_Cursor *cursor;
static void mouse(int ax, int bx, int cx, int dx, __dpmi_regs *r)
{ memset(r, 0, sizeof *r); r->x.ax = ax; r->x.bx = bx; r->x.cx = cx; r->x.dx = dx; __dpmi_int(0x33, r); }
static void mouse_init(void)
{
    __dpmi_regs r;
    mouse(0, 0, 0, 0, &r); has_mouse = r.x.ax == 0xFFFF;
    if (!has_mouse) return;
    mouse(0x11, 0, 0, 0, &r); has_wheel = r.x.ax == 0x574D && (r.x.cx & 1);
    mouse(7, 0, 0, vid.w - 1, &r);
    mouse(8, 0, 0, vid.h - 1, &r);
    mouse(4, 0, vid.w / 2, vid.h / 2, &r);
    mx = vid.w / 2; my = vid.h / 2;
    for (int b = 0; b < 3; b++) { mouse(5, b, 0, 0, &r); mouse(6, b, 0, 0, &r); }
}

/* ================= window / lifetime ================= */
int SDL_Init(Uint32 f) { (void)f; return 0; }
static void shutdown_all(void) {
    extern void pace_report(void);
    if (vid.active) pace_report();
    SDL_CloseAudioDevice(1); text_mode();
}
void SDL_Quit(void) { shutdown_all(); }

SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f)
{
    (void)t; (void)x; (void)y; (void)f;
    static const int sizes[][2] = { {640,480}, {800,600}, {1024,768}, {1280,1024} };
    int want = 1024, ok = 0, headless = 0;
    for (int i = 1; i < __crt0_argc; i++) {
        const char *a = __crt0_argv[i];
        for (int k = 0; k < 4; k++) if (a[0] == '-' && atoi(a + 1) == sizes[k][0]) want = sizes[k][0];
        if (!strcmp(a, "--screenshot")) headless = 1;
    }
    w = 0;
    for (int k = 0; k < 4; k++) if (sizes[k][0] == want) { w = sizes[k][0]; h = sizes[k][1]; }
    atexit(shutdown_all);
    signal(SIGINT, SIG_IGN); __djgpp_set_ctrl_c(0);
    if (!headless) {
        ok = find_mode(w, h) == 0;
        if (!ok && w != 640) { w = 640; h = 480; ok = find_mode(w, h) == 0; }
        if (!ok) {
            fprintf(stderr, "This game needs a VESA 2.0 video card with a linear framebuffer\n"
                            "and a 15-bit or deeper %dx%d mode. On older cards, load UNIVBE first.\n", w, h);
            exit(1);
        }
        __dpmi_meminfo mi; memset(&mi, 0, sizeof mi);
        mi.address = vid.phys; mi.size = (unsigned long)vid.pitch * h;
        if (__dpmi_physical_address_mapping(&mi)) { fprintf(stderr, "Cannot map video memory\n"); exit(1); }
        vid.lin = mi.address;
        vid.sel = __dpmi_allocate_ldt_descriptors(1);
        __dpmi_set_segment_base_address(vid.sel, vid.lin);
        __dpmi_set_segment_limit(vid.sel, (((unsigned long)vid.pitch * h + 4095) & ~4095ul) - 1);
        vid.active = 1;
        /* Loading takes a while on a slow machine: stay in text mode with a
         * message until the first frame is ready (see show_screen). */
        fprintf(stderr, "Loading SimTower, please wait...\n");
    }
    win.w = w; win.h = h;
    return &win;
}
static void show_screen(void)
{
    vid.shown = 1;
    if (vesa(0x4F02, vid.mode | 0x4000, 0)) { text_mode(); fprintf(stderr, "Cannot set video mode\n"); exit(1); }
    mouse_init();
    printf("video: mode %x %dx%dx%d pitch %d; mouse %d wheel %d\n", vid.mode, vid.w, vid.h, vid.bpp, vid.pitch, has_mouse, has_wheel);
}
void SDL_GetWindowSize(SDL_Window *w, int *a, int *b) { *a = w->w; *b = w->h; }
void SDL_SetWindowTitle(SDL_Window *w, const char *t) { (void)w; (void)t; }
void SDL_DestroyWindow(SDL_Window *w) { (void)w; }

/* ================= surfaces ================= */
static SDL_PixelFormat f_argb = { 16, 8, 0, 24 }, f_rgba = { 24, 16, 8, 0 };
SDL_Surface *SDL_CreateRGBSurface(Uint32 f, int w, int h, int d, Uint32 rm, Uint32 gm, Uint32 bm, Uint32 am)
{
    (void)f; (void)d; (void)gm; (void)bm; (void)am;
    SDL_Surface *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->format = rm == 0xFF000000u ? &f_rgba : &f_argb;
    s->w = w; s->h = h; s->pitch = w * 4;
    s->pixels = calloc(w * h > 0 ? w * h : 1, 4);
    if (!s->pixels) { free(s); return NULL; }
    return s;
}
void SDL_FreeSurface(SDL_Surface *s) { if (s) { free(s->pixels); free(s); } }
Uint32 SDL_MapRGBA(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{ return (Uint32)r << f->rs | (Uint32)g << f->gs | (Uint32)b << f->bs | (Uint32)a << f->as; }
Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b) { return SDL_MapRGBA(f, r, g, b, 255); }
int SDL_SetColorKey(SDL_Surface *s, int on, Uint32 k) { s->has_key = on; s->key = k; return 0; }
/* pixel -> ARGB, with the colour key applied as alpha 0 */
static Uint32 s_argb(const SDL_Surface *s, Uint32 p)
{
    const SDL_PixelFormat *f = s->format;
    if (s->has_key && !((p ^ s->key) & ~(0xFFu << f->as))) p &= ~(0xFFu << f->as);
    return ((p >> f->as) & 255) << 24 | ((p >> f->rs) & 255) << 16 | ((p >> f->gs) & 255) << 8 | ((p >> f->bs) & 255);
}
SDL_Surface *SDL_ConvertSurfaceFormat(SDL_Surface *s, Uint32 fmt, Uint32 fl)
{
    (void)fl;
    SDL_Surface *d = SDL_CreateRGBSurface(0, s->w, s->h, 32, fmt == SDL_PIXELFORMAT_RGBA8888 ? 0xFF000000u : 0xFF0000u, 0, 0, 0);
    if (!d) return NULL;
    const Uint32 *a = s->pixels; Uint32 *b = d->pixels;
    for (int i = 0; i < s->w * s->h; i++) {
        Uint32 c = s_argb(s, a[i]);
        b[i] = SDL_MapRGBA(d->format, c >> 16, c >> 8, c, c >> 24);
    }
    return d;
}
int SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 c)
{
    int x0 = r ? r->x : 0, y0 = r ? r->y : 0, x1 = r ? r->x + r->w : s->w, y1 = r ? r->y + r->h : s->h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) ((Uint32 *)s->pixels)[y * s->w + x] = c;
    return 0;
}

static inline void copy32(Uint32 *d, const Uint32 *s, int n)
{ asm volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(n) : : "memory", "cc"); }
/* c over d; alpha 0..255 */
static inline Uint32 over(Uint32 d, Uint32 c, Uint32 a)
{
    a += a >> 7;                                  /* 0..256 */
    Uint32 rb = d & 0xFF00FF, g = d & 0xFF00, da = d >> 24;
    rb = (rb + ((((c & 0xFF00FF) - rb) * a) >> 8)) & 0xFF00FF;
    g  = (g + ((((c & 0xFF00) - g) * a) >> 8)) & 0xFF00;
    da += ((255 - da) * a) >> 8;
    return da << 24 | rb | g;
}
int SDL_BlitSurface(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, SDL_Rect *dr)
{
    int sx = sr ? sr->x : 0, sy = sr ? sr->y : 0, w = sr ? sr->w : s->w, h = sr ? sr->h : s->h;
    int dx = dr ? dr->x : 0, dy = dr ? dr->y : 0;
    if (s->format == &f_argb && !s->has_key && sx >= 0 && sy >= 0 && dx >= 0 && dy >= 0 &&
        sx + w <= s->w && sy + h <= s->h && dx + w <= d->w && dy + h <= d->h) {   /* sprite sheets */
        for (int y = 0; y < h; y++) {
            const Uint32 *a = (Uint32 *)s->pixels + (sy + y) * s->w + sx;
            Uint32 *q = (Uint32 *)d->pixels + (dy + y) * d->w + dx;
            for (int x = 0; x < w; x++) {
                Uint32 c = a[x];
                if (c >= 0xFF000000u) q[x] = c;
                else if (c >> 24) q[x] = over(q[x], c, c >> 24);
            }
        }
        return 0;
    }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int ax = sx + x, ay = sy + y, bx = dx + x, by = dy + y;
        if (ax < 0 || ay < 0 || ax >= s->w || ay >= s->h || bx < 0 || by < 0 || bx >= d->w || by >= d->h) continue;
        Uint32 c = s_argb(s, ((Uint32 *)s->pixels)[ay * s->w + ax]);
        Uint32 *q = (Uint32 *)d->pixels + by * d->w + bx;
        if (c >> 24) *q = over(*q, c, c >> 24);   /* both sides are ARGB here */
    }
    return 0;
}
int SDL_SaveBMP(SDL_Surface *s, const char *path)
{
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    int row = (s->w * 3 + 3) & ~3; Uint32 v[13] = { 0 };
    v[0] = 54 + row * s->h; v[2] = 54; v[3] = 40; v[4] = s->w; v[5] = s->h; v[6] = 1 | 24 << 16; v[8] = row * s->h;
    fwrite("BM", 1, 2, f); fwrite(v, 4, 13, f);
    Uint8 *b = calloc(row, 1);
    for (int y = s->h - 1; y >= 0 && b; y--) {
        for (int x = 0; x < s->w; x++) {
            Uint32 c = s_argb(s, ((Uint32 *)s->pixels)[y * s->w + x]);
            b[x*3] = c; b[x*3+1] = c >> 8; b[x*3+2] = c >> 16;
        }
        fwrite(b, 1, row, f);
    }
    free(b); fclose(f);
    return 0;
}

/* ================= textures / renderer ================= */
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int i, Uint32 f)
{
    (void)i; (void)f;
    back.w = w->w; back.h = w->h; back.px = calloc(w->w * w->h, 4);
    if (!back.px) { fprintf(stderr, "Out of memory\n"); exit(1); }
    back.clip = (SDL_Rect){ 0, 0, w->w, w->h };
    ren.t = &back; ren.col = 0xFF000000u;
    return &ren;
}
void SDL_DestroyRenderer(SDL_Renderer *r) { (void)r; }
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 fmt, int acc, int w, int h)
{
    (void)r; (void)fmt;
    SDL_Texture *t = calloc(1, sizeof *t); if (!t) return NULL;
    t->w = w; t->h = h; t->r = t->g = t->b = t->a = 255; t->target = acc == SDL_TEXTUREACCESS_TARGET;
    t->clip = (SDL_Rect){ 0, 0, w, h };
    t->px = calloc(w * h > 0 ? w * h : 1, 4);
    if (!t->px) { free(t); return NULL; }
    return t;
}
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *r, SDL_Surface *s)
{
    if (!s) return NULL;
    SDL_Texture *t = SDL_CreateTexture(r, 0, 0, s->w, s->h); if (!t) return NULL;
    t->mode = SDL_BLENDMODE_BLEND; t->opaque = 1;
    if (s->format == &f_argb) {
        const Uint32 *a = s->pixels; Uint32 *b = t->px, all = 0xFFFFFFFFu, key = s->key & 0xFFFFFF;
        int n = s->w * s->h;
        if (s->has_key)
            for (int i = 0; i < n; i++) {
                Uint32 c = a[i];
                if ((c & 0xFFFFFF) == key) c = key;
                b[i] = c; all &= c;
            }
        else {
            copy32(b, a, n);
            for (int i = 0; i < n; i++) all &= a[i];
        }
        t->opaque = all >> 24 == 255;
        return t;
    }
    for (int i = 0; i < s->w * s->h; i++)
        if (((t->px[i] = s_argb(s, ((Uint32 *)s->pixels)[i])) >> 24) != 255) t->opaque = 0;
    return t;
}
void SDL_DestroyTexture(SDL_Texture *t) { if (t) { if (ren.t == t) ren.t = &back; free(t->px); free(t); } }
int SDL_SetTextureBlendMode(SDL_Texture *t, SDL_BlendMode m) { if (t) t->mode = m; return 0; }
int SDL_SetTextureColorMod(SDL_Texture *t, Uint8 r, Uint8 g, Uint8 b) { if (t) { t->r = r; t->g = g; t->b = b; } return 0; }
int SDL_SetTextureAlphaMod(SDL_Texture *t, Uint8 a) { if (t) t->a = a; return 0; }
int SDL_SetRenderTarget(SDL_Renderer *r, SDL_Texture *t)
{ r->t = t ? t : &back; if (t) t->clip = (SDL_Rect){ 0, 0, t->w, t->h }; return 0; }
int SDL_RenderSetClipRect(SDL_Renderer *r, const SDL_Rect *c)
{
    SDL_Texture *t = r->t; int x0 = 0, y0 = 0, x1 = t->w, y1 = t->h;
    if (c) {
        if (c->x > x0) x0 = c->x;
        if (c->y > y0) y0 = c->y;
        if (c->x + c->w < x1) x1 = c->x + c->w;
        if (c->y + c->h < y1) y1 = c->y + c->h;
    }
    t->clip = (SDL_Rect){ x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0 };
    return 0;
}
int SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 R, Uint8 G, Uint8 B, Uint8 A)
{ r->col = (Uint32)A << 24 | (Uint32)R << 16 | (Uint32)G << 8 | B; return 0; }
int SDL_SetRenderDrawBlendMode(SDL_Renderer *r, SDL_BlendMode m) { r->mode = m; return 0; }

static inline void fill32(Uint32 *d, Uint32 c, int n)
{ asm volatile("cld; rep stosl" : "+D"(d), "+c"(n) : "a"(c) : "memory", "cc"); }

/* Plain loops: DOSBox runs REPE CMPS/SCAS far slower than REP MOVS/STOS. */
static int same32(const Uint32 *a, const Uint32 *b, int n)
{
    for (; n >= 4; n -= 4, a += 4, b += 4)
        if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) return 0;
    while (n-- > 0) if (*a++ != *b++) return 0;
    return 1;
}
static int run32(const Uint32 *p, int n)             /* length of the run of p[0] */
{
    Uint32 c = *p; int i = 1;
    for (; i + 4 <= n; i += 4)
        if ((p[i] ^ c) | (p[i+1] ^ c) | (p[i+2] ^ c) | (p[i+3] ^ c)) break;
    while (i < n && p[i] == c) i++;
    return i;
}

static void fill(SDL_Renderer *r, int x, int y, int w, int h, SDL_BlendMode m)
{
    SDL_Texture *t = r->t; const SDL_Rect *c = &t->clip;
    int x1 = x + w, y1 = y + h;
    if (x < c->x) x = c->x;
    if (y < c->y) y = c->y;
    if (x1 > c->x + c->w) x1 = c->x + c->w;
    if (y1 > c->y + c->h) y1 = c->y + c->h;
    if (x >= x1) return;
    Uint32 a = r->col >> 24;
    if (m == SDL_BLENDMODE_BLEND && a == 0) return;
    for (; y < y1; y++) {
        Uint32 *d = t->px + y * t->w + x;
        if (m == SDL_BLENDMODE_NONE || a == 255) fill32(d, r->col, x1 - x);
        else for (int left = x1 - x; left > 0; ) {   /* tint whole runs of equal pixels */
            int run = left > 3 && d[1] == d[0] && d[2] == d[0] ? run32(d, left) : 1;
            Uint32 c = over(d[0], r->col, a);
            if (run > 1) fill32(d, c, run); else *d = c;
            d += run; left -= run;
        }
    }
}
int SDL_RenderClear(SDL_Renderer *r) { fill32(r->t->px, r->col, r->t->w * r->t->h); return 0; }
int SDL_RenderFillRect(SDL_Renderer *r, const SDL_Rect *q)
{ if (q) fill(r, q->x, q->y, q->w, q->h, r->mode); else fill(r, 0, 0, r->t->w, r->t->h, r->mode); return 0; }
int SDL_RenderDrawPoint(SDL_Renderer *r, int x, int y) { fill(r, x, y, 1, 1, r->mode); return 0; }
int SDL_RenderDrawRect(SDL_Renderer *r, const SDL_Rect *q)
{
    SDL_Rect f = q ? *q : (SDL_Rect){ 0, 0, r->t->w, r->t->h };
    if (f.w <= 0 || f.h <= 0) return 0;
    fill(r, f.x, f.y, f.w, 1, r->mode);
    if (f.h > 1) fill(r, f.x, f.y + f.h - 1, f.w, 1, r->mode);
    fill(r, f.x, f.y + 1, 1, f.h - 2, r->mode);
    if (f.w > 1) fill(r, f.x + f.w - 1, f.y + 1, 1, f.h - 2, r->mode);
    return 0;
}
int SDL_RenderDrawLine(SDL_Renderer *r, int x0, int y0, int x1, int y1)
{
    if (y0 == y1) { fill(r, x0 < x1 ? x0 : x1, y0, abs(x1 - x0) + 1, 1, r->mode); return 0; }
    if (x0 == x1) { fill(r, x0, y0 < y1 ? y0 : y1, 1, abs(y1 - y0) + 1, r->mode); return 0; }
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        fill(r, x0, y0, 1, 1, r->mode);
        if (x0 == x1 && y0 == y1) return 0;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

static inline Uint32 modulate(Uint32 c, const SDL_Texture *t)
{
    return ((c >> 24) * t->a / 255) << 24 | ((c >> 16 & 255) * t->r / 255) << 16 |
           ((c >> 8 & 255) * t->g / 255) << 8 | ((c & 255) * t->b / 255);
}
static inline void put(Uint32 *d, Uint32 c, int blend)
{
    Uint32 a = c >> 24;
    if (!blend || a == 255) *d = c;
    else if (a) *d = over(*d, c, a);
}
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *sr, const SDL_Rect *dr)
{
    if (!t) return -1;
    SDL_Texture *o = r->t; const SDL_Rect *cl = &o->clip;
    SDL_Rect s = sr ? *sr : (SDL_Rect){ 0, 0, t->w, t->h }, d = dr ? *dr : (SDL_Rect){ 0, 0, o->w, o->h };
    if (s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0) return 0;
    /* Source rect off the texture: trim it and the destination in proportion */
    if (s.x < 0 || s.y < 0 || s.x + s.w > t->w || s.y + s.h > t->h) {
        int sx0 = s.x < 0 ? 0 : s.x, sy0 = s.y < 0 ? 0 : s.y;
        int sx1 = s.x + s.w > t->w ? t->w : s.x + s.w, sy1 = s.y + s.h > t->h ? t->h : s.y + s.h;
        if (sx0 >= sx1 || sy0 >= sy1) return 0;
        int nx = d.x + (sx0 - s.x) * d.w / s.w, ny = d.y + (sy0 - s.y) * d.h / s.h;
        d.w = (sx1 - sx0) * d.w / s.w; d.h = (sy1 - sy0) * d.h / s.h; d.x = nx; d.y = ny;
        s = (SDL_Rect){ sx0, sy0, sx1 - sx0, sy1 - sy0 };
        if (d.w <= 0 || d.h <= 0) return 0;
    }
    int x0 = d.x < cl->x ? cl->x : d.x, y0 = d.y < cl->y ? cl->y : d.y;
    int x1 = d.x + d.w > cl->x + cl->w ? cl->x + cl->w : d.x + d.w;
    int y1 = d.y + d.h > cl->y + cl->h ? cl->y + cl->h : d.y + d.h;
    if (x0 >= x1 || y0 >= y1) return 0;
    int n = x1 - x0, blend = t->mode == SDL_BLENDMODE_BLEND;
    int mod = (t->r & t->g & t->b & t->a) != 255;
    if (s.w == d.w && s.h == d.h) {
        for (int y = y0; y < y1; y++) {
            const Uint32 *a = t->px + (s.y + y - d.y) * t->w + s.x + x0 - d.x;
            Uint32 *b = o->px + y * o->w + x0;
            if (mod) for (int i = 0; i < n; i++) { if (!blend || a[i] >> 24) put(b + i, modulate(a[i], t), blend); }
            else if (!blend || t->opaque) copy32(b, a, n);
            else for (int i = 0; i < n; i++) put(b + i, a[i], 1);
        }
        return 0;
    }
    /* Scale each source row once; shafts repeat one row over hundreds of lines */
    static Uint32 line[2048];
    static struct { short x, n; int solid; } span[2048];
    int ns = 0;
    if (n > 2048) return -1;
    Uint32 stx = ((Uint32)s.w << 16) / d.w, sty = ((Uint32)s.h << 16) / d.h;
    int have = -1, solid = !blend || (t->opaque && t->a == 255);
    for (int y = y0; y < y1; y++) {
        int sy = s.y + (int)(((unsigned long long)(y - d.y) * sty) >> 16);
        Uint32 *b = o->px + y * o->w + x0;
        int fresh = sy != have;
        if (fresh) {
            const Uint32 *a = t->px + sy * t->w + s.x;
            have = sy;
            if (s.w == d.w) copy32(line, a + x0 - d.x, n);
            else if (stx < 0x4000) {         /* 4x or wider: fill per source pixel */
                for (int i = 0; i < n; ) {
                    int k = (int)(((unsigned long long)(x0 - d.x + i) * stx) >> 16), j = n;
                    Uint32 c = a[k];
                    while (++k < s.w && a[k] == c) ;
                    if (k < s.w) {
                        j = (int)((((unsigned long long)k << 16) + stx - 1) / stx) - (x0 - d.x);
                        if (j > n) j = n;
                        if (j <= i) j = i + 1;
                    }
                    fill32(line + i, c, j - i);
                    i = j;
                }
            } else {
                unsigned long long fx = (unsigned long long)(x0 - d.x) * stx;
                for (int i = 0; i < n; i++, fx += stx) line[i] = a[(Uint32)(fx >> 16)];
            }
            if (mod) for (int i = 0; i < n; i++) line[i] = modulate(line[i], t);
        }
        if (solid) { copy32(b, line, n); continue; }
        if (fresh) {                         /* split into opaque / blended spans */
            ns = 0;
            for (int i = 0; i < n; ) {
                Uint32 k = line[i] >> 24; int j = i;
                k = k == 255 ? 2 : k ? 1 : 0;
                while (j < n && (line[j] >> 24 == 255 ? 2 : line[j] >> 24 ? 1 : 0) == (int)k) j++;
                if (k) { span[ns].x = i; span[ns].n = j - i; span[ns++].solid = k == 2; }
                i = j;
            }
        }
        for (int k = 0; k < ns; k++) {
            int sx = span[k].x, sn = span[k].n;
            if (span[k].solid) copy32(b + sx, line + sx, sn);
            else for (int i = sx; i < sx + sn; i++) b[i] = over(b[i], line[i], line[i] >> 24);
        }
    }
    return 0;
}
int SDL_RenderReadPixels(SDL_Renderer *r, const SDL_Rect *q, Uint32 fmt, void *px, int pitch)
{
    (void)q; (void)fmt;
    for (int y = 0; y < r->t->h; y++) memcpy((Uint8 *)px + y * pitch, r->t->px + y * r->t->w, r->t->w * 4);
    return 0;
}

/* ================= cursor + present ================= */
static const char *const arrow_rows[] = {
"X           ","XX          ","X.X         ","X..X        ","X...X       ","X....X      ","X.....X     ",
"X......X    ","X.......X   ","X........X  ","X.....XXXXX ","X..X..X     ","X.X X..X    ","XX  X..X    ",
"X    X..X   ","     X..X   ","      XX    " };
static const char *const cross_rows[] = {
"      ...      ","      .X.      ","      .X.      ","      .X.      ","      .X.      ","      .X.      ",
".......X.......",".XXXXXXXXXXXXX.",".......X.......","      .X.      ","      .X.      ","      .X.      ",
"      .X.      ","      .X.      ","      ...      " };
static SDL_Cursor c_arrow = { 0, 0, 12, 17, arrow_rows }, c_cross = { 7, 7, 15, 15, cross_rows };
SDL_Cursor *SDL_CreateSystemCursor(SDL_SystemCursor id) { return id == SDL_SYSTEM_CURSOR_CROSSHAIR ? &c_cross : &c_arrow; }
void SDL_SetCursor(SDL_Cursor *c) { cursor = c; }
SDL_Cursor *SDL_GetCursor(void) { return cursor; }
int SDL_ShowCursor(int on) { cursor_on = on; return on; }

void SDL_RenderPresent(SDL_Renderer *r)
{
    (void)r;
    if (!vid.active) return;
    if (!vid.shown) show_screen();
    n_drawn++;
    static Uint32 save[17 * 17], row32[1280];
    int cur = cursor_on && cursor && has_mouse, ox = 0, oy = 0;
    if (cur) {                               /* composite, present, restore */
        ox = mx - cursor->hx; oy = my - cursor->hy;
        for (int y = 0; y < cursor->h; y++) for (int x = 0; x < cursor->w; x++) {
            if (ox + x < 0 || oy + y < 0 || ox + x >= back.w || oy + y >= back.h) continue;
            Uint32 *p = back.px + (oy + y) * back.w + ox + x; save[y * 17 + x] = *p;
            char ch = cursor->rows[y][x];
            if (ch == 'X') *p = 0xFF000000u; else if (ch == '.') *p = 0xFFFFFFFFu;
        }
    }
    int ds = _my_ds(), n = vid.w;
    static Uint32 *shown;
    if (!shown && vid.bpp != 32) {
        shown = malloc(n * vid.h * 4);
        if (!shown) { SDL_Quit(); fprintf(stderr, "Out of memory\n"); exit(1); }
        memset(shown, 0xA5, n * vid.h * 4);                  /* matches nothing: alpha is 255 */
    }
    for (int y = 0; y < vid.h; y++) {
        const Uint32 *s = back.px + y * back.w;
        if (vid.bpp == 32) { _movedatal(ds, (unsigned)s, vid.sel, y * vid.pitch, n); continue; }
        if (same32(shown + y * n, s, n)) continue;           /* row already on screen */
        copy32(shown + y * n, s, n);
        if (vid.bpp == 24) {
            Uint8 *d = (Uint8 *)row32;
            for (int x = 0; x < n; x++, d += 3) { d[0] = s[x]; d[1] = s[x] >> 8; d[2] = s[x] >> 16; }
            movedata(ds, (unsigned)row32, vid.sel, y * vid.pitch, n * 3);
        } else {
            Uint16 *d = (Uint16 *)row32;
            for (int x = 0; x < n; x++) {
                Uint32 c = s[x];
                d[x] = (c >> 16 & 255) >> vid.rl << vid.rs | (c >> 8 & 255) >> vid.gl << vid.gs | (c & 255) >> vid.bl << vid.bs;
            }
            _movedatal(ds, (unsigned)row32, vid.sel, y * vid.pitch, n / 2);
        }
    }
    if (cur)
        for (int y = 0; y < cursor->h; y++) for (int x = 0; x < cursor->w; x++)
            if (ox + x >= 0 && oy + y >= 0 && ox + x < back.w && oy + y < back.h)
                back.px[(oy + y) * back.w + ox + x] = save[y * 17 + x];
    DOS_AudioPump();
}

/* ================= pacing ================= */
/* The game advances its clock once per loop and assumes 60 loops a second.
 * SDL_Delay() holds the loop to that schedule; when the machine is too slow
 * the loop checks DOS_FrameBehind() and skips drawing, not simulation. */
static uclock_t due;
static int skipped;
int DOS_FrameBehind(void)
{
    if (!vid.active || !due) return 0;
    if (uclock() > due + UCLOCKS_PER_SEC / 60 && skipped < 5) { skipped++; return 1; }
    skipped = 0;
    return 0;
}
void pace_report(void)
{
    double s = (double)(uclock() - t_start) / UCLOCKS_PER_SEC;
    if (t_start && s > 0) printf("pace: %.1f s, %.1f ticks/s, %.1f frames drawn/s\n", s, n_loops / s, n_drawn / s);
}
void SDL_Delay(Uint32 ms)
{
    (void)ms;
    uclock_t now = uclock();
    if (!t_start) t_start = now;
    n_loops++;
    DOS_AudioPump();
    if (!due || now > due + UCLOCKS_PER_SEC / 4 || now + UCLOCKS_PER_SEC < due) due = now;  /* resync */
    due += UCLOCKS_PER_SEC / 60;
    /* Spin: __dpmi_yield() halts until the next 18.2 Hz tick under CWSDPMI. */
    while (uclock() < due) ;
}

/* ================= input ================= */
#define QN 64
static SDL_Event q[QN]; static int qh, qt;
static void push(const SDL_Event *e) { int n = (qt + 1) % QN; if (n != qh) { q[qt] = *e; qt = n; } }

SDL_Keymod SDL_GetModState(void)
{
    int f = _farpeekb(_dos_ds, 0x417);
    return ((f & 1) ? 2 : 0) | ((f & 2) ? 1 : 0) | ((f & 4) ? 0x40 : 0) | ((f & 8) ? 0x100 : 0);
}
static int keysym(int sc, int ch)
{
    static const char map[] = "\0\0331234567890-=\010\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    switch (sc) {
    case 0x47: case 0x77: return SDLK_HOME;   case 0x48: case 0x8D: return SDLK_UP;
    case 0x49: case 0x84: return SDLK_PAGEUP; case 0x4B: case 0x73: return SDLK_LEFT;
    case 0x4D: case 0x74: return SDLK_RIGHT;  case 0x4F: case 0x75: return SDLK_END;
    case 0x50: case 0x91: return SDLK_DOWN;   case 0x51: case 0x76: return SDLK_PAGEDOWN;
    case 0x53: return SDLK_DELETE;            case 0xE0: return ch == 13 ? SDLK_KP_ENTER : ch;
    case 0x4A: return '-';                    case 0x4E: return '+';
    case 0x85: case 0x87: case 0x89: return SDLK_F11;
    case 0x86: case 0x88: case 0x8A: return SDLK_F12;
    }
    if (sc >= 0x3B && sc <= 0x44) return SDLK_F1 + sc - 0x3B;
    if (sc >= 0x54 && sc <= 0x5D) return SDLK_F1 + sc - 0x54;     /* shift+Fn */
    if (sc >= 0x5E && sc <= 0x67) return SDLK_F1 + sc - 0x5E;     /* ctrl+Fn */
    if (ch >= 'A' && ch <= 'Z') return ch + 32;                   /* follow the layout */
    if (ch >= 'a' && ch <= 'z') return ch;
    return sc < (int)sizeof map ? map[sc] : 0;
}
static void pump(void)
{
    SDL_Event e;
    __dpmi_regs r;
    while (_bios_keybrd(_NKEYBRD_READY)) {
        unsigned k = _bios_keybrd(_NKEYBRD_READ); int sc = k >> 8 & 255, ch = k & 255;
        int numpad_digit = sc >= 0x47 && sc <= 0x53 && ch >= '0' && ch <= '9';
        memset(&e, 0, sizeof e); e.type = SDL_KEYDOWN;
        e.key.keysym.sym = numpad_digit ? ch : keysym(sc, ch);
        e.key.keysym.mod = SDL_GetModState();
        if (e.key.keysym.sym) push(&e);
        if (ch >= 32 && ch < 127) { memset(&e, 0, sizeof e); e.type = SDL_TEXTINPUT; e.text.text[0] = ch; push(&e); }
    }
    if (!has_mouse) return;
    mouse(3, 0, 0, 0, &r);
    int nx = r.x.cx, ny = r.x.dx, nb = r.x.bx & 7, wh = (signed char)r.h.bh;
    if (nx >= vid.w) nx = vid.w - 1;
    if (ny >= vid.h) ny = vid.h - 1;
    if (nx != mx || ny != my) {
        mx = nx; my = ny;
        memset(&e, 0, sizeof e); e.type = SDL_MOUSEMOTION; e.motion.x = mx; e.motion.y = my; push(&e);
    }
    /* Press/release counters catch clicks shorter than a frame. */
    static const Uint8 id[3] = { SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE };
    static uclock_t last[3]; static int lx[3], ly[3];
    for (int b = 0; b < 3; b++) {
        int was = mbtn >> b & 1, is = nb >> b & 1;
        mouse(5, b, 0, 0, &r); int presses = r.x.bx, px = r.x.cx, py = r.x.dx;
        mouse(6, b, 0, 0, &r); int rel = r.x.bx, ux = r.x.cx, uy = r.x.dx;
        memset(&e, 0, sizeof e); e.button.button = id[b];
        if (was && (rel || !is)) {
            e.type = SDL_MOUSEBUTTONUP; e.button.x = rel ? ux : mx; e.button.y = rel ? uy : my; push(&e); was = 0;
        }
        if (!was && (presses || is)) {
            uclock_t now = uclock();
            e.type = SDL_MOUSEBUTTONDOWN; e.button.x = presses ? px : mx; e.button.y = presses ? py : my;
            e.button.clicks = now - last[b] < UCLOCKS_PER_SEC / 2 && abs(lx[b] - e.button.x) < 5 && abs(ly[b] - e.button.y) < 5 ? 2 : 1;
            last[b] = now; lx[b] = e.button.x; ly[b] = e.button.y; push(&e); was = 1;
            if (!is) { e.type = SDL_MOUSEBUTTONUP; e.button.x = mx; e.button.y = my; push(&e); was = 0; }
        }
        mbtn = (mbtn & ~(1 << b)) | was << b;
    }
    if (has_wheel && wh) { memset(&e, 0, sizeof e); e.type = SDL_MOUSEWHEEL; e.wheel.y = -wh; push(&e); }
}
int SDL_PollEvent(SDL_Event *e)
{
    static int pumped;                      /* once per drain, so it terminates */
    if (qh == qt && !pumped && vid.shown) { pump(); pumped = 1; }
    if (qh == qt) { pumped = 0; return 0; }
    *e = q[qh]; qh = (qh + 1) % QN;
    return 1;
}

/* ================= text ================= */
typedef struct { Uint16 cp; Uint8 w, h; signed char l, t; Uint8 adv; Uint32 off; } Glyph;
struct _TTF_Font { int bold, size, asc, height; const Glyph *g; int n; const Uint8 *px; };
#include "font_data.h"
int TTF_Init(void) { return 0; }
void TTF_Quit(void) {}
void TTF_CloseFont(TTF_Font *f) { (void)f; }
TTF_Font *TTF_OpenFont(const char *file, int pt)
{
    int bold = strstr(file, "Bold") != NULL;
    for (int i = 0; i < (int)(sizeof fonts / sizeof fonts[0]); i++)
        if (fonts[i].bold == bold && fonts[i].size == pt) return (TTF_Font *)&fonts[i];
    return NULL;
}
static int utf8(const char **s)
{
    const Uint8 *p = (const Uint8 *)*s; int c = *p++;
    if (c >= 0xC0) {
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; c &= 0x3F >> n;
        while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    }
    *s = (const char *)p; return c;
}
static const Glyph *glyph(TTF_Font *f, int c)
{
    if (c >= 32 && c < 127) return &f->g[c - 32];
    for (int i = 95; i < f->n; i++) if (f->g[i].cp == c) return &f->g[i];
    return &f->g[f->n - 1];
}
int TTF_SizeUTF8(TTF_Font *f, const char *t, int *w, int *h)
{
    int x = 0, m = 0;
    while (*t) { const Glyph *g = glyph(f, utf8(&t)); if (x + g->l + g->w > m) m = x + g->l + g->w; x += g->adv; }
    if (w) *w = x > m ? x : m;
    if (h) *h = f->height;
    return 0;
}
SDL_Surface *TTF_RenderUTF8_Blended(TTF_Font *f, const char *t, SDL_Color c)
{
    int w, h, x = 0;
    if (!f || !t || !*t) return NULL;
    TTF_SizeUTF8(f, t, &w, &h);
    SDL_Surface *s = SDL_CreateRGBSurface(0, w, h, 32, 0xFF0000, 0, 0, 0); if (!s) return NULL;
    Uint32 rgb = (Uint32)c.r << 16 | (Uint32)c.g << 8 | c.b;
    while (*t) {
        const Glyph *g = glyph(f, utf8(&t));
        for (int j = 0; j < g->h; j++) for (int i = 0; i < g->w; i++) {
            int px = x + g->l + i, py = f->asc - g->t + j; Uint32 a = f->px[g->off + j * g->w + i];
            if (a && px >= 0 && py >= 0 && px < w && py < h) {
                Uint32 *d = (Uint32 *)s->pixels + py * w + px;
                if (a > *d >> 24) *d = a << 24 | rgb;
            }
        }
        x += g->adv;
    }
    return s;
}
