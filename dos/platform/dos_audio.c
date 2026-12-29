/* Sound Blaster output without interrupts: an auto-init DMA ring plays
 * continuously and DOS_AudioPump() (called from the frame loop) tops it up
 * behind the 8237's read position. Mixing therefore runs in normal code and
 * needs no locked memory. SB16 = 16-bit mono, SB 2.0/Pro = 8-bit mono. */
#include "SDL.h"
#include <stdio.h>
#include <stdlib.h>
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <time.h>
#include <sys/movedata.h>
#include <sys/farptr.h>

#define RING_SAMPLES 8192            /* 372 ms at 22050 Hz */
#define LEAD_SAMPLES 2646            /* keep 120 ms queued */

static struct {
    int open, base, irq, dma, bits, ss;      /* ss = bytes per sample */
    int sel; unsigned long phys;
    int wpos;                                /* next sample to write */
    Uint8 old_mask, old_mask2;
    SDL_AudioSpec spec;
} sb;

static int dsp_write(Uint8 v)
{
    for (long i = 0; i < 200000; i++)
        if (!(inportb(sb.base + 0xC) & 0x80)) { outportb(sb.base + 0xC, v); return 0; }
    return -1;
}
static int dsp_read(void)
{
    for (long i = 0; i < 200000; i++)
        if (inportb(sb.base + 0xE) & 0x80) return inportb(sb.base + 0xA);
    return -1;
}
static int dsp_reset(void)
{
    outportb(sb.base + 6, 1);
    uclock_t t = uclock(); while (uclock() - t < UCLOCKS_PER_SEC / 10000) ;
    outportb(sb.base + 6, 0);
    return dsp_read() == 0xAA ? 0 : -1;
}

static int ring_pos(void)        /* sample index the DMA is reading now */
{
    int hi = sb.dma >= 4, ch = sb.dma & 3;
    int cport = hi ? 0xC2 + ch * 4 : 1 + ch * 2, a, b;
    int tries = 0;
    do {                         /* two agreeing reads: the counter moves */
        outportb(hi ? 0xD8 : 0x0C, 0);
        a = inportb(cport); a |= inportb(cport) << 8;
        b = inportb(cport); b |= inportb(cport) << 8;
    } while (abs(a - b) > 16 && ++tries < 8);
    int left = (b + 1) & 0xFFFF;         /* in units of samples either way */
    return (RING_SAMPLES - left) & (RING_SAMPLES - 1);
}

static void ring_write(const Sint16 *s, int n)
{
    while (n > 0) {
        int run = RING_SAMPLES - sb.wpos; if (run > n) run = n;
        unsigned off = sb.wpos * sb.ss;
        if (sb.ss == 2) movedata(_my_ds(), (unsigned)s, sb.sel, off, run * 2);
        else {
            _farsetsel(sb.sel);
            for (int i = 0; i < run; i++) _farnspokeb(off + i, (Uint8)((s[i] >> 8) + 128));
        }
        sb.wpos = (sb.wpos + run) & (RING_SAMPLES - 1);
        s += run; n -= run;
    }
}

void DOS_AudioPump(void)
{
    static Sint16 buf[1024];
    if (!sb.open) return;
    if (sb.bits == 16) inportb(sb.base + 0xF); else inportb(sb.base + 0xE);  /* ack */
    int pos = ring_pos();
    int queued = (sb.wpos - pos) & (RING_SAMPLES - 1);
    if (queued > LEAD_SAMPLES + 1024) {      /* we stalled and were overtaken */
        sb.wpos = (pos + 256) & (RING_SAMPLES - 1);
        queued = 256;
    }
    while (queued < LEAD_SAMPLES) {
        int n = LEAD_SAMPLES - queued; if (n > 1024) n = 1024;
        sb.spec.callback(sb.spec.userdata, (Uint8 *)buf, n * 2);
        ring_write(buf, n);
        queued += n;
    }
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *nm, int cap, const SDL_AudioSpec *want, SDL_AudioSpec *have, int chg)
{
    (void)nm; (void)cap; (void)chg;
    static const Uint8 page[8] = { 0x87, 0x83, 0x81, 0x82, 0, 0x8B, 0x89, 0x8A };
    const char *e = getenv("BLASTER");
    int d8 = 1, d16 = -1;
    if (!e || sb.open) return 0;
    sb.irq = 5;
    for (const char *p = e; *p; p++) {
        if (p != e && p[-1] != ' ') continue;
        switch (*p | 0x20) {
        case 'a': sb.base = strtol(p + 1, NULL, 16); break;
        case 'i': sb.irq = atoi(p + 1); break;
        case 'd': d8 = atoi(p + 1); break;
        case 'h': d16 = atoi(p + 1); break;
        }
    }
    if (!sb.base || dsp_reset()) return 0;
    dsp_write(0xE1); int ver = dsp_read(); dsp_read();
    if (ver < 2) return 0;                              /* no auto-init DMA */
    if (ver >= 4 && d16 >= 5 && d16 <= 7) { sb.bits = 16; sb.dma = d16; }
    else { sb.bits = 8; sb.dma = d8; }
    if (sb.dma < 0 || sb.dma > 7 || sb.dma == 4 || sb.dma == 2) return 0;
    sb.ss = sb.bits / 8;

    /* DOS memory for the ring, aligned so it can't cross a 64K DMA page. */
    int bytes = RING_SAMPLES * sb.ss, sel;
    int seg = __dpmi_allocate_dos_memory(bytes * 2 / 16, &sel);
    if (seg < 0) return 0;
    sb.phys = ((unsigned long)seg * 16 + bytes - 1) & ~(unsigned long)(bytes - 1);
    sb.sel = __dpmi_allocate_ldt_descriptors(1);
    __dpmi_set_segment_base_address(sb.sel, sb.phys);
    __dpmi_set_segment_limit(sb.sel, bytes - 1);
    _farsetsel(sb.sel);
    for (int i = 0; i < bytes; i++) _farnspokeb(i, sb.bits == 16 ? 0 : 128);

    /* We never service the IRQ, so mask it at the PIC. */
    sb.old_mask = inportb(0x21); sb.old_mask2 = inportb(0xA1);
    if (sb.irq < 8) outportb(0x21, sb.old_mask | (1 << sb.irq));
    else outportb(0xA1, sb.old_mask2 | (1 << (sb.irq - 8)));

    int ch = sb.dma & 3, cnt = RING_SAMPLES - 1;
    if (sb.dma >= 4) {
        unsigned long wa = sb.phys >> 1;
        outportb(0xD4, 4 | ch); outportb(0xD8, 0); outportb(0xD6, 0x58 | ch);
        outportb(0xC0 + ch * 4, wa & 255); outportb(0xC0 + ch * 4, (wa >> 8) & 255);
        outportb(page[sb.dma], (sb.phys >> 16) & 255);
        outportb(0xC2 + ch * 4, cnt & 255); outportb(0xC2 + ch * 4, cnt >> 8);
        outportb(0xD4, ch);
    } else {
        outportb(0x0A, 4 | ch); outportb(0x0C, 0); outportb(0x0B, 0x58 | ch);
        outportb(ch * 2, sb.phys & 255); outportb(ch * 2, (sb.phys >> 8) & 255);
        outportb(page[sb.dma], (sb.phys >> 16) & 255);
        outportb(ch * 2 + 1, cnt & 255); outportb(ch * 2 + 1, cnt >> 8);
        outportb(0x0A, ch);
    }
    dsp_write(0xD1);                                    /* speaker on */
    int blk = RING_SAMPLES / 2 - 1;
    if (ver >= 4) {
        dsp_write(0x41); dsp_write(want->freq >> 8); dsp_write(want->freq & 255);
        dsp_write(sb.bits == 16 ? 0xB6 : 0xC6); dsp_write(sb.bits == 16 ? 0x10 : 0x00);
        dsp_write(blk & 255); dsp_write(blk >> 8);
    } else {
        dsp_write(0x40); dsp_write(256 - 1000000 / want->freq);
        dsp_write(0x48); dsp_write(blk & 255); dsp_write(blk >> 8);
        dsp_write(0x1C);
    }
    sb.spec = *want; if (have) *have = *want;
    sb.wpos = 0; sb.open = 1;
    printf("audio: Sound Blaster DSP %d at %x, %d-bit, DMA %d\n", ver, sb.base, sb.bits, sb.dma);
    return 1;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID d)
{
    (void)d;
    if (!sb.open) return;
    sb.open = 0;
    dsp_write(sb.bits == 16 ? 0xD5 : 0xD0);
    dsp_reset();
    dsp_write(0xD3);
    outportb(sb.dma >= 4 ? 0xD4 : 0x0A, 4 | (sb.dma & 3));
    if (sb.bits == 16) inportb(sb.base + 0xF); else inportb(sb.base + 0xE);
    outportb(0x21, sb.old_mask); outportb(0xA1, sb.old_mask2);
}
void SDL_PauseAudioDevice(SDL_AudioDeviceID d, int on) { (void)d; (void)on; }

/* ---- WAV decode: the game's sounds are all 8-bit mono PCM ---- */
struct SDL_RWops { const Uint8 *p; int n; };
SDL_RWops *SDL_RWFromConstMem(const void *p, int n)
{ SDL_RWops *r = malloc(sizeof *r); if (r) { r->p = p; r->n = n; } return r; }
static Uint32 rd32(const Uint8 *p) { Uint32 v; memcpy(&v, p, 4); return v; }
static Uint16 rd16(const Uint8 *p) { Uint16 v; memcpy(&v, p, 2); return v; }
SDL_AudioSpec *SDL_LoadWAV_RW(SDL_RWops *rw, int fs, SDL_AudioSpec *spec, Uint8 **buf, Uint32 *len)
{
    (void)fs;
    const Uint8 *p = rw->p; Uint32 n = rw->n, o = 12; int fmt = 0;
    free(rw);
    while (o + 8 <= n) {
        Uint32 cl = rd32(p + o + 4), left = n - o - 8;
        if (!memcmp(p + o, "fmt ", 4) && cl >= 16 && left >= 16) {
            int bits = rd16(p + o + 22);
            if (rd16(p + o + 8) != 1 || (bits != 8 && bits != 16)) return NULL;
            memset(spec, 0, sizeof *spec);
            spec->channels = rd16(p + o + 10); spec->freq = rd32(p + o + 12);
            spec->format = bits == 8 ? AUDIO_U8 : AUDIO_S16SYS;
            if (!spec->channels || spec->freq < 1000) return NULL;
            fmt = 1;
        } else if (!memcmp(p + o, "data", 4)) {
            if (!fmt) return NULL;
            if (cl > left) cl = left;
            if (!(*buf = malloc(cl ? cl : 1))) return NULL;
            memcpy(*buf, p + o + 8, cl); *len = cl;
            return spec;
        }
        if (cl > left) break;
        o += 8 + cl + (cl & 1);
    }
    return NULL;
}
void SDL_FreeWAV(Uint8 *b) { free(b); }

/* One-shot converter to mono S16 with linear interpolation. */
struct SDL_AudioStream { Uint16 sf; int sc, sr, dr, n; Sint16 *out; };
SDL_AudioStream *SDL_NewAudioStream(Uint16 sf, Uint8 sc, int sr, Uint16 df, Uint8 dc, int dr)
{
    (void)df; (void)dc;
    SDL_AudioStream *s = calloc(1, sizeof *s);
    if (s) { s->sf = sf; s->sc = sc; s->sr = sr; s->dr = dr; }
    return s;
}
static int samp(const SDL_AudioStream *s, const Uint8 *b, int i)
{
    if (s->sf == AUDIO_U8) return (b[i * s->sc] - 128) << 8;
    return (Sint16)rd16(b + i * s->sc * 2);
}
int SDL_AudioStreamPut(SDL_AudioStream *s, const void *b, int len)
{
    int in = len / (s->sc * (s->sf == AUDIO_U8 ? 1 : 2));
    int n = (int)((long long)in * s->dr / s->sr);
    if (n <= 0 || !(s->out = malloc(n * 2))) return -1;
    Uint32 step = (Uint32)(((unsigned long long)s->sr << 16) / s->dr);
    unsigned long long pos = 0;
    if (s->sf == AUDIO_U8 && s->sc == 1) {      /* every sound in the game */
        const Uint8 *p = b; Uint32 f = 0; int k = 0;
        for (int i = 0; i < n; i++) {
            int v = p[k] - 128, w = (k + 1 < in ? p[k + 1] : p[k]) - 128;
            s->out[i] = (Sint16)((v << 8) + (((w - v) * (int)f) >> 8));
            f += step; k += f >> 16; f &= 0xFFFF;
            if (k >= in) k = in - 1;
        }
        s->n = n * 2;
        return 0;
    }
    for (int i = 0; i < n; i++, pos += step) {
        int k = (int)(pos >> 16), f = (int)(pos & 0xFFFF) >> 1;
        if (k >= in) k = in - 1;
        int a = samp(s, b, k), c = k + 1 < in ? samp(s, b, k + 1) : a;
        s->out[i] = (Sint16)(a + (((c - a) * f) >> 15));
    }
    s->n = n * 2;
    return 0;
}
int SDL_AudioStreamFlush(SDL_AudioStream *s) { (void)s; return 0; }
int SDL_AudioStreamAvailable(SDL_AudioStream *s) { return s->n; }
int SDL_AudioStreamGet(SDL_AudioStream *s, void *b, int len) { memcpy(b, s->out, len); return len; }
void SDL_FreeAudioStream(SDL_AudioStream *s) { if (s) { free(s->out); free(s); } }
