# shellcheck shell=bash disable=SC2034
# Sequential YAGkP for the report. Compare with the November kahip9 results
# of the sequential solvers.
SET=kahip9
KS=(2 4 8 16 32 64)
SOLVERS=(yagkp)
THREADS=(1)
REPEATS=3
IMBALANCE=0.05
VARIANT=seq
TIMEOUT=1800
