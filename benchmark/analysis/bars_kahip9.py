#!/usr/bin/env python3
"""Столбчатые диаграммы по results.csv и отметки таймаутов из errors.log.

    python3 analysis/bars_kahip9.py results/<прогон> [--eps 0.05] [--threads 1 20]

Требует common.py рядом со скриптом. Для каждого графа создаёт страницу
с разрезом, временем и дисбалансом. Статистика успешных повторов берётся
из common.load: медиана времени, среднее разреза и дисбаланса.
Результат сохраняется в bars_kahip9.pdf в первой папке прогона.
"""

import argparse
from collections import Counter
import re
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
matplotlib.rcParams["pdf.fonttype"] = 42
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from matplotlib.backends.backend_pdf import PdfPages  # noqa: E402
from matplotlib.patches import Patch  # noqa: E402
import pandas as pd  # noqa: E402

from common import load  # noqa: E402


TIMEOUT_LINE = re.compile(
    r"^===== \[\d+/\d+\] (\S+) k=(\d+) (\S+) threads=(\d+) "
    r"repeat=\d+: TIMEOUT \(\d+ s\)$"
)


def read_timeouts(run_dirs, eps):
    """Считает таймауты по графу, k, решателю и числу потоков."""
    counts = Counter()
    for run_dir in map(Path, run_dirs):
        log = run_dir / "errors.log"
        if not log.is_file():
            continue
        # В errors.log нет eps. Определяем его по CSV того же прогона.
        run_eps = pd.read_csv(run_dir / "results.csv", usecols=["eps"])["eps"].unique()
        if len(run_eps) != 1:
            raise SystemExit(f"Нельзя однозначно определить eps для {log}")
        if eps is not None and not np.isclose(run_eps[0], eps):
            continue
        for line in log.read_text(encoding="utf-8").splitlines():
            match = TIMEOUT_LINE.fullmatch(line.strip())
            if match:
                graph, k, solver, threads = match.groups()
                counts[graph, int(k), solver, int(threads)] += 1
    return counts


def plot_graph(pdf, graph, g, series, colors, timeouts, sizes, eps):
    ks = sorted(set(g["k"]) | {k for name, k, _, _ in timeouts if name == graph})
    x = np.arange(len(ks))
    width = 0.84 / len(series)

    fig, axes = plt.subplots(3, 1, figsize=(13, 10), sharex=True)
    ax_cut, ax_time, ax_imbalance = axes
    shown_by_threads = {}
    has_timeouts = False
    for i, (solver, threads) in enumerate(series):
        rows = g[(g["solver"] == solver) & (g["threads"] == threads)].set_index("k")
        positions = x + (i - (len(series) - 1) / 2) * width
        cut = rows["edge_cut"].reindex(ks)
        time = rows["time_ms"].reindex(ks).clip(lower=1)
        imbalance = 100 * rows["imbalance"].reindex(ks)
        key = solver, threads
        failures = [timeouts[graph, k, solver, threads] for k in ks]
        if not rows.empty or any(failures):
            shown_by_threads.setdefault(threads, []).append(
                Patch(facecolor=colors[key], label=solver)
            )
        for ax, values in zip(axes, (cut, time, imbalance)):
            ax.bar(positions, values, width, color=colors[key])
        for pos, k, failed in zip(positions, ks, failures):
            if failed:
                has_timeouts = True
                ok = int(rows["repeats"].get(k, 0))
                ax_time.text(pos, 0.97, f"{ok}/{ok + failed}", color=colors[key],
                             transform=ax_time.get_xaxis_transform(), ha="center",
                             va="top", rotation=90, fontsize=8, fontweight="bold")

    n, m = sizes
    fig.suptitle(f"{graph}   (n = {n:,}, m = {m:,})")
    ax_cut.set_ylabel("разрез, рёбра")
    ax_time.set_ylabel("время, мс")
    ax_time.set_yscale("log")
    ax_time.margins(y=0.28)
    ax_imbalance.set_ylabel("дисбаланс, %")
    ax_imbalance.axhline(100 * eps, color="0.35", linestyle=":", linewidth=1)
    ax_imbalance.set_xticks(x, [str(k) for k in ks])
    ax_imbalance.set_xlabel("k")
    for ax in axes:
        ax.grid(axis="y", alpha=0.3)
        ax.set_axisbelow(True)
    footer_y = 0.025
    if has_timeouts:
        fig.text(0.5, footer_y,
                 "Метки на диаграмме времени показывают число успешных запусков "
                 "из общего числа повторов с учётом таймаутов.",
                 ha="center", fontsize=9)
        footer_y += 0.022
    for threads, handles in sorted(shown_by_threads.items(), reverse=True):
        columns = min(5, len(handles))
        title = "Последовательные · 1 поток" if threads == 1 else f"Параллельные · {threads} потоков"
        legend = fig.legend(handles=handles, title=title, loc="lower center",
                            bbox_to_anchor=(0.5, footer_y), ncol=columns,
                            fontsize=9, frameon=False)
        legend_height = legend.get_window_extent().height / fig.bbox.height
        footer_y += legend_height + 0.005
    fig.tight_layout(rect=(0, footer_y + 0.015, 1, 0.96))
    pdf.savefig(fig)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("run_dirs", nargs="+",
                        help="папки прогонов; графики сохраняются в первую")
    parser.add_argument("--eps", type=float, help="дисбаланс, если в данных их несколько")
    parser.add_argument("--threads", type=int, nargs="+",
                        help="только запуски с этим числом потоков, например 24")
    args = parser.parse_args()
    run_dir = Path(args.run_dirs[0])

    df = load(args.run_dirs, args.eps)
    eps = df["eps"].iloc[0]
    sizes = {graph: (g["n"].iloc[0], g["m"].iloc[0]) for graph, g in df.groupby("graph")}
    timeouts = read_timeouts(args.run_dirs, args.eps)
    if args.threads:
        timeouts = Counter({key: n for key, n in timeouts.items() if key[3] in args.threads})
        # Comparison at a fixed number of threads
        df = df[df["threads"].isin(args.threads)]
        if df.empty:
            raise SystemExit(f"Нет запусков с числом потоков {args.threads}")
    extra = pd.DataFrame(
        [(solver, threads) for _, _, solver, threads in timeouts],
        columns=["solver", "threads"],
    )
    series = sorted(pd.concat([df[["solver", "threads"]], extra])
                    .drop_duplicates().itertuples(index=False, name=None))
    palette = list(plt.get_cmap("tab20").colors)
    palette = palette[::2] + palette[1::2]
    colors = {key: palette[i % len(palette)] for i, key in enumerate(series)}

    suffix = "_t" + "_".join(map(str, args.threads)) if args.threads else ""
    out = run_dir / f"bars_kahip9{suffix}.pdf"
    graphs = set(df["graph"]) | {graph for graph, _, _, _ in timeouts if graph in sizes}
    with PdfPages(out) as pdf:
        for graph in sorted(graphs, key=lambda name: (sizes[name][1], name)):
            plot_graph(pdf, graph, df[df["graph"] == graph], series, colors,
                       timeouts, sizes[graph], eps)
    print(f"Сохранено: {out} ({len(graphs)} стр.)")


if __name__ == "__main__":
    main()