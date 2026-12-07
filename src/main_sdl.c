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

#define NALIAS 4
static Uint32 pal[NCOLORS];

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

/* entradas: teclado (codigo = tecla SDL), joystick boton (10000+n), hat (20000+dir), eje (30000+2*eje+(+))
   Cada boton acepta varios codigos; por defecto trae alias comunes de las consolas Anbernic/Miyoo. */
static int keymap[B_COUNT][NALIAS];
static const int DEFKEYS[B_COUNT][NALIAS] = {
    /* ARRIBA  */ {273, 20001, 30000, -1},
    /* ABAJO   */ {274, 20004, 30001, -1},
    /* IZQUIERDA */ {276, 20008, 30002, -1},
    /* DERECHA */ {275, 20002, 30003, -1},
    /* A */ {306, 97, 10000, 13},
    /* B */ {308, 98, 10001, -1},
    /* X */ {304, 120, 10002, -1},
    /* Y */ {32, 121, 10003, -1},
    /* L */ {9, 108, 10004, 280},
    /* R */ {8, 114, 10005, 281},
    /* SELECT */ {305, 303, 10006, 27},
    /* START */ {13, 115, 10007, -1}
};
static SDL_Joystick *joy;
static int hatstate[16];
static int axstate[64];
static int nlog;

static void set_defaults(void)
{
    memcpy(keymap, DEFKEYS, sizeof keymap);
    /* A y START no pueden compartir RETURN: A usa solo 306/97/boton 0 */
    keymap[B_A][3] = -1;
}

static int load_keys(void)
{
    FILE *f = fopen("keys.cfg", "r");
    int n = 0, b, k;
    char name[32];
    if (!f) return 0;
    while (fscanf(f, "%31s %d", name, &k) == 2) {
        for (b = 0; b < B_COUNT; b++) if (!strcmp(name, BUTTON_NAMES[b])) {
            int j; for (j = 0; j < NALIAS; j++) keymap[b][j] = -1;
            keymap[b][0] = k; n++;
        }
    }
    fclose(f);
    return n == B_COUNT;
}

static void save_keys(void)
{
    FILE *f = fopen("keys.cfg", "w");
    int b;
    if (!f) return;
    for (b = 0; b < B_COUNT; b++) fprintf(f, "%s %d\n", BUTTON_NAMES[b], keymap[b][0]);
    fclose(f);
}

/* convierte un evento SDL en cambios (codigo, down); devuelve cuantos */
static int translate(const SDL_Event *e, int *code, int *down)
{
    int n = 0;
    switch (e->type) {
    case SDL_KEYDOWN: case SDL_KEYUP:
        code[0] = (int)e->key.keysym.sym; down[0] = e->type == SDL_KEYDOWN; return 1;
    case SDL_JOYBUTTONDOWN: case SDL_JOYBUTTONUP:
        code[0] = 10000 + e->jbutton.button; down[0] = e->type == SDL_JOYBUTTONDOWN; return 1;
    case SDL_JOYHATMOTION: {
        int d, h = e->jhat.which & 15;
        for (d = 1; d <= 8; d <<= 1) {
            int now = (e->jhat.value & d) != 0, was = (hatstate[h] & d) != 0;
            if (now != was) { code[n] = 20000 + d; down[n] = now; n++; }
        }
        hatstate[h] = e->jhat.value; return n;
    }
    case SDL_JOYAXISMOTION: {
        int ax = e->jaxis.axis & 31, v = e->jaxis.value, s;
        for (s = 0; s < 2; s++) {
            int now = s ? v > 16000 : v < -16000, idx = ax * 2 + s;
            /* idx par = negativo (arriba/izq), impar = positivo; codigos 30000+ eje*2+s con s=1 positivo */
            if (now != axstate[idx]) { code[n] = 30000 + (s ? ax * 2 + 1 : ax * 2); down[n] = now; axstate[idx] = now; n++; }
        }
        return n;
    }
    }
    return 0;
}

static void log_input(int code, int down)
{
    if (logf && nlog < 300) { fprintf(logf, "entrada %d %s\n", code, down ? "abajo" : "arriba"); fflush(logf); nlog++; }
}

/* configuracion opcional de botones: solo si existe el archivo aprender.txt */
static int learn_keys(SDL_Surface *scr, uint8_t *px)
{
    int b, got_any = 0;
    int newk[B_COUNT];
    for (b = 0; b < B_COUNT; b++) newk[b] = -1;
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
            ui_text(px, 8, 180, "Sin respuesta en 5 s: se sigue", C_DIM);
            ui_text(px, 8, 190, "con los botones por defecto.", C_DIM);
            if (SDL_GetTicks() - t0 > 5000) {
                if (!got_any) { if (logf) { fprintf(logf, "learn sin eventos, se usan los por defecto\n"); fflush(logf); } return 1; }
                done = 1;
            }
            present(scr, px);
            while (SDL_PollEvent(&e)) {
                int code[4], down[4], n, i;
                if (e.type == SDL_QUIT) return 0;
                n = translate(&e, code, down);
                for (i = 0; i < n; i++) {
                    int j, dup = 0;
                    log_input(code[i], down[i]);
                    if (!down[i]) continue;
                    got_any = 1;
                    for (j = 0; j < b; j++) if (newk[j] == code[i]) dup = 1;
                    if (!dup) { newk[b] = code[i]; done = 1; }
                }
            }
            SDL_Delay(20);
        }
        SDL_Delay(200);
        { SDL_Event e; while (SDL_PollEvent(&e)) { } }
    }
    for (b = 0; b < B_COUNT; b++) if (newk[b] < 0) return 1;
    for (b = 0; b < B_COUNT; b++) { int j; for (j = 0; j < NALIAS; j++) keymap[b][j] = -1; keymap[b][0] = newk[b]; }
    save_keys();
    return 1;
}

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
static void selftest_run(SDL_Surface *scr, int frame, int *run)
{
    int i;
    for (i = 0; i < B_COUNT; i++) { (void)i; }
    if (frame == 10) { push_key(DEFKEYS[B_START][0], 1); push_key(DEFKEYS[B_START][0], 0); }
    if (frame == 40) { push_key(DEFKEYS[B_B][0], 1); push_key(DEFKEYS[B_DOWN][0], 1); push_key(DEFKEYS[B_DOWN][0], 0); push_key(DEFKEYS[B_B][0], 0); }
    if (frame == 60) { push_key(DEFKEYS[B_DOWN][0], 1); push_key(DEFKEYS[B_DOWN][0], 0); push_key(DEFKEYS[B_A][0], 1); push_key(DEFKEYS[B_A][0], 0); }
    if (frame == 150) SDL_SaveBMP(scr, "/tmp/dsq_sdl.bmp");
    if (frame == 160) *run = 0;
}
#endif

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

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) < 0) {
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

    set_defaults();
    if (SDL_NumJoysticks() > 0) { SDL_JoystickEventState(SDL_ENABLE); joy = SDL_JoystickOpen(0); }
    if (logf) fprintf(logf, "joysticks %d\n", SDL_NumJoysticks());
    {
        FILE *lf = fopen("aprender.txt", "r");
        if (lf) { fclose(lf); remove("aprender.txt"); remove("keys.cfg"); if (!learn_keys(scr, px)) run = 0; }
        else load_keys();
    }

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
            else {
                int code[4], down[4], n = translate(&e, code, down), i;
                for (i = 0; i < n; i++) {
                    int b, j;
                    log_input(code[i], down[i]);
                    for (b = 0; b < B_COUNT; b++)
                        for (j = 0; j < NALIAS; j++) if (keymap[b][j] == code[i]) app_button(app, b, down[i]);
                }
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
    if (joy) SDL_JoystickClose(joy);
    if (have_audio) SDL_CloseAudio();
    app_free(app);
    SDL_Quit();
    if (logf) { fprintf(logf, "fin\n"); fclose(logf); }
    free(px);
    return 0;
}
