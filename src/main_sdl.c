/* DRUMSEQ - capa de plataforma SDL 1.2 para la Anbernic RG35XX (GarlicOS). */
#include <SDL/SDL.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core.h"

static App *app;
static FILE *logf;
static volatile int g_sig;
static void on_signal(int s) { (void)s; g_sig = 1; }

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    app_audio(app, (int16_t *)stream, len / 4);
}
static void lock_fn(void) { SDL_LockAudio(); }
static void unlock_fn(void) { SDL_UnlockAudio(); }

static Uint32 pal[NCOLORS];
static int keymap[B_COUNT];

#ifdef DSQ_SELFTEST
/* solo para pruebas en el PC: inyecta teclas y guarda una captura */
static void push_key(int sym, int down)
{
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.keysym.sym = (SDLKey)sym;
    SDL_PushEvent(&e);
}
static void selftest_learn(int *n)
{
    if (*n % 12 == 0 && *n / 12 < B_COUNT) push_key('a' + *n / 12, 1);
    (*n)++;
}
static void selftest_run(SDL_Surface *scr, int frame, int *run)
{
    int i;
    for (i = 0; i < B_COUNT; i++) { (void)i; }
    if (frame == 10) { push_key('a' + B_START, 1); push_key('a' + B_START, 0); }
    if (frame == 40) { push_key('a' + B_B, 1); push_key('a' + B_DOWN, 1); push_key('a' + B_DOWN, 0); push_key('a' + B_B, 0); }
    if (frame == 60) { push_key('a' + B_DOWN, 1); push_key('a' + B_DOWN, 0); push_key('a' + B_A, 1); push_key('a' + B_A, 0); }
    if (frame == 150) SDL_SaveBMP(scr, "/tmp/dsq_sdl.bmp");
    if (frame == 160) *run = 0;
}
#endif

static void present(SDL_Surface *s, const uint8_t *px)
{
    int x, y, bpp = s->format->BytesPerPixel;
    int sc = (s->w >= 2 * W && s->h >= 2 * H) ? 2 : 1;
    int ox = (s->w - W * sc) / 2, oy = (s->h - H * sc) / 2;
    if (SDL_MUSTLOCK(s)) SDL_LockSurface(s);
    for (y = 0; y < H; y++) {
        int dy;
        for (dy = 0; dy < sc; dy++) {
            Uint8 *row = (Uint8 *)s->pixels + (size_t)(oy + y * sc + dy) * s->pitch + (size_t)ox * bpp;
            if (bpp == 2) {
                Uint16 *r = (Uint16 *)row;
                for (x = 0; x < W; x++) { Uint16 c = (Uint16)pal[px[y * W + x]]; r[x * sc] = c; if (sc == 2) r[x * sc + 1] = c; }
            } else if (bpp == 4) {
                Uint32 *r = (Uint32 *)row;
                for (x = 0; x < W; x++) { Uint32 c = pal[px[y * W + x]]; r[x * sc] = c; if (sc == 2) r[x * sc + 1] = c; }
            }
        }
    }
    if (SDL_MUSTLOCK(s)) SDL_UnlockSurface(s);
    SDL_Flip(s);
}

static int load_keys(void)
{
    FILE *f = fopen("keys.cfg", "r");
    int n = 0, b, k;
    char name[32];
    for (b = 0; b < B_COUNT; b++) keymap[b] = -1;
    if (!f) return 0;
    while (fscanf(f, "%31s %d", name, &k) == 2) {
        for (b = 0; b < B_COUNT; b++) if (!strcmp(name, BUTTON_NAMES[b])) { keymap[b] = k; n++; }
    }
    fclose(f);
    return n == B_COUNT;
}

static void save_keys(void)
{
    FILE *f = fopen("keys.cfg", "w");
    int b;
    if (!f) return;
    for (b = 0; b < B_COUNT; b++) fprintf(f, "%s %d\n", BUTTON_NAMES[b], keymap[b]);
    fclose(f);
}

/* pantalla de configuracion de botones: se pide cada boton una vez */
static int learn_keys(SDL_Surface *scr, uint8_t *px)
{
    int b;
    for (b = 0; b < B_COUNT; b++) keymap[b] = -1;
    for (b = 0; b < B_COUNT; b++) {
        int done = 0;
        Uint32 t0 = SDL_GetTicks();
        while (!done) {
            SDL_Event e;
            char line[64];
            ui_clear(px, C_BG);
            ui_text(px, 8, 20, "DRUMSEQ  CONFIGURAR BOTONES", C_TEXT);
            ui_text(px, 8, 44, "Apreta el boton que se pide:", C_DIM);
            snprintf(line, sizeof line, "%d/%d   %s", b + 1, B_COUNT, BUTTON_NAMES[b]);
            ui_text(px, 8, 80, line, C_CURSOR);
            ui_text(px, 8, 170, "Si un boton no responde, espera", C_DIM);
            ui_text(px, 8, 180, "20 segundos y se salta.", C_DIM);
            ui_text(px, 8, 200, "(se guarda en keys.cfg; borra el", C_DIM);
            ui_text(px, 8, 210, " archivo para repetirlo)", C_DIM);
            if (SDL_GetTicks() - t0 > 20000) { keymap[b] = -1; done = 1; if (logf) { fprintf(logf, "learn %s saltado\n", BUTTON_NAMES[b]); fflush(logf); } }
            present(scr, px);
#ifdef DSQ_SELFTEST
            { static int ln = 0; selftest_learn(&ln); }
#endif
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) return 0;
                if (e.type == SDL_KEYDOWN) {
                    int k = (int)e.key.keysym.sym, j, dup = 0;
                    for (j = 0; j < b; j++) if (keymap[j] == k) dup = 1;
                    if (logf) { fprintf(logf, "learn %s -> %d\n", BUTTON_NAMES[b], k); fflush(logf); }
                    if (!dup) { keymap[b] = k; done = 1; }
                }
            }
            SDL_Delay(20);
        }
        SDL_Delay(250);
        { SDL_Event e; while (SDL_PollEvent(&e)) { } }
    }
    save_keys();
    return 1;
}

int main(int argc, char **argv)
{
    SDL_Surface *scr;
    SDL_AudioSpec want, got;
    uint8_t *px = (uint8_t *)malloc((size_t)W * H);
    int i, run = 1, have_audio = 0;
    Uint32 last;
    (void)argc; (void)argv;

    logf = fopen("log.txt", "w");
    if (logf) { fprintf(logf, "drumseq arranca\n"); fflush(logf); }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) {
        if (logf) fprintf(logf, "SDL_Init con audio fallo: %s\n", SDL_GetError());
        if (SDL_Init(SDL_INIT_VIDEO) < 0) return 1;
    }
    scr = SDL_SetVideoMode(640, 480, 16, SDL_SWSURFACE);
    if (!scr) { if (logf) fprintf(logf, "SetVideoMode fallo: %s\n", SDL_GetError()); return 2; }
    if (logf) fprintf(logf, "video %dx%d bpp %d\n", scr->w, scr->h, scr->format->BitsPerPixel);
    SDL_ShowCursor(0);
    SDL_EnableKeyRepeat(0, 0);
    for (i = 0; i < NCOLORS; i++) pal[i] = SDL_MapRGB(scr->format, PALETTE[i][0], PALETTE[i][1], PALETTE[i][2]);

    app = app_new(".");
    if (!app) return 3;
    app_set_lock(lock_fn, unlock_fn);

    memset(&want, 0, sizeof want);
    want.freq = SR;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_cb;
    if (SDL_OpenAudio(&want, &got) == 0) {
        have_audio = 1;
        if (logf) fprintf(logf, "audio %d Hz ch %d fmt %d buf %d\n", got.freq, got.channels, got.format, got.samples);
        SDL_PauseAudio(0);
    } else if (logf) fprintf(logf, "audio fallo: %s\n", SDL_GetError());

    if (!load_keys()) { if (!learn_keys(scr, px)) run = 0; }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    last = SDL_GetTicks();
    while (run && !app_wants_quit(app) && !g_sig) {
        SDL_Event e;
#ifdef DSQ_SELFTEST
        { static int fr = 0; selftest_run(scr, fr++, &run); }
#endif
        Uint32 now;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) run = 0;
            else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                int k = (int)e.key.keysym.sym, b;
                for (b = 0; b < B_COUNT; b++) if (keymap[b] == k) app_button(app, b, e.type == SDL_KEYDOWN);
            }
        }
        now = SDL_GetTicks();
        app_tick(app, (int)(now - last));
        last = now;
        app_render(app, px);
        present(scr, px);
        SDL_Delay(16);
    }
    app_save(app);
    if (have_audio) SDL_CloseAudio();
    app_free(app);
    SDL_Quit();
    if (logf) { fprintf(logf, "fin\n"); fclose(logf); }
    free(px);
    return 0;
}
