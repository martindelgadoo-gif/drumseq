#!/bin/sh
progdir=$(dirname "$0")/drumseq
cd "$progdir"
HOME=$progdir
./drumseq.elf > log.txt 2>&1
sync
