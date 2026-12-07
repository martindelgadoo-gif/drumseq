#!/bin/sh
# Compila y corre las pruebas del nucleo en el PC. Uso: tests/run_tests.sh
set -e
cd "$(dirname "$0")/.."
D=${DSQ_DIR:-/tmp/dsq}
rm -rf "$D" && mkdir -p "$D/kits/testkit"
python3 tests/make_testkit.py "$D/kits/testkit"
gcc -std=gnu99 -Wall -Wextra -O2 -o /tmp/dsq_harness tests/harness.c src/core.c -lm
/tmp/dsq_harness "$D"
