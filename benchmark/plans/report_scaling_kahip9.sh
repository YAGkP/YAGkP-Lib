# shellcheck shell=bash disable=SC2034
# Speedup of the OpenMP build. Reuse report_par_kahip9 for the 20-thread point.
SET=kahip9
KS=(2 16 64)
SOLVERS=(yagkp)
THREADS=(1 2 4 8 10 12 16 40)
REPEATS=3
IMBALANCE=0.05
VARIANT=par
TIMEOUT=1800
