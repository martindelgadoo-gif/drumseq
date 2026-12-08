/* DRUMSEQ - nucleo: datos, reloj, mezcla de audio y dibujo. Sin SDL, sin libm. */
#include "core.h"
#include "font8x8.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* tipos                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    int16_t *d; /* estereo intercalado */
    int n;      /* frames */
} Sample;

typedef struct {
    uint8_t len;                     /* paginas de 16 pasos, 1..8 */
    uint8_t m[NTRK][MAXSTEPS];       /* 0 apagado, 1 normal, 2 acento */
    uint8_t f[NTRK][PAGE];           /* patron de fill (1 compas) */
} Seq;

typedef struct {
    const int16_t *d;
    int n, pos, vol, on;
} Voice;

struct App {
    char dir[240];
    Seq seq[NSEQ];
    int cur, queued;
    int bpm;
    int playing;
    int step, acc, loops;
    int autofill;            /* 0 = no, o cada N vueltas */
    int split;               /* 0 estereo, 1 bombo izq / resto der */
    int mute[NTRK];

    int kit, nkits;
    char kitnames[MAXKITS][32];
    Sample smp[NTRK];
    Voice v[NTRK];

    int ctrk, ccol, epage, fillmode, follow;
    int held[B_COUNT], hold_ms[B_COUNT], rep_ms[B_COUNT];
    int b_used, sel_used, fillheld;
    int quit, dirty, dirty_ms, skin_req;
    int swing;               /* 50..75 (%), 50 = recto */
    int sc, sc_env, sc_att;  /* sidechain del bombo: nivel 0..3, envolvente, ataque en curso */
    uint8_t tri[NSEQ];       /* 1 = la secuencia va en tresillos (12 pasos por pagina) */
    int flash_ms;
    char flash[48];
    int blink_ms;
    char kiterr[48];
    long dbg_frame;
    int dbg_n;
    long dbg_t[512];
    uint8_t dbg_trk[512];
};

static void (*g_lock)(void) = 0;
static void (*g_unlock)(void) = 0;
#define LOCK() do { if (g_lock) g_lock(); } while (0)
#define UNLOCK() do { if (g_unlock) g_unlock(); } while (0)

static void say(App *a, const char *msg);
int app_take_skin_req(App *a) { int r; LOCK(); r = a->skin_req; a->skin_req = 0; UNLOCK(); return r; }
void app_say(App *a, const char *m) { LOCK(); say(a, m); UNLOCK(); }

void app_set_lock(void (*lock)(void), void (*unlock)(void)) { g_lock = lock; g_unlock = unlock; }

const char *BUTTON_NAMES[B_COUNT] = {
    "ARRIBA", "ABAJO", "IZQUIERDA", "DERECHA", "A", "B", "X", "Y", "L", "R", "SELECT", "START"
};

/* skin por defecto: colores de la TR-909 (rojo / naranja / amarillo / crema) */
uint8_t PALETTE[NCOLORS][3] = {
    {20, 20, 22},    /* BG */
    {46, 46, 50},    /* PANEL */
    {64, 64, 69},    /* GRID */
    {88, 88, 94},    /* GRID2 */
    {228, 224, 212}, /* TEXT */
    {134, 131, 124}, /* DIM */
    {222, 44, 38},   /* KICK  (rojo) */
    {244, 124, 28},  /* SNARE (naranja) */
    {246, 206, 48},  /* HAT   (amarillo) */
    {238, 234, 222}, /* PERC  (crema) */
    {255, 255, 255}, /* ACC */
    {255, 72, 48},   /* CURSOR (LED rojo) */
    {255, 255, 255}, /* PLAY */
    {104, 44, 40},   /* MUTE */
    {255, 255, 255}, /* WHITE */
    {104, 104, 110}  /* EDGE */
};

static int lerp_up(int v, int pct) { return v + (255 - v) * pct / 100; }

void pal_derive(void)
{
    static const int base[4] = { C_KICK, C_SNARE, C_HAT, C_PERC };
    int i, k;
    for (i = 0; i < 4; i++)
        for (k = 0; k < 3; k++) {
            PALETTE[C_KICK_H + i][k] = (uint8_t)lerp_up(PALETTE[base[i]][k], 38);
            PALETTE[C_KICK_L + i][k] = (uint8_t)(PALETTE[base[i]][k] * 52 / 100);
        }
    for (k = 0; k < 3; k++) {
        PALETTE[C_T5][k] = (uint8_t)lerp_up(PALETTE[C_KICK][(k + 1) % 3], 30);
        PALETTE[C_T6][k] = (uint8_t)lerp_up(PALETTE[C_KICK][(k + 2) % 3], 30);
        PALETTE[C_T5_H][k] = (uint8_t)lerp_up(PALETTE[C_T5][k], 38);
        PALETTE[C_T6_H][k] = (uint8_t)lerp_up(PALETTE[C_T6][k], 38);
        PALETTE[C_T5_L][k] = (uint8_t)(PALETTE[C_T5][k] * 52 / 100);
        PALETTE[C_T6_L][k] = (uint8_t)(PALETTE[C_T6][k] * 52 / 100);
    }
    for (k = 0; k < 3; k++) {
        PALETTE[C_GRID_H][k] = (uint8_t)lerp_up(PALETTE[C_GRID][k], 22);
        PALETTE[C_GRID_L][k] = (uint8_t)(PALETTE[C_GRID][k] * 58 / 100);
        PALETTE[C_GRID2_H][k] = (uint8_t)lerp_up(PALETTE[C_GRID2][k], 22);
        PALETTE[C_GRID2_L][k] = (uint8_t)(PALETTE[C_GRID2][k] * 58 / 100);
    }
}

static const int TRKCOL[NTRK] = { C_KICK, C_SNARE, C_HAT, C_PERC, C_T5, C_T6 };
static const char *TRKNAME[NTRK] = { "BOMBO", "CAJA", "HAT", "PERC", "PALMA", "HAT A" };

/* ------------------------------------------------------------------ */
/* kit sintetico (sin libm)                                            */
/* ------------------------------------------------------------------ */

static int isin(unsigned ph) /* fase 0..65535 -> -32767..32767 (seno parabolico) */
{
    int x = (int)(ph & 0x7FFF);
    int y = (x * (32768 - x)) >> 13;
    if (y > 32767) y = 32767;
    return (ph & 0x8000) ? -y : y;
}

static int16_t clamp16(int v) { return (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v)); }

static int ekoef(int tau_samples) { return 65536 - 65536 / tau_samples; }

static void gen_synth(int trk, Sample *s)
{
    int n = 0, i;
    unsigned rng = 12345u + (unsigned)trk * 777u;
    int16_t *mono;
    switch (trk) {
    case 0: n = SR * 40 / 100; break;
    case 1: n = SR * 25 / 100; break;
    case 2: n = SR * 8 / 100; break;
    case 4: n = SR * 22 / 100; break;
    case 5: n = SR * 30 / 100; break;
    default: n = SR * 15 / 100; break;
    }
    mono = (int16_t *)malloc((size_t)n * 2);
    if (!mono) { s->d = 0; s->n = 0; return; }
    {
        int env = 65535, env2 = 65535, fenv = 65535, prev = 0;
        unsigned ph = 0, ph2 = 0;
        int k1 = ekoef(SR * 120 / 1000), k2 = ekoef(SR * 28 / 1000);
        for (i = 0; i < n; i++) {
            int out = 0;
            rng = rng * 1664525u + 1013904223u;
            int noise = (int)(rng >> 16) - 32768;
            if (trk == 0) {
                int f = 44 + ((fenv * 120) >> 16);
                ph += (unsigned)(f * 65536 / SR);
                out = (int)(((long long)isin(ph) * env) >> 16);
                out = out * 29 / 32;
                if (i < 60) out += noise / 6;
                env = (int)(((long long)env * k1) >> 16);
                fenv = (int)(((long long)fenv * k2) >> 16);
            } else if (trk == 1) {
                ph += (unsigned)(190 * 65536 / SR);
                ph2 += (unsigned)(330 * 65536 / SR);
                out = (int)(((long long)noise * env) >> 16) * 5 / 8;
                out += (int)(((long long)(isin(ph) / 2 + isin(ph2) / 3) * env2) >> 16);
                env = (int)(((long long)env * ekoef(SR * 55 / 1000)) >> 16);
                env2 = (int)(((long long)env2 * ekoef(SR * 35 / 1000)) >> 16);
            } else if (trk == 2) {
                int d = noise - prev;
                prev = noise;
                out = (int)(((long long)d * env) >> 16) * 5 / 8;
                env = (int)(((long long)env * ekoef(SR * 14 / 1000)) >> 16);
            } else if (trk == 4) {   /* palma: tres rafagas de ruido y cola */
                int d = noise - prev;
                int burst = (i < SR * 9 / 1000) ? ((i % (SR * 3 / 1000)) < SR * 2 / 1000 ? 65535 : 18000) : 0;
                prev = noise;
                out = (int)(((long long)(d / 2 + noise / 3) * (burst > env ? burst : env)) >> 16) * 5 / 8;
                env = (int)(((long long)env * ekoef(SR * 42 / 1000)) >> 16);
            } else if (trk == 5) {   /* hat abierto */
                int d = noise - prev;
                prev = noise;
                out = (int)(((long long)d * env) >> 16) * 5 / 8;
                env = (int)(((long long)env * ekoef(SR * 85 / 1000)) >> 16);
            } else {
                ph += (unsigned)(1250 * 65536 / SR);
                ph2 += (unsigned)(1900 * 65536 / SR);
                out = (int)(((long long)(isin(ph) / 2 + isin(ph2) / 3) * env) >> 16);
                if (i < 40) out += noise / 5;
                env = (int)(((long long)env * ekoef(SR * 30 / 1000)) >> 16);
            }
            mono[i] = clamp16(out);
        }
    }
    s->d = (int16_t *)malloc((size_t)n * 4);
    if (!s->d) { free(mono); s->n = 0; return; }
    for (i = 0; i < n; i++) { s->d[2 * i] = mono[i]; s->d[2 * i + 1] = mono[i]; }
    s->n = n;
    free(mono);
}

/* ------------------------------------------------------------------ */
/* WAV                                                                 */
/* ------------------------------------------------------------------ */

static unsigned rd16(const uint8_t *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned rd32(const uint8_t *p) { return rd16(p) | (rd16(p + 2) << 16); }

static int dec_sample(const uint8_t *p, int fmt, int bits)
{
    if (fmt == 3 && bits == 32) {
        float fl;
        memcpy(&fl, p, 4);
        if (fl > 1.0f) fl = 1.0f;
        if (fl < -1.0f) fl = -1.0f;
        return (int)(fl * 32767.0f);
    }
    if (bits == 8) return ((int)p[0] - 128) << 8;
    if (bits == 16) return (int16_t)rd16(p);
    if (bits == 24) return (int16_t)rd16(p + 1);
    if (bits == 32) return (int16_t)rd16(p + 2);
    return 0;
}

#define MAX_WAV_BYTES (48 * 1024 * 1024)
#define MAX_SAMPLE_FRAMES (SR * 4)

/* devuelve 0 si ok; otro valor = error */
static int load_wav(const char *path, Sample *out, char *err, size_t errn)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long size;
    long pos;
    int fmt = 0, ch = 0, bits = 0;
    unsigned rate = 0;
    const uint8_t *data = 0;
    long datalen = 0;
    int align, frames, i, outn;
    int16_t *o;

    if (!f) { snprintf(err, errn, "no abre"); return 1; }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 44 || size > MAX_WAV_BYTES) { fclose(f); snprintf(err, errn, "tamano raro"); return 2; }
    buf = (uint8_t *)malloc((size_t)size);
    if (!buf) { fclose(f); snprintf(err, errn, "sin memoria"); return 3; }
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(buf); snprintf(err, errn, "lectura"); return 4; }
    fclose(f);
    if (memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) { free(buf); snprintf(err, errn, "no es WAV"); return 5; }
    pos = 12;
    while (pos + 8 <= size) {
        unsigned clen = rd32(buf + pos + 4);
        const uint8_t *c = buf + pos + 8;
        long avail = size - (pos + 8);
        if (!memcmp(buf + pos, "fmt ", 4) && avail >= 16) {
            fmt = (int)rd16(c);
            ch = (int)rd16(c + 2);
            rate = rd32(c + 4);
            bits = (int)rd16(c + 14);
            if (fmt == 0xFFFE && clen >= 26 && avail >= 26) fmt = (int)rd16(c + 24);
        } else if (!memcmp(buf + pos, "data", 4)) {
            data = c;
            datalen = (long)clen;
            if (datalen > avail) datalen = avail;
            break;
        }
        pos += 8 + (long)clen + (long)(clen & 1);
    }
    if (!data || ch < 1 || rate < 3000 || rate > 192000) { free(buf); snprintf(err, errn, "formato"); return 6; }
    if (!((fmt == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && bits == 32))) {
        free(buf); snprintf(err, errn, "usa PCM 16/24 bits"); return 7;
    }
    align = ch * (bits / 8);
    frames = (int)(datalen / align);
    if (frames < 1) { free(buf); snprintf(err, errn, "vacio"); return 8; }
    outn = (int)((long long)frames * SR / (long long)rate);
    if (outn < 1) outn = 1;
    if (outn > MAX_SAMPLE_FRAMES) outn = MAX_SAMPLE_FRAMES;
    o = (int16_t *)malloc((size_t)outn * 4);
    if (!o) { free(buf); snprintf(err, errn, "sin memoria"); return 9; }
    for (i = 0; i < outn; i++) {
        long long src = (long long)i * (long long)rate * 65536LL / (long long)SR;
        int i0 = (int)(src >> 16);
        int fr = (int)(src & 0xFFFF);
        int i1 = i0 + 1;
        int bps = bits / 8;
        const uint8_t *p0, *p1;
        int l0, r0, l1, r1;
        if (i0 >= frames) i0 = frames - 1;
        if (i1 >= frames) i1 = frames - 1;
        p0 = data + (long)i0 * align;
        p1 = data + (long)i1 * align;
        l0 = dec_sample(p0, fmt, bits);
        r0 = ch > 1 ? dec_sample(p0 + bps, fmt, bits) : l0;
        l1 = dec_sample(p1, fmt, bits);
        r1 = ch > 1 ? dec_sample(p1 + bps, fmt, bits) : l1;
        o[2 * i] = clamp16(l0 + (int)(((long long)(l1 - l0) * fr) >> 16));
        o[2 * i + 1] = clamp16(r0 + (int)(((long long)(r1 - r0) * fr) >> 16));
    }
    free(buf);
    /* cierra el final con un fundido corto para evitar clic */
    {
        int fade = outn < 200 ? outn : 200;
        for (i = 0; i < fade; i++) {
            int k = outn - 1 - i;
            int g = (i * 256) / fade;
            o[2 * k] = (int16_t)((o[2 * k] * g) >> 8);
            o[2 * k + 1] = (int16_t)((o[2 * k + 1] * g) >> 8);
        }
    }
    out->d = o;
    out->n = outn;
    return 0;
}

/* ------------------------------------------------------------------ */
/* kits                                                                */
/* ------------------------------------------------------------------ */

static int cmpstr(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void lower(char *s) { for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32); }

static int has_ext_wav(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && (n[l - 4] == '.') && (n[l - 3] | 32) == 'w' && (n[l - 2] | 32) == 'a' && (n[l - 1] | 32) == 'v';
}

static int classify(const char *name)
{
    char t[64];
    strncpy(t, name, 63);
    t[63] = 0;
    lower(t);
    if (strstr(t, "kick") || strstr(t, "bombo") || strstr(t, "bd")) return 0;
    if (strstr(t, "open") || strstr(t, "ohat") || strstr(t, "abierto") || strstr(t, "oh_") || strstr(t, "_oh") || strstr(t, "hat_a")) return 5;
    if (strstr(t, "clap") || strstr(t, "palma")) return 4;
    if (strstr(t, "snare") || strstr(t, "caja") || strstr(t, "snr") || strstr(t, "sd")) return 1;
    if (strstr(t, "hat") || strstr(t, "hh") || strstr(t, "charles")) return 2;
    if (strstr(t, "perc") || strstr(t, "rim") || strstr(t, "tom") || strstr(t, "conga") ||
        strstr(t, "cow") || strstr(t, "shaker") || strstr(t, "tamb") || strstr(t, "pc")) return 3;
    return -1;
}

static void scan_kits(App *a)
{
    char path[300];
    DIR *d;
    struct dirent *e;
    char names[MAXKITS][32];
    int n = 0, i;
    strcpy(a->kitnames[0], "SYNTH");
    a->nkits = 1;
    snprintf(path, sizeof path, "%s/kits", a->dir);
    d = opendir(path);
    if (!d) return;
    while ((e = readdir(d)) != 0 && n < MAXKITS - 1) {
        char full[600];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        if (strlen(e->d_name) > 30) continue;
        snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            strcpy(names[n], e->d_name);
            n++;
        }
    }
    closedir(d);
    qsort(names, (size_t)n, 32, cmpstr);
    for (i = 0; i < n; i++) strcpy(a->kitnames[a->nkits++], names[i]);
}

/* carga el kit idx en out[4]; escribe un aviso en err si algun archivo falla */
static void load_kit(App *a, int idx, Sample out[NTRK], char *err, size_t errn)
{
    int t;
    char files[40][64];
    int nf = 0, assigned[NTRK] = { -1, -1, -1, -1, -1, -1 };
    int used[40];
    memset(used, 0, sizeof used);
    memset(out, 0, sizeof(Sample) * NTRK);
    err[0] = 0;
    if (idx > 0) {
        char path[300];
        DIR *d;
        struct dirent *e;
        snprintf(path, sizeof path, "%s/kits/%s", a->dir, a->kitnames[idx]);
        d = opendir(path);
        if (d) {
            while ((e = readdir(d)) != 0 && nf < 40) {
                if (e->d_name[0] == '.' || !has_ext_wav(e->d_name) || strlen(e->d_name) > 60) continue;
                strcpy(files[nf++], e->d_name);
            }
            closedir(d);
            qsort(files, (size_t)nf, 64, cmpstr);
        }
        for (t = 0; t < nf; t++) {
            int c = classify(files[t]);
            if (c >= 0 && assigned[c] < 0) { assigned[c] = t; used[t] = 1; }
        }
        for (t = 0; t < nf; t++) {
            int k;
            if (used[t]) continue;
            for (k = 0; k < NTRK; k++) if (assigned[k] < 0) { assigned[k] = t; used[t] = 1; break; }
        }
        for (t = 0; t < NTRK; t++) {
            if (assigned[t] >= 0) {
                char full[600], e2[24];
                snprintf(full, sizeof full, "%s/%s", path, files[assigned[t]]);
                if (load_wav(full, &out[t], e2, sizeof e2) != 0) {
                    if (!err[0]) snprintf(err, errn, "%s: %s", files[assigned[t]], e2);
                    out[t].d = 0; out[t].n = 0;
                }
            }
        }
    }
    for (t = 0; t < NTRK; t++) if (!out[t].d) gen_synth(t, &out[t]);
}

static void free_samples(Sample s[NTRK])
{
    int t;
    for (t = 0; t < NTRK; t++) { free(s[t].d); s[t].d = 0; s[t].n = 0; }
}

static void say(App *a, const char *msg)
{
    snprintf(a->flash, sizeof a->flash, "%s", msg);
    a->flash_ms = 1800;
}

static void change_kit(App *a, int idx)
{
    Sample tmp[NTRK];
    char err[48];
    char msg[48];
    int t;
    if (a->nkits < 1) return;
    idx = ((idx % a->nkits) + a->nkits) % a->nkits;
    UNLOCK();
    load_kit(a, idx, tmp, err, sizeof err);
    LOCK();
    for (t = 0; t < NTRK; t++) a->v[t].on = 0;
    free_samples(a->smp);
    memcpy(a->smp, tmp, sizeof tmp);
    a->kit = idx;
    a->dirty = 1;
    a->dirty_ms = 0;
    if (err[0]) { snprintf(msg, sizeof msg, "KIT ERROR: %.33s", err); say(a, msg); }
    else { snprintf(msg, sizeof msg, "KIT %s", a->kitnames[idx]); say(a, msg); }
}

/* ------------------------------------------------------------------ */
/* datos por defecto y archivo                                         */
/* ------------------------------------------------------------------ */

static void seq_defaults(App *a)
{
    int s, i;
    memset(a->seq, 0, sizeof a->seq);
    for (s = 0; s < NSEQ; s++) a->seq[s].len = 1;
    /* A: dos paginas */
    a->seq[0].len = 2;
    {
        Seq *q = &a->seq[0];
        static const int k1[] = { 0, 6, 10 }, sn[] = { 4, 12 }, pc[] = { 7, 15 };
        for (i = 0; i < 3; i++) q->m[0][k1[i]] = 1;
        q->m[0][0] = 2;
        for (i = 0; i < 2; i++) q->m[1][sn[i]] = 2;
        for (i = 0; i < 16; i += 2) q->m[2][i] = 1;
        q->m[2][2] = 2; q->m[2][10] = 2;
        for (i = 0; i < 2; i++) q->m[3][pc[i]] = 1;
        /* pagina 2: variacion */
        q->m[0][16] = 2; q->m[0][19] = 1; q->m[0][22] = 1; q->m[0][26] = 1; q->m[0][30] = 1;
        q->m[1][20] = 2; q->m[1][28] = 2; q->m[1][31] = 1;
        for (i = 0; i < 16; i++) q->m[2][16 + i] = (uint8_t)(i % 2 ? 1 : 2);
        q->m[3][23] = 1; q->m[3][27] = 1;
        /* fill: redoble de caja */
        q->f[1][8] = 1; q->f[1][10] = 1; q->f[1][12] = 2; q->f[1][13] = 1; q->f[1][14] = 2; q->f[1][15] = 2;
        q->f[0][12] = 1;
    }
    /* B: medio tiempo */
    {
        Seq *q = &a->seq[1];
        q->m[0][0] = 2; q->m[0][10] = 1;
        q->m[1][8] = 2;
        for (i = 0; i < 16; i += 2) q->m[2][i] = 1;
        q->f[1][12] = 1; q->f[1][14] = 2; q->f[1][15] = 1;
    }
}

static const int SC_DEPTH[4] = { 0, 25, 45, 65 };   /* % que baja todo menos el bombo */
static const char *SC_NAME[4] = { "SIDECHAIN APAGADO", "SIDECHAIN LEVE", "SIDECHAIN MEDIO", "SIDECHAIN FUERTE" };

static const char MAGIC[4] = { 'D', 'S', 'Q', '3' };
static const char MAGIC2[4] = { 'D', 'S', 'Q', '2' };   /* formato anterior: 4 pistas */

typedef struct {
    uint8_t len;
    uint8_t m[4][MAXSTEPS];
    uint8_t f[4][PAGE];
} Seq4;

void app_save(App *a)
{
    char path[300];
    FILE *f;
    char kn[32];
    int16_t bpm;
    snprintf(path, sizeof path, "%s/song.dat", a->dir);
    f = fopen(path, "wb");
    if (!f) return;
    memset(kn, 0, sizeof kn);
    strncpy(kn, a->kitnames[a->kit], 31);
    bpm = (int16_t)a->bpm;
    fwrite(MAGIC, 1, 4, f);
    fwrite(&bpm, sizeof bpm, 1, f);
    fputc(a->cur, f);
    fputc(a->autofill, f);
    fputc(a->split, f);
    { int t; for (t = 0; t < NTRK; t++) fputc(a->mute[t], f); }
    fwrite(kn, 1, 32, f);
    fwrite(a->seq, sizeof(Seq), NSEQ, f);
    fputc(a->swing, f);
    fwrite(a->tri, 1, NSEQ, f);
    fputc(a->sc, f);
    fclose(f);
    a->dirty = 0;
}

static void load_song(App *a, char *kitname)
{
    char path[300];
    FILE *f;
    char mg[4];
    int16_t bpm = 0;
    int cur, af, sp, t, s;
    int mu[NTRK];
    Seq tmp[NSEQ];
    int old = 0, nt;
    snprintf(path, sizeof path, "%s/song.dat", a->dir);
    kitname[0] = 0;
    f = fopen(path, "rb");
    if (!f) return;
    if (fread(mg, 1, 4, f) != 4) { fclose(f); return; }
    if (!memcmp(mg, MAGIC2, 4)) old = 1;
    else if (memcmp(mg, MAGIC, 4)) { fclose(f); return; }
    nt = old ? 4 : NTRK;
    if (fread(&bpm, sizeof bpm, 1, f) != 1) { fclose(f); return; }
    cur = fgetc(f); af = fgetc(f); sp = fgetc(f);
    memset(mu, 0, sizeof mu);
    for (t = 0; t < nt; t++) mu[t] = fgetc(f);
    if (fread(kitname, 1, 32, f) != 32) { fclose(f); kitname[0] = 0; return; }
    kitname[31] = 0;
    memset(tmp, 0, sizeof tmp);
    if (old) {
        Seq4 o[NSEQ];
        if (fread(o, sizeof(Seq4), NSEQ, f) != NSEQ) { fclose(f); kitname[0] = 0; return; }
        for (s = 0; s < NSEQ; s++) {
            tmp[s].len = o[s].len;
            memcpy(tmp[s].m, o[s].m, sizeof o[s].m);
            memcpy(tmp[s].f, o[s].f, sizeof o[s].f);
        }
    } else if (fread(tmp, sizeof(Seq), NSEQ, f) != NSEQ) { fclose(f); kitname[0] = 0; return; }
    {   /* campos nuevos al final (los archivos viejos no los traen) */
        int sw = fgetc(f);
        uint8_t tr[NSEQ];
        if (sw >= 50 && sw <= 75) a->swing = sw;
        if (fread(tr, 1, NSEQ, f) == NSEQ) {
            int q, sc;
            for (q = 0; q < NSEQ; q++) a->tri[q] = tr[q] ? 1 : 0;
            sc = fgetc(f);
            if (sc >= 0 && sc <= 3) a->sc = sc;
        }
    }
    fclose(f);
    for (s = 0; s < NSEQ; s++) {
        if (tmp[s].len < 1 || tmp[s].len > MAXPAGE) tmp[s].len = 1;
    }
    memcpy(a->seq, tmp, sizeof tmp);
    if (bpm >= 40 && bpm <= 300) a->bpm = bpm;
    if (cur >= 0 && cur < NSEQ) a->cur = cur;
    if (af == 0 || af == 2 || af == 4 || af == 8) a->autofill = af;
    a->split = sp ? 1 : 0;
    for (t = 0; t < NTRK; t++) a->mute[t] = mu[t] ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* ciclo de vida                                                       */
/* ------------------------------------------------------------------ */

App *app_new(const char *dir)
{
    App *a = (App *)calloc(1, sizeof(App));
    char kn[32];
    int i;
    if (!a) return 0;
    snprintf(a->dir, sizeof a->dir, "%s", dir);
    a->bpm = 120;
    a->swing = 50;
    a->sc = 1;               /* sidechain leve por defecto */
    pal_derive();
    a->queued = -1;
    a->follow = 1;
    seq_defaults(a);
    load_song(a, kn);
    scan_kits(a);
    a->kit = 0;
    for (i = 0; i < a->nkits; i++) if (kn[0] && !strcmp(kn, a->kitnames[i])) a->kit = i;
    {
        char err[48];
        load_kit(a, a->kit, a->smp, err, sizeof err);
        if (err[0]) { char m[48]; snprintf(m, sizeof m, "KIT ERROR: %.33s", err); say(a, m); }
    }
    return a;
}

void app_free(App *a)
{
    if (!a) return;
    free_samples(a->smp);
    free(a);
}

int app_wants_quit(App *a) { return a->quit; }

/* ------------------------------------------------------------------ */
/* audio                                                               */
/* ------------------------------------------------------------------ */

static void trig(App *a, int t, int vol)
{
    Voice *v = &a->v[t];
    if (!a->smp[t].d || a->smp[t].n < 1) return;
    v->d = a->smp[t].d;
    v->n = a->smp[t].n;
    v->pos = 0;
    v->vol = vol;
    v->on = 1;
}

static int psz(const App *a) { return a->tri[a->cur] ? 12 : PAGE; }

static int row_has(const uint8_t *r, int n) { int i; for (i = 0; i < n; i++) if (r[i]) return 1; return 0; }

static void do_step(App *a)
{
    Seq *s = &a->seq[a->cur];
    int pz = psz(a);
    int total = s->len * pz;
    int n = a->step;
    int page = n / pz, col = n % pz;
    int idx = page * PAGE + col;
    int fill = a->fillheld || (a->autofill && page == s->len - 1 && (a->loops % a->autofill) == a->autofill - 1);
    int t;
    for (t = 0; t < NTRK; t++) {
        int v = s->m[t][idx];
        if (fill && row_has(s->f[t], PAGE)) v = s->f[t][col];
        if (v && !a->mute[t]) {
            trig(a, t, v == 2 ? 256 : 170);
            if (t == 0) a->sc_att = 1;
            if (a->dbg_n < 512) { a->dbg_t[a->dbg_n] = a->dbg_frame; a->dbg_trk[a->dbg_n] = (uint8_t)t; a->dbg_n++; }
        }
    }
    a->step++;
    if (a->step >= total) {
        a->step = 0;
        a->loops++;
        if (a->queued >= 0) {
            a->cur = a->queued;
            a->queued = -1;
            a->loops = 0;
            a->dirty = 1;
        }
    }
}

void app_audio(App *a, int16_t *out, int frames)
{
    int i, t, duck;
    for (i = 0; i < frames; i++) {
        int l = 0, r = 0;
        a->dbg_frame++;
        if (a->playing) {
            int tri = a->tri[a->cur];
            int thr = SR * 60;
            a->acc += a->bpm * (tri ? 3 : 4);
            if (!tri && a->swing > 50) thr = (a->step & 1) ? SR * 60 / 50 * a->swing : SR * 60 / 50 * (100 - a->swing);
            if (a->acc >= thr) {
                a->acc -= thr;
                do_step(a);
            }
        }
        if (a->sc_att) {   /* ataque corto (~3 ms) para no hacer clic, luego liberacion */
            a->sc_env += 65536 / (SR * 3 / 1000);
            if (a->sc_env >= 65535) { a->sc_env = 65535; a->sc_att = 0; }
        } else if (a->sc_env > 0) {
            a->sc_env = (int)(((long long)a->sc_env * ekoef(SR * 130 / 1000)) >> 16);
        }
        duck = (SC_DEPTH[a->sc] * a->sc_env) >> 16;          /* 0..% de reduccion */
        for (t = 0; t < NTRK; t++) {
            Voice *v = &a->v[t];
            if (v->on) {
                int g = (t == 0) ? 256 : (256 * (100 - duck)) / 100;
                int sl = (v->d[2 * v->pos] * v->vol >> 8) * g >> 8;
                int sr = (v->d[2 * v->pos + 1] * v->vol >> 8) * g >> 8;
                if (a->split) {
                    int m = (sl + sr) / 2;
                    if (t == 0) l += m; else r += m;
                } else {
                    l += sl; r += sr;
                }
                if (++v->pos >= v->n) v->on = 0;
            }
        }
        l = (l * 176) >> 8;
        r = (r * 176) >> 8;
        out[2 * i] = clamp16(l);
        out[2 * i + 1] = clamp16(r);
    }
}

/* ------------------------------------------------------------------ */
/* entrada                                                             */
/* ------------------------------------------------------------------ */

static void mark(App *a) { a->dirty = 1; a->dirty_ms = 0; }

static int page_of_cursor_valid(App *a)
{
    Seq *s = &a->seq[a->cur];
    if (a->epage >= s->len) a->epage = s->len - 1;
    if (a->epage < 0) a->epage = 0;
    return a->epage;
}

static void switch_seq(App *a, int target)
{
    target = ((target % NSEQ) + NSEQ) % NSEQ;
    if (!a->playing) {
        a->cur = target;
        a->queued = -1;
        a->step = 0;
        a->loops = 0;
        a->epage = 0;
        mark(a);
        { char m[48]; snprintf(m, sizeof m, "SEC %c", 'A' + target); say(a, m); }
    } else if (target == a->cur) {
        a->queued = -1;
    } else {
        a->queued = target;
        { char m[48]; snprintf(m, sizeof m, "SEC %c EN PROXIMA VUELTA", 'A' + target); say(a, m); }
    }
}

static void set_len(App *a, int delta)
{
    Seq *s = &a->seq[a->cur];
    int n = s->len + delta;
    char m[48];
    if (n < 1) n = 1;
    if (n > MAXPAGE) n = MAXPAGE;
    s->len = (uint8_t)n;
    if (a->step >= n * psz(a)) a->step = 0;
    page_of_cursor_valid(a);
    mark(a);
    snprintf(m, sizeof m, "LARGO %d PASOS", n * psz(a));
    say(a, m);
}

static void toggle_step(App *a)
{
    Seq *s = &a->seq[a->cur];
    uint8_t *p;
    int v;
    if (a->fillmode) p = &s->f[a->ctrk][a->ccol];
    else p = &s->m[a->ctrk][page_of_cursor_valid(a) * PAGE + a->ccol];
    v = (*p + 1) % 3;
    *p = (uint8_t)v;
    mark(a);
    if (v && !a->playing) trig(a, a->ctrk, v == 2 ? 256 : 170);
}

static void nav(App *a, int b, int sel, int bm)
{
    char m[48];
    if (sel) {
        if (b == B_LEFT || b == B_RIGHT) {
            a->bpm += (b == B_RIGHT) ? 1 : -1;
            if (a->bpm < 40) a->bpm = 40;
            if (a->bpm > 300) a->bpm = 300;
            mark(a);
        } else if (b == B_UP) set_len(a, 1);
        else set_len(a, -1);
        return;
    }
    if (bm) {
        if (b == B_LEFT) switch_seq(a, (a->queued >= 0 ? a->queued : a->cur) - 1);
        else if (b == B_RIGHT) switch_seq(a, (a->queued >= 0 ? a->queued : a->cur) + 1);
        else change_kit(a, a->kit + (b == B_UP ? -1 : 1));
        return;
    }
    switch (b) {
    case B_UP: a->ctrk = (a->ctrk + NTRK - 1) % NTRK; break;
    case B_DOWN: a->ctrk = (a->ctrk + 1) % NTRK; break;
    case B_LEFT:
        if (a->ccol > 0) a->ccol--;
        else if (!a->fillmode && a->epage > 0) { a->epage--; a->ccol = psz(a) - 1; a->follow = 0; }
        break;
    case B_RIGHT:
        if (a->ccol < psz(a) - 1) a->ccol++;
        else if (!a->fillmode && a->epage < a->seq[a->cur].len - 1) { a->epage++; a->ccol = 0; a->follow = 0; }
        break;
    default: break;
    }
    (void)m;
}

static void press(App *a, int b)
{
    int sel = a->held[B_SELECT] && b != B_SELECT;
    int bm = a->held[B_B] && b != B_B;
    char m[48];
    if (sel) a->sel_used = 1;
    if (bm) a->b_used = 1;
    switch (b) {
    case B_SELECT: a->sel_used = 0; break;
    case B_B:
        if (sel) {
            a->mute[a->ctrk] = !a->mute[a->ctrk];
            if (a->mute[a->ctrk]) a->v[a->ctrk].on = 0;
            a->b_used = 1;
            mark(a);
            snprintf(m, sizeof m, "%s %s", TRKNAME[a->ctrk], a->mute[a->ctrk] ? "MUDO" : "ACTIVO");
            say(a, m);
        } else a->b_used = 0;
        break;
    case B_UP: case B_DOWN: case B_LEFT: case B_RIGHT: nav(a, b, sel, bm); break;
    case B_A:
        if (sel) {
            Seq *s = &a->seq[a->cur];
            if (a->fillmode) memset(s->f, 0, sizeof s->f);
            else {
                int t, p = page_of_cursor_valid(a);
                for (t = 0; t < NTRK; t++) memset(&s->m[t][p * PAGE], 0, PAGE);
            }
            mark(a);
            say(a, a->fillmode ? "RELLENO BORRADO" : "PAGINA BORRADA");
        } else if (bm) {
            a->tri[a->cur] = a->tri[a->cur] ? 0 : 1;
            a->step = 0;
            a->acc = SR * 60;
            if (a->ccol >= psz(a)) a->ccol = psz(a) - 1;
            page_of_cursor_valid(a);
            mark(a);
            say(a, a->tri[a->cur] ? "TRESILLO: 12 PASOS POR PAGINA" : "RECTO: 16 PASOS POR PAGINA");
        } else toggle_step(a);
        break;
    case B_X:
        if (sel) {
            a->split = !a->split;
            mark(a);
            say(a, a->split ? "SALIDA SPLIT: BOMBO=IZQ RESTO=DER" : "SALIDA ESTEREO");
        } else a->fillheld = 1;
        break;
    case B_Y:
        if (sel) {
            a->autofill = a->autofill == 0 ? 2 : (a->autofill == 2 ? 4 : (a->autofill == 4 ? 8 : 0));
            mark(a);
            if (a->autofill) snprintf(m, sizeof m, "AUTORELLENO CADA %d VUELTAS", a->autofill);
            else snprintf(m, sizeof m, "AUTORELLENO APAGADO");
            say(a, m);
        } else if (bm) {
            static const int sw[] = { 50, 54, 58, 62, 66, 70, 75 };
            int q, nx = 0;
            for (q = 0; q < 7; q++) if (sw[q] == a->swing) nx = (q + 1) % 7;
            a->swing = sw[nx];
            mark(a);
            if (a->swing == 50) say(a, "SWING APAGADO");
            else { snprintf(m, sizeof m, "SWING %d%%", a->swing); say(a, m); }
        } else {
            a->fillmode = !a->fillmode;
            say(a, a->fillmode ? "EDITANDO RELLENO (1 COMPAS)" : "EDITANDO PATRON");
        }
        break;
    case B_L:
    case B_R:
        if (sel) {
            a->bpm += (b == B_R) ? 10 : -10;
            if (a->bpm < 40) a->bpm = 40;
            if (a->bpm > 300) a->bpm = 300;
            mark(a);
        } else if (bm) {
            a->skin_req = (b == B_R) ? 1 : -1;
        } else if (!a->fillmode) {
            int np = a->epage + (b == B_R ? 1 : -1);
            if (np < 0) np = 0;
            if (np > a->seq[a->cur].len - 1) np = a->seq[a->cur].len - 1;
            a->epage = np;
            a->follow = 0;
        }
        break;
    case B_START:
        if (sel) { app_save(a); a->quit = 1; }
        else if (bm) {
            a->sc = (a->sc + 1) % 4;
            mark(a);
            say(a, SC_NAME[a->sc]);
        } else {
            a->playing = !a->playing;
            if (a->playing) {
                a->step = 0;
                a->acc = SR * 60;
                a->loops = 0;
                a->follow = 1;
                a->epage = 0;
            } else {
                a->queued = -1;
                app_save(a);
            }
        }
        break;
    default: break;
    }
}

static void release(App *a, int b)
{
    if (b == B_X) a->fillheld = 0;
    if (b == B_B && !a->b_used) {
        /* toque corto de B: escuchar el sonido de la fila */
        trig(a, a->ctrk, 256);
    }
    if (b == B_B && a->b_used) { /* nada */ }
}

void app_button(App *a, int b, int down)
{
    if (b < 0 || b >= B_COUNT) return;
    LOCK();
    if (down && a->held[b]) { UNLOCK(); return; }
    a->held[b] = down ? 1 : 0;
    if (down) {
        a->hold_ms[b] = 0;
        a->rep_ms[b] = 0;
        press(a, b);
    } else release(a, b);
    UNLOCK();
}

void app_tick(App *a, int ms)
{
    static const int rep[] = { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_L, B_R };
    int i;
    LOCK();
    for (i = 0; i < 6; i++) {
        int b = rep[i];
        if (!a->held[b] || a->held[B_B]) continue;
        a->hold_ms[b] += ms;
        if (a->hold_ms[b] >= 300) {
            a->rep_ms[b] += ms;
            while (a->rep_ms[b] >= 80) { a->rep_ms[b] -= 80; press(a, b); }
        }
    }
    if (a->flash_ms > 0) { a->flash_ms -= ms; if (a->flash_ms < 0) a->flash_ms = 0; }
    a->blink_ms = (a->blink_ms + ms) % 800;
    if (a->follow && a->playing && !a->fillmode) {
        int ps = a->step - 1;
        int p;
        if (ps < 0) ps = a->seq[a->cur].len * psz(a) - 1;
        p = ps / psz(a);
        if (p < a->seq[a->cur].len) a->epage = p;
    }
    page_of_cursor_valid(a);
    if (a->dirty) {
        a->dirty_ms += ms;
        if (a->dirty_ms > 6000) app_save(a);
    }
    UNLOCK();
}

/* ------------------------------------------------------------------ */
/* dibujo                                                              */
/* ------------------------------------------------------------------ */

void ui_clear(uint8_t *px, int col) { memset(px, col, (size_t)W * H); }

void ui_rect(uint8_t *px, int x, int y, int w, int h, int col)
{
    int xx, yy;
    for (yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= H) continue;
        for (xx = x; xx < x + w; xx++) if (xx >= 0 && xx < W) px[yy * W + xx] = (uint8_t)col;
    }
}

void ui_frame(uint8_t *px, int x, int y, int w, int h, int col)
{
    ui_rect(px, x, y, w, 1, col);
    ui_rect(px, x, y + h - 1, w, 1, col);
    ui_rect(px, x, y, 1, h, col);
    ui_rect(px, x + w - 1, y, 1, h, col);
}

void ui_text(uint8_t *px, int x, int y, const char *s, int col)
{
    for (; *s; s++, x += 8) {
        int c = (unsigned char)*s, r, k;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c < 32 || c > 126) c = '?';
        for (r = 0; r < 8; r++) {
            unsigned char bits = font8x8[c - 32][r];
            for (k = 0; k < 8; k++) {
                int xx = x + k, yy = y + r;
                if ((bits & (0x80 >> k)) && xx >= 0 && xx < W && yy >= 0 && yy < H) px[yy * W + xx] = (uint8_t)col;
            }
        }
    }
}

static void txtf(uint8_t *px, int x, int y, int col, const char *fmt, int v)
{
    char b[48];
    snprintf(b, sizeof b, fmt, v);
    ui_text(px, x, y, b, col);
}

#define GX 52
#define GY 60
#define CW 16
#define RH 19
#define CH (RH - 3)   /* alto de celda */

/* tecla con bisel estilo caja de ritmos */
static void key(uint8_t *px, int x, int y, int w, int h, int base, int hi, int lo)
{
    ui_rect(px, x, y, w, h, base);
    ui_rect(px, x, y, w, 1, hi);
    ui_rect(px, x, y, 1, h, hi);
    ui_rect(px, x, y + h - 1, w, 1, lo);
    ui_rect(px, x + w - 1, y, 1, h, lo);
}

static void dither(uint8_t *px, int x, int y, int w, int h, int c1, int c2)
{
    int xx, yy;
    for (yy = y; yy < y + h; yy++)
        for (xx = x; xx < x + w; xx++)
            if (xx >= 0 && xx < W && yy >= 0 && yy < H) px[yy * W + xx] = (uint8_t)(((xx + yy) & 1) ? c1 : c2);
}

void app_render(App *a, uint8_t *px)
{
    Seq *s = &a->seq[a->cur];
    int i, t, c;
    int pz = psz(a), tri = a->tri[a->cur];
    int cw = tri ? 21 : CW;                 /* 12 columnas * 21 ~ 16 columnas * 16 */
    int grp = tri ? 3 : 4;                  /* pasos por tiempo */
    int page = a->epage;
    int ps = a->step - 1;
    int fill_on, gw = 16 * CW;
    char b[64];
    static const int HI[NTRK] = { C_KICK_H, C_SNARE_H, C_HAT_H, C_PERC_H, C_T5_H, C_T6_H };
    static const int LO[NTRK] = { C_KICK_L, C_SNARE_L, C_HAT_L, C_PERC_L, C_T5_L, C_T6_L };
    if (ps < 0) ps = s->len * pz - 1;
    fill_on = a->playing && (a->fillheld || (a->autofill && ps / pz == s->len - 1 && (a->loops % a->autofill) == a->autofill - 1));
    ui_clear(px, C_BG);

    /* ---- cabecera: barra de cristal con filo de acento ---- */
    ui_rect(px, 0, 0, W, 15, C_PANEL);
    dither(px, 0, 15, W, 2, C_PANEL, C_BG);
    ui_rect(px, 0, 14, W, 1, C_EDGE);
    ui_rect(px, 0, 0, W, 1, C_GRID2_H);
    ui_rect(px, 0, 0, 3, 15, C_CURSOR);                       /* riel de acento */
    ui_text(px, 8, 3, "DRUM", C_TEXT);
    ui_text(px, 40, 3, "SEQ", C_CURSOR);
    ui_rect(px, 70, 3, 1, 9, C_EDGE);
    txtf(px, 76, 3, C_TEXT, "%3d", a->bpm);
    ui_text(px, 102, 3, "BPM", C_DIM);
    ui_rect(px, 134, 3, 1, 9, C_EDGE);
    if (a->playing) {
        int on = a->blink_ms < 400;
        key(px, 140, 3, 9, 9, on ? C_PLAY : C_MUTE, on ? C_WHITE : C_GRID2, C_BG);
        ui_text(px, 154, 3, "REPRO", C_PLAY);
    } else {
        key(px, 140, 3, 9, 9, C_GRID, C_GRID_H, C_BG);
        ui_text(px, 154, 3, "PARADO", C_DIM);
    }
    if (fill_on) { key(px, 212, 2, 56, 11, C_SNARE, C_SNARE_H, C_SNARE_L); ui_text(px, 216, 3, "RELLENO", C_BG); }
    snprintf(b, sizeof b, "SEC %c", 'A' + a->cur);
    ui_text(px, W - 8 * (int)strlen(b) - 6, 3, b, C_HAT);

    /* ---- selector de secuencias A-H: teclas de cristal ---- */
    for (i = 0; i < NSEQ; i++) {
        int x = 8 + i * 22;
        char ch[2];
        int any = 0, tt;
        ch[0] = (char)('A' + i); ch[1] = 0;
        if (i == a->cur) {
            key(px, x, 21, 20, 15, C_CURSOR, C_WHITE, C_MUTE);
            ui_rect(px, x + 1, 22, 18, 1, C_WHITE);
        } else key(px, x, 21, 20, 15, C_PANEL, C_GRID2_H, C_BG);
        if (i == a->queued && a->blink_ms < 400) ui_frame(px, x - 1, 20, 22, 17, C_WHITE);
        for (tt = 0; tt < NTRK && !any; tt++) any = row_has(a->seq[i].m[tt], a->seq[i].len * PAGE);
        ui_text(px, x + 6, 25, ch, i == a->cur ? C_BG : (any ? C_TEXT : C_DIM));
        if (any && i != a->cur) ui_rect(px, x + 7, 33, 6, 1, C_CURSOR);   /* LED: tiene datos */
    }
    ui_rect(px, 186, 21, 1, 15, C_EDGE);
    ui_text(px, 192, 21, a->fillmode ? "RELLENO" : "PATRON", a->fillmode ? C_SNARE : C_TEXT);
    if (a->autofill) txtf(px, 192, 30, C_DIM, "AUTO x%d", a->autofill);
    else ui_text(px, 192, 30, "AUTO --", C_GRID2);

    /* ---- paginas: segmentos con indicador de reproduccion ---- */
    for (i = 0; i < MAXPAGE; i++) {
        int x = 8 + i * 22;
        int ok = i < s->len;
        char n[2];
        n[0] = (char)('1' + i); n[1] = 0;
        if (ok) key(px, x, 42, 20, 12, (!a->fillmode && i == page) ? C_PANEL : C_BG, C_GRID2_H, C_BG);
        else dither(px, x, 42, 20, 12, C_BG, C_GRID);
        if (ok && !a->fillmode && i == page) ui_frame(px, x, 42, 20, 12, C_CURSOR);
        if (ok && a->playing && i == ps / pz && !a->fillmode) ui_rect(px, x + 2, 51, 16, 2, C_PLAY);
        ui_text(px, x + 6, 44, n, ok ? ((i == page && !a->fillmode) ? C_CURSOR : C_TEXT) : C_GRID);
    }
    ui_rect(px, 186, 42, 1, 12, C_EDGE);
    txtf(px, 192, 42, C_DIM, "PASOS %3d", s->len * pz);
    ui_text(px, 266, 42, a->follow ? "SIGUE" : "FIJO", a->follow ? C_CURSOR : C_DIM);

    /* ---- rejilla: marco doble + cristal ---- */
    ui_rect(px, GX - 4, GY - 4, gw + 6, NTRK * RH + 3, C_PANEL);
    ui_frame(px, GX - 5, GY - 5, gw + 8, NTRK * RH + 5, C_EDGE);
    ui_rect(px, GX - 5, GY - 5, gw + 8, 1, C_GRID2_H);
    for (c = 0; c < pz; c += grp) ui_rect(px, GX + c * cw, GY - 8, 2, 3, C_DIM);   /* marcas de tiempo */
    for (t = 0; t < NTRK; t++) {
        int y = GY + t * RH;
        int col = TRKCOL[t];
        /* etiqueta de pista con riel */
        ui_rect(px, 0, y, 4, CH, a->mute[t] ? C_MUTE : col);
        ui_rect(px, 4, y, 1, CH, a->mute[t] ? C_BG : LO[t]);
        ui_text(px, 6, y + 4, TRKNAME[t], a->mute[t] ? C_MUTE : col);
        if (a->mute[t]) ui_rect(px, 6, y + 7, 8 * (int)strlen(TRKNAME[t]), 1, C_MUTE);   /* tachado */
        for (c = 0; c < pz; c++) {
            int x = GX + c * cw;
            int v = a->fillmode ? s->f[t][c] : s->m[t][page * PAGE + c];
            int alt = (c / grp) & 1;
            key(px, x, y, cw - 2, CH, alt ? C_GRID2 : C_GRID, alt ? C_GRID2_H : C_GRID_H, alt ? C_GRID2_L : C_GRID_L);
            if (v) {
                if (a->mute[t]) key(px, x, y, cw - 2, CH, C_MUTE, C_GRID2, C_BG);
                else {
                    key(px, x, y, cw - 2, CH, col, HI[t], LO[t]);
                    ui_rect(px, x + 1, y + 1, cw - 4, 1, C_WHITE);            /* brillo superior */
                }
                if (v == 2) ui_rect(px, x + 3, y + 4, cw - 8, 6, C_ACC);     /* acento */
                else ui_rect(px, x + 3, y + 5, cw - 8, 2, HI[t]);
            }
        }
    }
    /* cabezal: contorno sobre la columna en todas las pistas */
    if (a->playing && !a->fillmode && ps / pz == page) {
        int x = GX + (ps % pz) * cw;
        for (t = 0; t < NTRK; t++) ui_frame(px, x, GY + t * RH, cw - 2, CH, C_PLAY);
        ui_rect(px, x, GY - 8, cw - 2, 3, C_PLAY);
        ui_rect(px, x, GY + NTRK * RH - 1, cw - 2, 3, C_PLAY);
    }
    ui_frame(px, GX + a->ccol * cw - 1, GY + a->ctrk * RH - 1, cw, CH + 2, C_CURSOR);
    ui_frame(px, GX + a->ccol * cw - 2, GY + a->ctrk * RH - 2, cw + 2, CH + 4, C_CURSOR);

    /* ---- barra de estado ---- */
    ui_rect(px, 0, 177, W, 12, C_PANEL);
    ui_rect(px, 0, 177, W, 1, C_EDGE);
    ui_text(px, 6, 180, a->split ? "SALIDA SPLIT" : "SALIDA ESTEREO", C_DIM);
    if (a->swing > 50 && !tri) txtf(px, 130, 180, C_TEXT, "SWING %d", a->swing);
    else ui_text(px, 130, 180, "SWING --", C_GRID2);
    ui_text(px, 284, 180, "SIDE", a->sc == 0 ? C_GRID2 : (a->sc == 1 ? C_DIM : (a->sc == 2 ? C_TEXT : C_CURSOR)));
    if (tri) { key(px, 198, 178, 76, 10, C_SNARE, C_SNARE_H, C_SNARE_L); ui_text(px, 202, 180, "TRESILLO", C_BG); }
    if (a->flash_ms > 0) {
        int w = (int)strlen(a->flash) * 8 + 12;
        if (w > W - 4) w = W - 4;
        ui_rect(px, 0, 178, W, 10, C_PANEL);
        ui_frame(px, (W - w) / 2, 177, w, 12, C_CURSOR);
        ui_rect(px, (W - w) / 2 + 1, 178, w - 2, 10, C_PANEL);
        ui_text(px, (W - w) / 2 + 6, 179, a->flash, C_TEXT);
    }

    /* ---- ayuda ---- */
    ui_rect(px, 0, 189, W, 1, C_EDGE);
    ui_text(px, 6, 193, "A:PASO B:OIR X:RELLENO Y:PATRON/RELL", C_DIM);
    ui_text(px, 6, 202, "L/R:PAG START:PLAY B+A:TRES B+Y:SWING", C_DIM);
    ui_text(px, 6, 211, "B+<>:SEC B+^v:KIT B+LR:SKIN SEL+LR:BPM", C_DIM);
    ui_text(px, 6, 220, "SEL+^v:LARGO SEL+A:BORRAR SEL+B:MUDO", C_DIM);
    ui_text(px, 6, 229, "SEL+X:SALIDA SEL+Y:AUTO SEL+START:FIN", C_DIM);
}

/* ------------------------------------------------------------------ */
/* depuracion                                                          */
/* ------------------------------------------------------------------ */

int app_dbg_step(App *a) { return a->step; }
int app_dbg_seq(App *a) { return a->cur; }
int app_dbg_get(App *a, int seq, int trk, int step) { return a->seq[seq].m[trk][step]; }
int app_dbg_kit(App *a) { return a->kit; }
const char *app_dbg_kitname(App *a) { return a->kitnames[a->kit]; }
int app_dbg_sample_len(App *a, int trk) { return a->smp[trk].n; }
int app_dbg_ntrig(App *a) { return a->dbg_n; }
long app_dbg_trig_frame(App *a, int i) { return a->dbg_t[i]; }
int app_dbg_trig_trk(App *a, int i) { return a->dbg_trk[i]; }
void app_dbg_clear(App *a) { a->dbg_n = 0; a->dbg_frame = 0; }
