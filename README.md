# DRUMSEQ

Secuenciador de drums de 6 pistas (bombo, caja, hat, perc, palma y hat abierto) para la Anbernic RG35XX original con GarlicOS.
16 pasos por pagina, hasta 8 paginas (128 pasos), 8 secuencias, fills, tresillo y swing, kits de WAV, guardado automatico.

- Sidechain del bombo (B+START) y drum bus con EQ basico por pista, compresor de pegamento y limitador suave (B+SELECT).
- Salida SPLIT: bombo solo por la izquierda, el resto por la derecha (para sidechain y mezcla en Ableton).
- Skins de colores en `package/skins/` (B+L/R en la app); interfaz en espanol.
- Controles y kits: `package/LEEME.txt` y `package/kits_LEEME.txt`
- Compilar: GitHub Actions (`.github/workflows/build.yml`) usa el toolchain de la RG35XX en Docker. El resultado es el artefacto `DrumSeq-RG35XX`.
- Pruebas del nucleo en PC: `tests/run_tests.sh`
- Los filtros del EQ salen de `tools/mkeq.py` (coeficientes RBJ a 44,1 kHz).
