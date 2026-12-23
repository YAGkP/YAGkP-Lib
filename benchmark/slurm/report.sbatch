#!/bin/bash
#SBATCH --job-name=yagkp-report
#SBATCH --partition=cpu-XeonSilver4310T
#SBATCH --nodes=1
#SBATCH --ntasks=1
#SBATCH --cpus-per-task=40
#SBATCH --exclusive
#SBATCH --time=04:00:00
#SBATCH --output=slurm/logs/%j.out

# Submit from benchmark/. See REPORT.md.
set -eo pipefail
export LC_ALL=C
source "${BENCH_ENV:-$HOME/yagkp_env.sh}"
set -u
export OMP_PROC_BIND=close OMP_PLACES=cores OMP_DYNAMIC=FALSE

mode=${1:-check}
out=${2:-}
fail() { echo "Error: $*" >&2; exit 1; }

echo "Host: $(hostname), job: ${SLURM_JOB_ID:-none}"
uname -a
lscpu
free -h
grep '^Cpus_allowed_list:' /proc/self/status
"${CXX:-g++}" --version
cmake --version
[[ $(nproc) -ge 40 ]] || fail "Expected access to 40 logical CPUs"
grep -q 'Xeon.*Silver 4310T' /proc/cpuinfo || fail "Expected Xeon Silver 4310T"

baseline=results/2026-11-17_00-47-19_compare_kahip9
build_root=${BENCH_BUILD_ROOT:-$PWD/build}
revision=$(git rev-parse --short HEAD)
for variant in seq par; do
    binary="$build_root/$variant/yagkp_bench"
    info="$build_root/$variant/build_info.txt"
    [[ -x "$binary" && -r "$info" ]] || fail "Build $variant first"
    grep -Eq "^project: +$revision$" "$info" || fail "Rebuild $variant from the current committed revision"
    grep -Eq "^variant: +$variant$" "$info" || fail "Wrong build variant"
    cat "$info"
    for field in flags gklib metis scotch kahip mtmetis tbb kaminpar; do
        current=$(awk -v key="$field:" '$1==key {$1=""; print}' "$info")
        old=$(awk -v key="$field:" '$1==key {$1=""; print}' "$baseline/info.txt")
        [[ -n "$old" && "$current" == "$old" ]] || fail "$field differs from November ($variant)"
    done
    grep -q '^compiler:.*13\.4\.0' "$info" || echo "WARNING: compiler differs from November (GCC 13.4.0)" >&2
    ldd "$binary"
done

# Check the graph names against the November dataset.
awk -F, 'NR>1 {print $2}' "$baseline/results.csv" | sort -u |
while IFS= read -r graph; do
    [[ -s "../external/graphs/kahip9/$graph.mtx" ]] || fail "Missing $graph"
done
graphs=(../external/graphs/kahip9/*.mtx)
[[ ${#graphs[@]} -eq 9 ]] || fail "Expected exactly 9 kahip9 graphs"
bash run_benchmark.sh --check report_seq_kahip9 report_par_kahip9 report_scaling_kahip9

if [[ "$mode" == check ]]; then
    # Small smoke test on a real compute node, including the 40-thread build.
    graph=../external/graphs/kahip9/belgium_osm.mtx
    for setting in seq:1 par:1 par:20 par:40; do
        variant=${setting%:*}
        threads=${setting#*:}
        line=$(OMP_NUM_THREADS="$threads" timeout 120 "$build_root/$variant/yagkp_bench" \
            --graph "$graph" --k 2 --algo yagkp --imbalance 0.05 --threads "$threads" --csv)
        echo "$variant, $line"
        awk -F, -v p="$threads" 'NF==11 && $1=="belgium_osm" && $2==1441295 && $3==1549970 &&
            $4==2 && $5==0.05 && $6=="yagkp" && $7==p && $8>0 && $11<=int($2*105/200) {ok=1}
            END {exit !ok}' <<< "$line" || fail "Unexpected smoke-test result"
    done
    echo "Report preflight passed"
elif [[ "$mode" == seq && -n "$out" ]]; then
    bash run_benchmark.sh --out "$out/seq" report_seq_kahip9
elif [[ "$mode" == par && -n "$out" ]]; then
    # Both plans must use the same node so that p=20 can be reused for scaling.
    bash run_benchmark.sh --out "$out/par" report_par_kahip9 report_scaling_kahip9
else
    fail "Usage: sbatch slurm/report.sbatch check|seq|par [results directory]"
fi
