/* DRUMSEQ - secuenciador de drums de 4 canales. Nucleo independiente de la plataforma. */
#ifndef CORE_H
#define CORE_H

#include <stdint.h>

#define SR 44100
#define W 320
#define H 240
#define NTRK 6
#define NSEQ 8
#define MAXPAGE 8
#define PAGE 16
#define MAXSTEPS (MAXPAGE * PAGE)
#define MAXKITS 24
#define NSKINCOL 16   /* colores que define una skin; el resto se deriva */

enum {
    B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y, B_L, B_R, B_SELECT, B_START, B_COUNT
};

enum {
    C_BG = 0, C_PANEL, C_GRID, C_GRID2, C_TEXT, C_DIM, C_KICK, C_SNARE, C_HAT, C_PERC,
    C_ACC, C_CURSOR, C_PLAY, C_MUTE, C_WHITE, C_EDGE,
    /* derivados (bisel de las teclas), los calcula pal_derive() */
    C_KICK_H, C_SNARE_H, C_HAT_H, C_PERC_H, C_KICK_L, C_SNARE_L, C_HAT_L, C_PERC_L,
    C_GRID_H, C_GRID_L, C_GRID2_H, C_GRID2_L,
    C_T5, C_T6, C_T5_H, C_T6_H, C_T5_L, C_T6_L,
    C_BG2, C_PANEL_H,
    C_EMP0,                 /* 6 celdas vacias con un toque del color de la pista */
    C_EMP1 = C_EMP0 + 6,    /* 6 idem, grupo alterno */
    C_MID0 = C_EMP1 + 6,    /* 6 tonos medios para el degradado de las celdas */
    NCOLORS = C_MID0 + 6
};

extern uint8_t PALETTE[NCOLORS][3];
void pal_derive(void);
extern const char *BUTTON_NAMES[B_COUNT];

typedef struct App App;
int app_bus(const App *a);   /* drum bus: 0 apagado, 1 suave, 2 firme */
int app_sidechain(const App *a);   /* sidechain: 0..3 */

/* dir: carpeta de la app (kits/, song.dat). */
App *app_new(const char *dir);
void app_free(App *a);
void app_set_lock(void (*lock)(void), void (*unlock)(void));

void app_button(App *a, int b, int down);
void app_tick(App *a, int ms);
void app_render(App *a, uint8_t *px);               /* W*H indices de paleta */
void app_audio(App *a, int16_t *out, int frames);   /* estereo intercalado */
int app_wants_quit(App *a);
int app_take_skin_req(App *a);                      /* +1 / -1 / 0: B+R / B+L */
void app_say(App *a, const char *m);
void app_save(App *a);

/* ayudas de dibujo (las usa tambien la pantalla de configuracion de botones) */
void ui_clear(uint8_t *px, int col);
void ui_text(uint8_t *px, int x, int y, const char *s, int col);
void ui_rect(uint8_t *px, int x, int y, int w, int h, int col);
void ui_frame(uint8_t *px, int x, int y, int w, int h, int col);

/* solo para pruebas */
int app_dbg_step(App *a);
int app_dbg_seq(App *a);
int app_dbg_get(App *a, int seq, int trk, int step);
int app_dbg_kit(App *a);
const char *app_dbg_kitname(App *a);
int app_dbg_sample_len(App *a, int trk);
int app_dbg_ntrig(App *a);
long app_dbg_trig_frame(App *a, int i);
int app_dbg_trig_trk(App *a, int i);
void app_dbg_clear(App *a);
void app_dbg_demo(App *a);   /* carga el patron demo (la app arranca vacia) */

#endif
