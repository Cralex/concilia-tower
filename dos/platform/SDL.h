/* The subset of the SDL2 API that ConciliaTower uses, implemented for
 * 32-bit protected-mode DOS (DJGPP) in dos_sdl.c / dos_audio.c. */
#ifndef DOS_SDL_H
#define DOS_SDL_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t Uint8; typedef uint16_t Uint16; typedef uint32_t Uint32;
typedef int16_t Sint16; typedef int32_t Sint32;
typedef enum { SDL_FALSE, SDL_TRUE } SDL_bool;
#define SDLCALL
#define SDL_VERSION_ATLEAST(a,b,c) ((a)==2 && (b)==0 && (c)<=12)
#define SDL_zero(x) memset(&(x), 0, sizeof(x))
#define SDL_ENABLE 1

typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { Uint8 r, g, b, a; } SDL_Color;
typedef enum { SDL_BLENDMODE_NONE, SDL_BLENDMODE_BLEND } SDL_BlendMode;
typedef struct { Uint8 rs, gs, bs, as; } SDL_PixelFormat;  /* channel shifts */
typedef struct {
    SDL_PixelFormat *format;
    int w, h, pitch;
    void *pixels;
    int has_key; Uint32 key;
} SDL_Surface;
typedef struct SDL_Texture SDL_Texture;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Window SDL_Window;
typedef struct SDL_Cursor SDL_Cursor;

#define SDL_PIXELFORMAT_ARGB8888 1
#define SDL_PIXELFORMAT_RGBA8888 2
#define SDL_TEXTUREACCESS_TARGET 2
#define SDL_ScaleModeNearest 0
#define SDL_INIT_AUDIO 0x10u
#define SDL_INIT_VIDEO 0x20u
#define SDL_WINDOWPOS_CENTERED 0
#define SDL_WINDOW_SHOWN 4u
#define SDL_WINDOW_RESIZABLE 0x20u
#define SDL_RENDERER_SOFTWARE 1u

int  SDL_Init(Uint32 flags);
int  SDL_InitSubSystem(Uint32 flags);
void SDL_QuitSubSystem(Uint32 flags);
Uint32 SDL_WasInit(Uint32 flags);
void SDL_Quit(void);
const char *SDL_GetError(void);
int  SDL_setenv(const char *k, const char *v, int ow);
int  SDL_OpenURL(const char *url);
void SDL_Delay(Uint32 ms);          /* frame pacer: see dos_sdl.c */
int  DOS_FrameBehind(void);         /* true = skip drawing to catch up */

SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f);
void SDL_GetWindowSize(SDL_Window *w, int *pw, int *ph);
void SDL_SetWindowTitle(SDL_Window *w, const char *t);
void SDL_DestroyWindow(SDL_Window *w);
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int idx, Uint32 flags);
void SDL_DestroyRenderer(SDL_Renderer *r);

SDL_Surface *SDL_CreateRGBSurface(Uint32 f, int w, int h, int depth, Uint32 rm, Uint32 gm, Uint32 bm, Uint32 am);
SDL_Surface *SDL_ConvertSurfaceFormat(SDL_Surface *s, Uint32 fmt, Uint32 flags);
void SDL_FreeSurface(SDL_Surface *s);
#define SDL_LockSurface(s)   ((void)(s), 0)
#define SDL_UnlockSurface(s) ((void)(s))
int  SDL_SetColorKey(SDL_Surface *s, int on, Uint32 key);
Uint32 SDL_MapRGB(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b);
Uint32 SDL_MapRGBA(const SDL_PixelFormat *f, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
int  SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 c);
int  SDL_BlitSurface(SDL_Surface *s, const SDL_Rect *sr, SDL_Surface *d, SDL_Rect *dr);
int  SDL_SaveBMP(SDL_Surface *s, const char *path);

SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 fmt, int access, int w, int h);
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *r, SDL_Surface *s);
void SDL_DestroyTexture(SDL_Texture *t);
int  SDL_SetTextureBlendMode(SDL_Texture *t, SDL_BlendMode m);
int  SDL_SetTextureColorMod(SDL_Texture *t, Uint8 r, Uint8 g, Uint8 b);
int  SDL_SetTextureAlphaMod(SDL_Texture *t, Uint8 a);
#define SDL_SetTextureScaleMode(t, m) ((void)(t), 0)

int SDL_SetRenderTarget(SDL_Renderer *r, SDL_Texture *t);
int SDL_RenderSetClipRect(SDL_Renderer *r, const SDL_Rect *c);
int SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 R, Uint8 G, Uint8 B, Uint8 A);
int SDL_SetRenderDrawBlendMode(SDL_Renderer *r, SDL_BlendMode m);
int SDL_RenderClear(SDL_Renderer *r);
int SDL_RenderFillRect(SDL_Renderer *r, const SDL_Rect *rc);
int SDL_RenderDrawRect(SDL_Renderer *r, const SDL_Rect *rc);
int SDL_RenderDrawLine(SDL_Renderer *r, int x0, int y0, int x1, int y1);
int SDL_RenderDrawPoint(SDL_Renderer *r, int x, int y);
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *s, const SDL_Rect *d);
int SDL_RenderReadPixels(SDL_Renderer *r, const SDL_Rect *rc, Uint32 fmt, void *px, int pitch);
void SDL_RenderPresent(SDL_Renderer *r);

typedef enum { SDL_SYSTEM_CURSOR_ARROW, SDL_SYSTEM_CURSOR_CROSSHAIR } SDL_SystemCursor;
SDL_Cursor *SDL_CreateSystemCursor(SDL_SystemCursor id);
void SDL_SetCursor(SDL_Cursor *c);
SDL_Cursor *SDL_GetCursor(void);
int SDL_ShowCursor(int on);

/* ---- events ---- */
enum { SDL_QUIT = 1, SDL_KEYDOWN, SDL_TEXTINPUT, SDL_MOUSEMOTION,
       SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP, SDL_MOUSEWHEEL, SDL_WINDOWEVENT };
#define SDL_WINDOWEVENT_SIZE_CHANGED 6
#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT 3
typedef Sint32 SDL_Keycode;
typedef int SDL_Keymod;
#define KMOD_SHIFT 0x0003
#define KMOD_CTRL  0x00C0
#define KMOD_ALT   0x0300
#define KMOD_GUI   0x0C00
#define SK(n) (0x40000000 | (n))
enum {
    SDLK_BACKSPACE = 8, SDLK_TAB = 9, SDLK_RETURN = 13, SDLK_ESCAPE = 27, SDLK_SPACE = 32,
    SDLK_PLUS = '+', SDLK_MINUS = '-', SDLK_EQUALS = '=', SDLK_BACKQUOTE = '`',
    SDLK_0 = '0', SDLK_1, SDLK_2, SDLK_3, SDLK_4, SDLK_5, SDLK_6, SDLK_7, SDLK_8, SDLK_9,
    SDLK_a = 'a', SDLK_b, SDLK_c, SDLK_d, SDLK_e, SDLK_f, SDLK_g, SDLK_h, SDLK_i, SDLK_j,
    SDLK_k, SDLK_l, SDLK_m, SDLK_n, SDLK_o, SDLK_p, SDLK_q, SDLK_r, SDLK_s, SDLK_t,
    SDLK_u, SDLK_v, SDLK_w, SDLK_x, SDLK_y, SDLK_z, SDLK_DELETE = 127,
    SDLK_F1 = SK(58), SDLK_F2, SDLK_F3, SDLK_F4, SDLK_F5, SDLK_F6, SDLK_F7, SDLK_F8,
    SDLK_F9, SDLK_F10, SDLK_F11, SDLK_F12,
    SDLK_HOME = SK(74), SDLK_PAGEUP = SK(75), SDLK_END = SK(77), SDLK_PAGEDOWN = SK(78),
    SDLK_RIGHT = SK(79), SDLK_LEFT = SK(80), SDLK_DOWN = SK(81), SDLK_UP = SK(82),
    SDLK_KP_ENTER = SK(88)
};
typedef union {
    Uint32 type;
    struct { Uint32 type; struct { SDL_Keycode sym; Uint16 mod; } keysym; } key;
    struct { Uint32 type; char text[32]; } text;
    struct { Uint32 type; int x, y; } motion;
    struct { Uint32 type; Uint8 button, clicks; int x, y; } button;
    struct { Uint32 type; int x, y; } wheel;
    struct { Uint32 type; Uint8 event; int data1, data2; } window;
} SDL_Event;
int SDL_PollEvent(SDL_Event *e);
SDL_Keymod SDL_GetModState(void);
#define SDL_StartTextInput() ((void)0)
#define SDL_StopTextInput()  ((void)0)

/* ---- audio ---- */
#define AUDIO_U8     0x0008
#define AUDIO_S16SYS 0x8010
typedef Uint32 SDL_AudioDeviceID;
typedef struct {
    int freq; Uint16 format; Uint8 channels; Uint16 samples;
    void (*callback)(void *ud, Uint8 *stream, int len); void *userdata;
} SDL_AudioSpec;
typedef struct SDL_RWops SDL_RWops;
typedef struct SDL_AudioStream SDL_AudioStream;
SDL_AudioDeviceID SDL_OpenAudioDevice(const char *n, int cap, const SDL_AudioSpec *want, SDL_AudioSpec *have, int chg);
void SDL_CloseAudioDevice(SDL_AudioDeviceID d);
void SDL_PauseAudioDevice(SDL_AudioDeviceID d, int on);
/* Mixing happens in the main thread (DOS_AudioPump), so nothing to lock. */
#define SDL_LockAudioDevice(d)   ((void)(d))
#define SDL_UnlockAudioDevice(d) ((void)(d))
void DOS_AudioPump(void);
SDL_RWops *SDL_RWFromConstMem(const void *p, int n);
SDL_AudioSpec *SDL_LoadWAV_RW(SDL_RWops *rw, int freesrc, SDL_AudioSpec *spec, Uint8 **buf, Uint32 *len);
void SDL_FreeWAV(Uint8 *b);
SDL_AudioStream *SDL_NewAudioStream(Uint16 sf, Uint8 sc, int sr, Uint16 df, Uint8 dc, int dr);
int  SDL_AudioStreamPut(SDL_AudioStream *s, const void *b, int len);
int  SDL_AudioStreamFlush(SDL_AudioStream *s);
int  SDL_AudioStreamAvailable(SDL_AudioStream *s);
int  SDL_AudioStreamGet(SDL_AudioStream *s, void *b, int len);
void SDL_FreeAudioStream(SDL_AudioStream *s);
#endif
