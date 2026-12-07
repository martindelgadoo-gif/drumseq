# DRUMSEQ

Secuenciador de drums de 4 pistas (bombo, caja, hat, perc) para la Anbernic RG35XX original con GarlicOS.
16 pasos por pagina, hasta 8 paginas (128 pasos), 8 secuencias, fills, kits de WAV, guardado automatico.

- Controles y kits: `package/LEEME.txt` y `package/kits_LEEME.txt`
- Compilar: GitHub Actions (`.github/workflows/build.yml`) usa el toolchain de la RG35XX en Docker. El resultado es el artefacto `DrumSeq-RG35XX`.
- Pruebas del nucleo en PC: `tests/run_tests.sh`
