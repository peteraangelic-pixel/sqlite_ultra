#!/bin/sh
# Reproduces every measurement in RAPORT_L4_I_HELPER_THREAD.md
#
# Hardware used for the recorded numbers:
#   Intel Xeon (KVM guest), 2 threads on 1 physical core (HT),
#   L1d 48 KB, L2 1.25 MB, L3 54 MB, 3.8 GB RAM, AVX-512.
#
# On a box with more physical cores the helper-thread numbers (b3 D/E) get
# *better*, because the helper stops stealing front-end slots from the main
# thread. Every other conclusion is unaffected.
set -e
CC=${CC:-gcc}
OPT="-O2 -march=native"
mkdir -p out

$CC $OPT -o b1 b1_locality.c
$CC $OPT -o b2 b2_sortloc.c
$CC $OPT -pthread -o b3 b3_helper.c
$CC $OPT -o b4_thp b4_thp.c
$CC $OPT -o b6 b6_intrinsics.c
$CC $OPT -fno-tree-vectorize -o b5_scalar b5_simd.c
$CC $OPT -ffast-math -o b5_vec b5_simd.c

taskset -c 0 ./b1 3        | tee out/b1.txt
taskset -c 0 ./b2          | tee out/b2.txt
taskset -c 0 ./b3 256      | tee out/b3.txt
taskset -c 0 ./b4_thp      | tee out/b4.txt
taskset -c 0 ./b6          | tee out/b6.txt
taskset -c 0 ./b5_scalar   | tee out/b5_scalar.txt
taskset -c 0 ./b5_vec      | tee out/b5_vec.txt
