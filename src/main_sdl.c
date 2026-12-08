/* DRUMSEQ - capa de plataforma SDL 1.2 para la Anbernic RG35XX (GarlicOS). */
#include <SDL/SDL.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core.h"

#ifndef EVIOCGKEY
#define EVIOCGKEY(len) ((2U << 30) | ((unsigned)'E' << 8) | 0x18U | ((unsigned)(len) << 16))
#endif
#ifndef EVIOCGABS
#define EVIOCGABS(abs) ((2U << 30) | ((unsigned)'E' << 8) | (0x40U + (unsigned)(abs)) | (24U << 16))
#endif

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

#define NALIAS 8
static Uint32 pal[NCOLORS], paldim[NCOLORS];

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
                const Uint32 *pp = (sc == 2 && dy == 1) ? paldim : pal;
                for (x = 0; x < W; x++) { Uint16 c = (Uint16)pp[px[y * W + x]]; r[x * sc] = c; if (sc == 2) r[x * sc + 1] = c; }
            } else if (bpp == 4) {
                Uint32 *r = (Uint32 *)row;
                const Uint32 *pp = (sc == 2 && dy == 1) ? paldim : pal;
                for (x = 0; x < W; x++) { Uint32 c = pp[px[y * W + x]]; r[x * sc] = c; if (sc == 2) r[x * sc + 1] = c; }
            }
        }
    }
    if (SDL_MUSTLOCK(s)) SDL_UnlockSurface(s);
    SDL_Flip(s);
}

/* entradas: teclado (codigo = tecla SDL), joystick boton (10000+n), hat (20000+dir), eje (30000+2*eje+(+))
   Cada boton acepta varios codigos; por defecto trae alias comunes de las consolas Anbernic/Miyoo. */
static int keymap[B_COUNT][NALIAS];
/* codigos: SDL (tecla), 10000+ joystick, 20000+ hat, 30000+ eje, 40000+N evdev KEY_/BTN_ N, 50000+ evdev ABS */
static const int DEFKEYS[B_COUNT][NALIAS] = {
    /* ARRIBA  */ {273, 20001, 30000, 40103, 40544, 50034, -1, -1},
    /* ABAJO   */ {274, 20004, 30001, 40108, 40545, 50035, -1, -1},
    /* IZQUIERDA */ {276, 20008, 30002, 40105, 40546, 50032, -1, -1},
    /* DERECHA */ {275, 20002, 30003, 40106, 40547, 50033, -1, -1},
    /* A */ {306, 97, 10000, 40029, 40304, -1, -1, -1},
    /* B */ {308, 98, 10001, 40056, 40305, -1, -1, -1},
    /* X */ {304, 120, 10002, 40042, 40307, -1, -1, -1},
    /* Y */ {32, 121, 10003, 40057, 40308, -1, -1, -1},
    /* L */ {9, 108, 10004, 40015, 40310, 280, -1, -1},
    /* R */ {8, 114, 10005, 40014, 40311, 281, -1, -1},
    /* SELECT */ {305, 303, 10006, 40001, 40314, 40158, -1, -1},
    /* START */ {13, 115, 10007, 40028, 40315, 40172, -1, -1}
};
static SDL_Joystick *joy;
static int hatstate[16];
static int axstate[64];
static int nlog;

static void set_defaults(void)
{
    memcpy(keymap, DEFKEYS, sizeof keymap);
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
            int was = axstate[ax * 2 + s], now = s ? (was ? v > 9000 : v > 18000) : (was ? v < -9000 : v < -18000), idx = ax * 2 + s;
            /* idx par = negativo (arriba/izq), impar = positivo; codigos 30000+ eje*2+s con s=1 positivo */
            if (now != axstate[idx]) { code[n] = 30000 + (s ? ax * 2 + 1 : ax * 2); down[n] = now; axstate[idx] = now; n++; }
        }
        return n;
    }
    }
    return 0;
}

static int last_code = -1, g_quit, g_resync;
static int evfd[8], nev;
static int qc[256], qd[256], qh, qt;
static unsigned heldmask[B_COUNT];

static void qpush(int c, int d)
{
    if (((qt + 1) & 255) != qh) { qc[qt] = c; qd[qt] = d; qt = (qt + 1) & 255; }
    else g_resync = 1;   /* se perdio un evento: reconciliar con el estado real */
}

static void log_input(int code, int down)
{
    if (down) last_code = code;
    if (logf && nlog < 300) { fprintf(logf, "entrada %d %s\n", code, down ? "abajo" : "arriba"); fflush(logf); nlog++; }
}

static void open_evdev(void)
{
    char p[40];
    int i;
    for (i = 0; i < 8; i++) {
        int fd;
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) { evfd[nev++] = fd; if (logf) fprintf(logf, "evdev abierto %s\n", p); }
    }
    if (logf) { fprintf(logf, "evdev total %d\n", nev); fflush(logf); }
}

static void poll_evdev(void)
{
    struct { long s, us; uint16_t type, code; int32_t value; } ev;
    int i;
    for (i = 0; i < nev; i++) {
        while (read(evfd[i], &ev, sizeof ev) == (ssize_t)sizeof ev) {
            if (ev.type == 1 && ev.value != 2) qpush(40000 + ev.code, ev.value != 0);
            else if (ev.type == 3 && (ev.code == 16 || ev.code == 17)) {
                qpush(50000 + ev.code * 2, ev.value < 0);
                qpush(50000 + ev.code * 2 + 1, ev.value > 0);
            } else if (ev.type == 3 && logf && nlog < 300) {
                fprintf(logf, "abs %d = %d\n", ev.code, ev.value); fflush(logf); nlog++;
            }
        }
    }
}

/* siguiente cambio de entrada de cualquier fuente; 0 si no hay */
static int next_input(int *code, int *down)
{
    SDL_Event e;
    int cs[4], ds[4], n, i;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) { g_quit = 1; continue; }
        n = translate(&e, cs, ds);
        for (i = 0; i < n; i++) qpush(cs[i], ds[i]);
    }
    poll_evdev();
    if (qh == qt) return 0;
    *code = qc[qh]; *down = qd[qh]; qh = (qh + 1) & 255;
    return 1;
}

static void drain_input(void) { int c, d; while (next_input(&c, &d)) { } }

/* codigos que creemos presionados + antirrebote */
static int downc[64], ndown;
static Uint32 lastup[256];

static void note_down(int code, int down)
{
    int i;
    for (i = 0; i < ndown; i++) if (downc[i] == code) break;
    if (down) { if (i == ndown && ndown < 64) downc[ndown++] = code; }
    else if (i < ndown) downc[i] = downc[--ndown];
}

/* estado real de un codigo: 1 abajo, 0 arriba, -1 no se puede saber */
static int real_state(int code)
{
    if (code < 10000) {
        int n = 0;
        Uint8 *ks = SDL_GetKeyState(&n);
        return (code > 0 && code < n) ? (ks[code] != 0) : -1;
    }
    if (code < 20000) return joy ? SDL_JoystickGetButton(joy, code - 10000) != 0 : -1;
    if (code < 30000) return joy ? (SDL_JoystickGetHat(joy, 0) & (code - 20000)) != 0 : -1;
    if (code < 40000) {
        int ax = (code - 30000) / 2, pos = (code - 30000) & 1, v;
        if (!joy) return -1;
        v = SDL_JoystickGetAxis(joy, ax);
        return pos ? v > 9000 : v < -9000;
    }
    if (code < 50000) {
        int i, known = 0;
        for (i = 0; i < nev; i++) {
            unsigned char bits[96];
            memset(bits, 0, sizeof bits);
            if (ioctl(evfd[i], EVIOCGKEY(sizeof bits), bits) >= 0) {
                int c = code - 40000;
                known = 1;
                if (c >= 0 && c < (int)sizeof bits * 8 && (bits[c >> 3] >> (c & 7) & 1)) return 1;
            }
        }
        return known ? 0 : -1;
    }
    {
        int c = (code - 50000) >> 1, pos = (code - 50000) & 1, i, known = 0;
        for (i = 0; i < nev; i++) {
            int32_t ai[6];
            if (ioctl(evfd[i], EVIOCGABS(c), ai) >= 0) {
                known = 1;
                if (pos ? ai[0] > 0 : ai[0] < 0) return 1;
            }
        }
        return known ? 0 : -1;
    }
}

/* estado real de un codigo, contrastado con el kernel (evdev): si el SDL cree que algo
   sigue apretado pero ningun alias evdev del mismo boton lo esta, manda el kernel */
static int truth_state(int code)
{
    int s = real_state(code), b, j, k, known = 0, any = 0;
    if (s != 1 || code >= 40000) return s;
    for (b = 0; b < B_COUNT; b++)
        for (j = 0; j < NALIAS; j++)
            if (keymap[b][j] == code)
                for (k = 0; k < NALIAS; k++) {
                    int c2 = keymap[b][k];
                    if (c2 >= 40000) {
                        int r = real_state(c2);
                        if (r >= 0) { known = 1; if (r) any = 1; }
                    }
                }
    return (known && !any) ? 0 : s;
}

/* suelta lo que quedo "pegado": cada 250 ms (o si se perdio un evento) revisa el estado real */
static void resync(void)
{
    static Uint32 last, since[64], lastlog;
    Uint32 now = SDL_GetTicks();
    int i;
    if (!g_resync && now - last < 250) return;
    last = now; g_resync = 0;
    SDL_JoystickUpdate();
    for (i = ndown - 1; i >= 0; i--) {
        int code = downc[i];
        int st = truth_state(code);
        if (st == 0) {
            if (logf && nlog < 300) { fprintf(logf, "resync: suelto %d\n", code); fflush(logf); nlog++; }
            qpush(code, 0);
        } else if (logf && nlog < 300 && now - lastlog > 3000) {
            /* diagnostico: algo lleva mas de 3 s apretado segun el sistema */
            if (since[i & 63] == 0) since[i & 63] = now;
            if (now - since[i & 63] > 3000) {
                fprintf(logf, "pegado? codigo %d sdl=%d kernel=%d\n", code, real_state(code), st);
                fflush(logf); nlog++; lastlog = now;
            }
        }
    }
    if (ndown == 0) memset(since, 0, sizeof since);
}

static void dispatch(App *ap, int code, int down)
{
    int b, j;
    {   /* antirrebote: un "abajo" a menos de 14 ms de su "arriba" es ruido del contacto */
        Uint32 t = SDL_GetTicks();
        if (down && t - lastup[code & 255] < 14 && lastup[code & 255]) return;
        if (!down) lastup[code & 255] = t ? t : 1;
    }
    note_down(code, down);
    log_input(code, down);
    for (b = 0; b < B_COUNT; b++)
        for (j = 0; j < NALIAS; j++)
            if (keymap[b][j] == code) {
                unsigned before = heldmask[b];
                if (down) heldmask[b] |= 1u << j; else heldmask[b] &= ~(1u << j);
                if ((before != 0) != (heldmask[b] != 0)) { app_button(ap, b, heldmask[b] != 0); last_code = -2; }
            }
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
            {
                int code, down;
                if (g_quit) return 0;
                while (next_input(&code, &down)) {
                    int j, dup = 0;
                    log_input(code, down);
                    if (!down) continue;
                    got_any = 1;
                    for (j = 0; j < b; j++) if (newk[j] == code) dup = 1;
                    if (!dup) { newk[b] = code; done = 1; }
                }
            }
            SDL_Delay(20);
        }
        SDL_Delay(200);
        drain_input();
    }
    for (b = 0; b < B_COUNT; b++) if (newk[b] < 0) return 1;
    for (b = 0; b < B_COUNT; b++) { int j; for (j = 0; j < NALIAS; j++) keymap[b][j] = -1; keymap[b][0] = newk[b]; }
    save_keys();
    return 1;
}

/* ---- skins: carpeta skins/ con archivos .skin (16 lineas "R G B"); la 909 viene incluida ---- */
#define MAXSKIN 40
static char skinname[MAXSKIN][40];
static int nskin = 1, curskin;
static uint8_t defpal[NCOLORS][3];
static SDL_Surface *g_scr;

static int cmpstr(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void scan_skins(void)
{
    DIR *d = opendir("skins");
    struct dirent *de;
    strcpy(skinname[0], "909");
    if (!d) return;
    while ((de = readdir(d)) && nskin < MAXSKIN) {
        size_t n = strlen(de->d_name);
        if (n > 5 && n < 38 && !strcmp(de->d_name + n - 5, ".skin")) {
            memcpy(skinname[nskin], de->d_name, n - 5);
            skinname[nskin][n - 5] = 0;
            if (strcmp(skinname[nskin], "909")) nskin++;
        }
    }
    closedir(d);
    if (nskin > 2) qsort(skinname[1], (size_t)nskin - 1, sizeof skinname[0], cmpstr);
}

static void paint_pal(void)
{
    int i;
    for (i = 0; i < NCOLORS; i++) {
        pal[i] = SDL_MapRGB(g_scr->format, PALETTE[i][0], PALETTE[i][1], PALETTE[i][2]);
        paldim[i] = SDL_MapRGB(g_scr->format, PALETTE[i][0] * 82 / 100, PALETTE[i][1] * 82 / 100, PALETTE[i][2] * 82 / 100);
    }
}

static int apply_skin(int idx)
{
    char path[80], line[96];
    uint8_t tmp[NSKINCOL][3];
    int n = 0;
    FILE *f;
    if (idx == 0) { memcpy(PALETTE, defpal, sizeof PALETTE); pal_derive(); paint_pal(); curskin = 0; return 1; }
    snprintf(path, sizeof path, "skins/%s.skin", skinname[idx]);
    f = fopen(path, "r");
    if (!f) return 0;
    while (n < NSKINCOL && fgets(line, sizeof line, f)) {
        int r, g, b;
        if (line[0] == '#') continue;
        if (sscanf(line, "%d %d %d", &r, &g, &b) == 3) {
            tmp[n][0] = (uint8_t)r; tmp[n][1] = (uint8_t)g; tmp[n][2] = (uint8_t)b; n++;
        }
    }
    fclose(f);
    if (n < NSKINCOL) return 0;
    memcpy(PALETTE, tmp, sizeof tmp);
    pal_derive();
    paint_pal();
    curskin = idx;
    return 1;
}

static void save_skin_cfg(void)
{
    FILE *f = fopen("skin.cfg", "w");
    if (f) { fprintf(f, "%s\n", skinname[curskin]); fclose(f); }
}

static void load_skin_cfg(void)
{
    char nm[48] = "";
    int i;
    FILE *f = fopen("skin.cfg", "r");
    if (!f) return;
    if (fscanf(f, "%39s", nm) == 1)
        for (i = 0; i < nskin; i++) if (!strcmp(skinname[i], nm)) { apply_skin(i); break; }
    fclose(f);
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
    int run = 1, have_audio = 0;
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
    g_scr = scr;
    pal_derive();                       /* los colores derivados (bisel, pistas 5 y 6) antes de guardar y pintar */
    memcpy(defpal, PALETTE, sizeof defpal);
    paint_pal();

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
    open_evdev();
    scan_skins();
    load_skin_cfg();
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
        int code, down, sk;
#ifdef DSQ_SELFTEST
        { static int fr = 0; selftest_run(scr, fr++, &run); }
#endif
        Uint32 now;
        resync();
        while (next_input(&code, &down)) dispatch(app, code, down);
        if (g_quit) run = 0;
        sk = app_take_skin_req(app);
        if (sk && nskin > 1) {
            char m[48];
            apply_skin((curskin + sk + nskin) % nskin);
            save_skin_cfg();
            snprintf(m, sizeof m, "SKIN: %s", skinname[curskin]);
            app_say(app, m);
        }
        now = SDL_GetTicks();
        app_tick(app, (int)(now - last));
        last = now;
        app_render(app, px);
        if (SDL_GetTicks() < 45000 && last_code != -2) {
            char m[48];
            ui_rect(px, 0, 229, W, 11, C_BG);
            if (last_code >= 0) snprintf(m, sizeof m, "ENTRADA %d (sin asignar)", last_code);
            else snprintf(m, sizeof m, "ESPERANDO BOTON... (aprender.txt)");
            ui_text(px, 4, 230, m, C_ACC);
        }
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
