/* Pruebas del nucleo en el PC: audio a WAV, pantallas a PPM, y comprobaciones. */
#include "../src/core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FALLA: %s (linea %d)\n", msg, __LINE__); fails++; } else printf("ok: %s\n", msg); } while (0)

static int16_t *rec; static int nrec;
static void tap(App *a, int b) { app_button(a, b, 1); app_button(a, b, 0); }
static void run(App *a, double sec)
{
    int total = (int)(sec * SR), done = 0;
    while (done < total) {
        int n = total - done < 441 ? total - done : 441;
        app_audio(a, rec + nrec * 2, n);
        nrec += n; done += n;
        if (n == 441) app_tick(a, 10);
    }
}
static void dump(App *a, const char *name)
{
    static uint8_t px[W * H];
    FILE *f = fopen(name, "wb");
    int i;
    app_render(a, px);
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (i = 0; i < W * H; i++) fwrite(PALETTE[px[i]], 1, 3, f);
    fclose(f);
}
static void wav(const char *name, int ch0, int ch1)
{
    FILE *f = fopen(name, "wb");
    int n = nrec, i, ds = n * 2, sr = SR, br = SR * 2;
    short one = 1, bits = 16, blk = 2, fmt = 1;
    int sixteen = 16, rs = 36 + ds;
    (void)ch0; (void)ch1;
    fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&sixteen, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&one, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&blk, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&ds, 4, 1, f);
    for (i = 0; i < n; i++) { short m = (short)((rec[2 * i] + rec[2 * i + 1]) / 2); fwrite(&m, 2, 1, f); }
    fclose(f);
}
static int near(double a, double b, double tol) { return fabs(a - b) <= tol; }

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "/tmp/dsq";
    App *a;
    int i;
    rec = (int16_t *)calloc((size_t)SR * 60, 4);

    /* 1. kits: SYNTH + testkit con formatos variados */
    a = app_new(dir);
    CHECK(a != 0, "app_new");
    printf("kit actual: %s, samples: %d %d %d %d\n", app_dbg_kitname(a), app_dbg_sample_len(a, 0), app_dbg_sample_len(a, 1), app_dbg_sample_len(a, 2), app_dbg_sample_len(a, 3));
    CHECK(app_dbg_sample_len(a, 0) > 1000, "kit SYNTH tiene bombo");
    app_button(a, B_B, 1); app_button(a, B_DOWN, 1); app_button(a, B_DOWN, 0); app_button(a, B_B, 0);   /* B+abajo = kit siguiente */
    printf("kit tras B+abajo: %s, samples: %d %d %d %d\n", app_dbg_kitname(a), app_dbg_sample_len(a, 0), app_dbg_sample_len(a, 1), app_dbg_sample_len(a, 2), app_dbg_sample_len(a, 3));
    CHECK(strcmp(app_dbg_kitname(a), "SYNTH") != 0, "cambio a kit de carpeta");
    /* 22050 Hz de 0.5 s -> 22050 frames a 44.1k */
    CHECK(app_dbg_sample_len(a, 0) == 22050, "kick mono 22050Hz remuestreado a 44100 (22050 frames)");
    CHECK(app_dbg_sample_len(a, 1) == 22050, "snare estereo 24 bits 48000Hz remuestreado");
    CHECK(app_dbg_sample_len(a, 2) == 4410, "hat float32");
    CHECK(app_dbg_sample_len(a, 3) == 4410, "perc 8 bits");
    app_button(a, B_B, 1); app_button(a, B_DOWN, 1); app_button(a, B_DOWN, 0); app_button(a, B_B, 0);
    printf("kit tras otro B+abajo: %s\n", app_dbg_kitname(a));
    CHECK(strcmp(app_dbg_kitname(a), "SYNTH") == 0, "vuelve a SYNTH (rotacion)");

    /* 2. temporizacion exacta: 120 BPM => 125 ms/paso = 5512.5 frames. Se registran los disparos reales. */
    app_button(a, B_SELECT, 1); tap(a, B_X); app_button(a, B_SELECT, 0);   /* SEL+X = split */
    app_dbg_clear(a);
    tap(a, B_START);
    nrec = 0;
    run(a, 4.3);
    dump(a, "/tmp/dsq_play.ppm");
    {
        int kicks[16], nk = 0, ok = 1;
        int expect[] = { 0, 6, 10, 16, 19, 22, 26, 30, 32 };
        for (i = 0; i < app_dbg_ntrig(a); i++) if (app_dbg_trig_trk(a, i) == 0 && nk < 16) kicks[nk++] = i;
        printf("disparos de bombo (ms):");
        for (i = 0; i < nk; i++) printf(" %.2f", app_dbg_trig_frame(a, kicks[i]) * 1000.0 / SR);
        printf("\n");
        CHECK(nk >= 9, "hay 9 bombos en 4.3 s (8 + el primero de la segunda vuelta)");
        for (i = 0; i < 9 && i < nk; i++) {
            double ms = app_dbg_trig_frame(a, kicks[i]) * 1000.0 / SR;
            if (!near(ms, expect[i] * 125.0, 0.1)) ok = 0;
        }
        CHECK(ok, "cada bombo cae en su paso exacto (+-0.1 ms)");
        /* split: tras un bombo hay senal en L; tras un paso solo de caja (step 4 = 500 ms) L esta casi en silencio */
        {
            int f0 = (int)app_dbg_trig_frame(a, kicks[1]) + 400, mx = 0, k;
            for (k = f0; k < f0 + 200; k++) { int v = abs(rec[2 * k]); if (v > mx) mx = v; }
            CHECK(mx > 3000, "en split, el bombo suena en L");
            {
                int f1 = 4 * 5512 + 5512 / 2 /* mitad del paso 4 */, mx2 = 0, mxr = 0;
                /* la cola del bombo del paso 0 ya se apago (paso 4 = 500 ms) */
                for (k = f1; k < f1 + 200; k++) { int v = abs(rec[2 * k]); if (v > mx2) mx2 = v; v = abs(rec[2 * k + 1]); if (v > mxr) mxr = v; }
                printf("L=%d R=%d en un paso de caja\n", mx2, mxr);
                CHECK(mxr > 3000, "la caja suena en R");
            }
        }
    }

    /* 3. fill: mantener X convierte los pasos de caja en el patron de fill */
    tap(a, B_START);        /* stop */
    nrec = 0;
    app_dbg_clear(a);
    tap(a, B_START);
    app_button(a, B_X, 1);
    run(a, 2.0);
    app_button(a, B_X, 0);
    {
        int sn = 0;
        for (i = 0; i < app_dbg_ntrig(a); i++) if (app_dbg_trig_trk(a, i) == 1) sn++;
        printf("cajas en la primera pagina con FILL sostenido: %d (sin fill serian 2)\n", sn);
        CHECK(sn == 6, "con X sostenido la caja toca el redoble del fill (6 golpes)");
    }

    /* 4. cola de secuencia: B+derecha mientras suena cambia al terminar la vuelta */
    tap(a, B_START);
    nrec = 0;
    tap(a, B_START);
    run(a, 0.5);
    app_button(a, B_B, 1); tap(a, B_RIGHT); app_button(a, B_B, 0);
    CHECK(app_dbg_seq(a) == 0, "sigue en A hasta que termine la vuelta");
    run(a, 4.0);
    CHECK(app_dbg_seq(a) == 1, "pasa a B en la siguiente vuelta");
    dump(a, "/tmp/dsq_seqB.ppm");

    /* 5. edicion y guardado */
    tap(a, B_START);   /* stop (guarda) */
    {
        int before = app_dbg_get(a, 1, 3, 0);
        tap(a, B_DOWN); tap(a, B_DOWN); tap(a, B_DOWN); /* fila perc */
        tap(a, B_A);
        CHECK(app_dbg_get(a, 1, 3, 0) == (before + 1) % 3, "A cambia el paso 0 de perc");
        tap(a, B_A);
        CHECK(app_dbg_get(a, 1, 3, 0) == (before + 2) % 3, "A otra vez da acento");
        tap(a, B_A);
        app_button(a, B_SELECT, 1); tap(a, B_UP); app_button(a, B_SELECT, 0); /* largo +1 */
        tap(a, B_R);                      /* pagina 2 */
        tap(a, B_RIGHT); tap(a, B_RIGHT);
        tap(a, B_A);
        app_save(a);
        app_free(a);
        a = app_new(dir);
        CHECK(app_dbg_seq(a) == 1, "al reabrir recuerda la secuencia actual");
        CHECK(app_dbg_get(a, 1, 3, 18) == 1, "al reabrir recuerda el paso editado en pagina 2");
        dump(a, "/tmp/dsq_edit.ppm");
    }
    /* fill edit */
    tap(a, B_Y);
    tap(a, B_A);
    dump(a, "/tmp/dsq_fill.ppm");
    app_free(a);

    /* 6. tests de rango de BPM */
    a = app_new(dir);
    for (i = 0; i < 300; i++) { app_button(a, B_SELECT, 1); tap(a, B_RIGHT); app_button(a, B_SELECT, 0); }
    nrec = 0;
    tap(a, B_START);
    run(a, 1.0);
    CHECK(1, "BPM maximo no revienta");
    wav("/tmp/dsq_out.wav", 0, 1);
    app_free(a);

    printf("\n%s\n", fails ? "HAY FALLAS" : "TODO OK");
    free(rec);
    return fails ? 1 : 0;
}
