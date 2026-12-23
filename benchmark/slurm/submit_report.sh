#!/usr/bin/env bash
# Run from benchmark/, after slurm/report.sbatch check has passed.
set -euo pipefail

mkdir -p results slurm/logs
out=$(mktemp -d "$PWD/results/$(date +%Y-%m-%d_%H-%M-%S)_report.XXXXXX")
echo "Results: $out"
for mode in seq par; do
    job=$(sbatch --parsable --job-name="yagkp-$mode" slurm/report.sbatch "$mode" "$out")
    printf '%s %s\n' "$mode" "$job" | tee -a "$out/jobs.txt"
done
