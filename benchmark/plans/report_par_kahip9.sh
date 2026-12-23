# shellcheck shell=bash disable=SC2034
# Parallel YAGkP for the report, matching the November comparison at 20 threads.
SET=kahip9
KS=(2 4 8 16 32 64)
SOLVERS=(yagkp)
THREADS=(20)
REPEATS=3
IMBALANCE=0.05
VARIANT=par
TIMEOUT=1800
