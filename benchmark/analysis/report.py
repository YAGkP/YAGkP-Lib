#!/usr/bin/env python3
"""Aggregate the kahip9 report experiments with November comparator results.

Run from benchmark/: python3 analysis/report.py results/<report directory>
The original CSV files are never modified.
"""
import argparse
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

from common import geomean

BASELINE = Path(__file__).resolve().parent.parent / "results/2026-11-17_00-47-19_compare_kahip9"
KS = [2, 4, 8, 16, 32, 64]
SCALE_KS = [2, 16, 64]
SCALE_THREADS = [1, 2, 4, 8, 10, 12, 16, 20, 40]
SEQ_SOLVERS = ["yagkp", "metis_kway", "metis_recursive", "kahip_fast", "kahip_eco"]
PAR_SOLVERS = ["yagkp", "scotch", "mtmetis_kway", "mtmetis_recursive",
               "kaminpar_fast", "kaminpar_default", "kaminpar_eco"]
KEYS = ["graph", "k", "solver", "threads", "repeat"]


def read_run(path):
    frame = pd.read_csv(path / "results.csv")
    if frame.duplicated(KEYS).any() or not frame["eps"].eq(0.05).all():
        raise ValueError(f"{path}: duplicate runs or unexpected imbalance")
    if (frame["time_ms"] <= 0).any() or (frame["edge_cut"] < 0).any():
        raise ValueError(f"{path}: nonpositive time or negative cut")
    frame["source"] = str(path)
    return frame


def read_info(path):
    return {key.strip(): value.strip()
            for key, value in (line.split(":", 1) for line in
                               (path / "info.txt").read_text().splitlines() if ":" in line)}


def check_info(old, seq, par, scale):
    for directory, variant in [(seq, "seq"), (par, "par"), (scale, "par")]:
        info = read_info(directory)
        if info["variant"] != variant:
            raise ValueError(f"{directory}: wrong variant")
        for field in ("cpu", "cores", "omp", "flags", "gklib", "metis", "scotch",
                      "kahip", "mtmetis", "tbb", "kaminpar"):
            if info[field] != old[field]:
                raise ValueError(f"{directory}: {field} differs from November")
        if info["compiler"] != old["compiler"]:
            print(f"WARNING: {directory}: compiler differs from November")
    a, b, c = map(read_info, [seq, par, scale])
    if len({a["project"], b["project"], c["project"]}) != 1:
        raise ValueError("Runs use different project versions")
    for field in ("host", "job", "compiler", "flags"):
        if b[field] != c[field]:
            raise ValueError(f"Comparison and scaling must share the same parallel job ({field})")


def validate(frame, graphs, ks, solvers, threads, label):
    dims = frame[["graph", "n", "m"]].drop_duplicates()
    for row in dims.itertuples(index=False):
        if row.graph not in graphs or graphs[row.graph] != (row.n, row.m):
            raise ValueError(f"{label}: graph dimensions differ: {row.graph}")
    if not (frame["k"].isin(ks) & frame["solver"].isin(solvers) &
            frame["threads"].isin(threads) & frame["repeat"].isin([0, 1, 2])).all():
        raise ValueError(f"{label}: unexpected experiment parameters")


def aggregate(frame, grid):
    frame = frame.copy()
    # All inputs are read with unit vertex and edge weights. Match YAGkP's
    # floor((1+eps)*n/k) with the lower bound ceil(n/k), using exact integers.
    limit = np.maximum(frame["n"] * 105 // (frame["k"] * 100),
                       (frame["n"] + frame["k"] - 1) // frame["k"])
    frame["valid"] = frame["max_part"] <= limit
    keys = KEYS[:-1]
    grouped = frame.groupby(keys)
    counts = grouped["valid"].agg(successful="size", valid="sum")
    valid = frame[frame["valid"]].groupby(keys)
    measures = valid.agg(time_ms=("time_ms", "median"), edge_cut=("edge_cut", "mean"))
    result = counts.join(measures).reindex(grid)
    result[["successful", "valid"]] = result[["successful", "valid"]].fillna(0).astype(int)
    result["missing"] = 3 - result["successful"]
    result["unbalanced"] = result["successful"] - result["valid"]
    return result.reset_index(), frame


def grid(graphs, ks, solvers, threads):
    return pd.MultiIndex.from_product([sorted(graphs), ks, solvers, threads], names=KEYS[:-1])


def positive_geomean(values):
    values = values.dropna()
    return geomean(values) if len(values) else np.nan


def compare(frame, graphs, solvers, threads, out, name):
    instances, raw = aggregate(frame, grid(graphs, KS, solvers, [threads]))
    raw.to_csv(out / f"{name}_raw.csv", index=False)
    base = instances[instances["solver"] == "yagkp"].set_index(["graph", "k"])["time_ms"]
    instances = instances.join(base.rename("base_time_ms"), on=["graph", "k"])
    instances["time_ratio"] = instances["time_ms"] / instances["base_time_ms"]
    best = instances.groupby(["graph", "k"])["edge_cut"].transform("min")
    instances["cut_ratio"] = instances["edge_cut"] / best.where(best > 0)
    instances.loc[(best == 0) & (instances["edge_cut"] == 0), "cut_ratio"] = 1.0
    instances.to_csv(out / f"{name}_instances.csv", index=False)
    summary = instances.groupby(["solver", "k"], as_index=False).agg(
        time_ratio=("time_ratio", positive_geomean),
        time_graphs=("time_ratio", "count"),
        cut_ratio=("cut_ratio", "mean"),
        cut_graphs=("cut_ratio", "count"),
        valid=("valid", "sum"), missing=("missing", "sum"), unbalanced=("unbalanced", "sum"))
    summary["cut_excess_pct"] = 100 * (summary["cut_ratio"] - 1)
    summary.to_csv(out / f"{name}_summary.csv", index=False)
    fig, axes = plt.subplots(2, 1, figsize=(9, 8), sharex=True)
    for solver in solvers:
        rows = summary[summary["solver"] == solver].sort_values("k")
        axes[0].plot(rows["k"], rows["cut_excess_pct"], marker="o", label=solver)
        axes[1].plot(rows["k"], rows["time_ratio"], marker="o", label=solver)
        for ax, metric, count in [(axes[0], "cut_excess_pct", "cut_graphs"),
                                  (axes[1], "time_ratio", "time_graphs")]:
            for r in rows.itertuples():
                y = getattr(r, metric)
                n = getattr(r, count)
                if n < len(graphs) and np.isfinite(y):
                    ax.annotate(f"{n}/{len(graphs)}", (r.k, y), fontsize=7)
    axes[0].set_ylabel("Разрез относительно лучшего, +%")
    axes[1].set_ylabel("Время / время YAGkP")
    axes[1].set_yscale("log")
    axes[1].axhline(1, color="grey", linestyle="--")
    axes[0].legend(ncol=3, fontsize=8)
    axes[-1].set_xscale("log", base=2)
    finish(fig, axes, KS, "Число частей", out / f"{name}.pdf")


def scaling(frame, graphs, out):
    instances, raw = aggregate(frame, grid(graphs, SCALE_KS, ["yagkp"], SCALE_THREADS))
    raw.to_csv(out / "scaling_raw.csv", index=False)
    base = instances[instances["threads"] == 1].set_index(["graph", "k"])
    instances = instances.join(base[["time_ms", "edge_cut"]].add_suffix("_1"), on=["graph", "k"])
    instances["speedup"] = instances["time_ms_1"] / instances["time_ms"]
    instances["efficiency"] = instances["speedup"] / instances["threads"]
    instances["cut_ratio"] = instances["edge_cut"] / instances["edge_cut_1"].where(
        instances["edge_cut_1"] > 0)
    instances.loc[(instances["edge_cut_1"] == 0) & (instances["edge_cut"] == 0), "cut_ratio"] = 1
    instances.to_csv(out / "scaling_instances.csv", index=False)
    summary = instances.groupby(["k", "threads"], as_index=False).agg(
        speedup=("speedup", positive_geomean),
        min_speedup=("speedup", "min"), max_speedup=("speedup", "max"),
        time_graphs=("speedup", "count"),
        efficiency=("efficiency", positive_geomean),
        cut_ratio=("cut_ratio", "mean"),
        cut_graphs=("cut_ratio", "count"),
        valid=("valid", "sum"), missing=("missing", "sum"), unbalanced=("unbalanced", "sum"))
    summary["cut_change_pct"] = 100 * (summary["cut_ratio"] - 1)
    summary.to_csv(out / "scaling_summary.csv", index=False)
    fig, axes = plt.subplots(3, 1, figsize=(9, 10), sharex=True)
    for k in SCALE_KS:
        rows = summary[summary["k"] == k].sort_values("threads")
        for ax, key in zip(axes, ["speedup", "efficiency", "cut_change_pct"]):
            ax.plot(rows["threads"], rows[key], marker="o", label=f"k = {k}")
    axes[0].set_ylabel("Ускорение")
    axes[0].legend()
    axes[1].set_ylabel("Эффективность")
    axes[2].set_ylabel("Изменение разреза, %")
    finish(fig, axes, SCALE_THREADS, "Число потоков", out / "scaling.pdf")


def finish(fig, axes, ticks, label, path):
    for ax in axes:
        ax.grid(alpha=0.25)
    axes[-1].set_xticks(ticks, labels=[str(tick) for tick in ticks])
    axes[-1].set_xlabel(label)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--baseline", type=Path, default=BASELINE)
    args = parser.parse_args()
    run = args.run.resolve()
    seq = run / "seq"
    par = run / "par/report_par_kahip9"
    scale = run / "par/report_scaling_kahip9"
    check_info(read_info(args.baseline), seq, par, scale)
    old = read_run(args.baseline)
    old = old[old["solver"] != "yagkp"].copy()
    graphs = {r.graph: (r.n, r.m) for r in old[["graph", "n", "m"]].drop_duplicates().itertuples()}
    if len(graphs) != 9:
        raise ValueError("Expected 9 graphs in the baseline")
    s, p, a = map(read_run, [seq, par, scale])
    validate(s, graphs, KS, ["yagkp"], [1], "seq")
    validate(p, graphs, KS, ["yagkp"], [20], "par")
    validate(a, graphs, SCALE_KS, ["yagkp"], [t for t in SCALE_THREADS if t != 20], "scale")
    out = run / "analysis"
    out.mkdir(exist_ok=True)
    compare(pd.concat([s, old[old["threads"] == 1]]), graphs, SEQ_SOLVERS, 1, out, "sequential")
    compare(pd.concat([p, old[old["threads"] == 20]]), graphs, PAR_SOLVERS, 20, out, "parallel")
    scaling(pd.concat([a, p[p["k"].isin(SCALE_KS)]]), graphs, out)
    print(f"Saved aggregate CSVs and three PDF figures to {out}")


if __name__ == "__main__":
    main()
