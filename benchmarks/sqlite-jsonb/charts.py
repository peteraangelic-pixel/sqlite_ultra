#!/usr/bin/env python3
"""Render charts from results/results.json (SQLite JSONB baseline suite)."""
import json
import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
R = json.load(open(os.path.join(HERE, "results", "results.json")))
OUT = os.path.join(HERE, "charts")
os.makedirs(OUT, exist_ok=True)

C_TEXT = "#d62728"
C_JSONB = "#1f77b4"
C_HYB = "#2ca02c"
C_GRAY = "#7f7f7f"
plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False,
                     "figure.dpi": 150, "savefig.bbox": "tight", "axes.unicode_minus": False, "font.family": "DejaVu Sans"})


def save(fig, name):
    p = os.path.join(OUT, name)
    fig.savefig(p)
    plt.close(fig)
    print("saved", p)


# 1. scan suite ratios
if R["scan"]:
    corpora = list(R["scan"].keys())
    fig, ax = plt.subplots(figsize=(10, 6.5))
    y = 0
    yticks, ylabels = [], []
    for ci, c in enumerate(corpora):
        qs = R["scan"][c]["queries"]
        for q in qs:
            color = plt.cm.tab10(ci)
            ax.barh(y, q["ratio"], color=color, height=0.8)
            ax.text(q["ratio"] + 0.05, y, f"{q['ratio']:.2f}x", va="center", fontsize=8)
            yticks.append(y); ylabels.append(f"{c}: {q['query']}")
            y += 1
        y += 0.6
    ax.axvline(1.0, color="black", lw=0.8, ls="--")
    ax.set_yticks(yticks); ax.set_yticklabels(ylabels, fontsize=8)
    ax.invert_yaxis()
    ax.set_xlabel("Speed-up of JSONB column over TEXT column (TEXT ms / JSONB ms, best of 3)")
    ax.set_title("Same query, same data: TEXT column vs JSONB column (SQLite %s)" % R["env"]["sqlite_version"])
    from matplotlib.patches import Patch
    ax.legend(handles=[Patch(color=plt.cm.tab10(i), label=c) for i, c in enumerate(corpora)],
              loc="lower right", fontsize=8)
    save(fig, "fig1_scan_speedup.png")

# 2. key position
if R["keypos"]:
    kp = R["keypos"]
    x = [r["n_keys"] for r in kp]
    fig, ax = plt.subplots(figsize=(8, 5))
    for key, label, color, ls in (("text_last_us", "TEXT, last key (full parse every call)", C_TEXT, "-"),
                                  ("text_first_us", "TEXT, first key", C_TEXT, ":"),
                                  ("jsonb_last_us", "JSONB, last key", C_JSONB, "-"),
                                  ("jsonb_first_us", "JSONB, first key", C_JSONB, ":")):
        ax.plot(x, [r[key] for r in kp], marker="o", color=color, ls=ls, label=label)
    ax.set_xscale("log", base=2); ax.set_yscale("log")
    ax.set_xlabel("Number of keys in the object (key = k0 ... kN-1)")
    ax.set_ylabel("Time per json_extract() call, microseconds")
    ax.set_title("Cost of one json_extract depends on the key position, even in JSONB")
    ax.grid(True, which="both", alpha=0.25)
    ax.legend(fontsize=8)
    save(fig, "fig2_key_position.png")

# 3. arrays
if R["arrays"]:
    a = R["arrays"]
    x = [r["n"] for r in a]
    fig, ax = plt.subplots(figsize=(8, 5))
    series = (("text_count_ms", "json_each over TEXT column: count", C_TEXT, "-"),
              ("jsonb_count_ms", "json_each over JSONB column: count", C_JSONB, "-"),
              ("text_each_v_ms", "json_each + value->>'$.v' over TEXT", C_TEXT, "--"),
              ("jsonb_each_v_ms", "json_each + value->>'$.v' over JSONB", C_JSONB, "--"),
              ("jsonb_each_v_jsonb_ms", "jsonb_each + value->>'$.v' over JSONB", C_HYB, "-"))
    for key, label, color, ls in series:
        ax.plot(x, [r[key] for r in a], marker="o", color=color, ls=ls, label=label)
    ax.set_xscale("log"); ax.set_yscale("log")
    ax.set_xlabel("Array length N (one row, array of {v:i} objects)")
    ax.set_ylabel("Query time, ms")
    ax.set_title("json_each vs jsonb_each: per-element re-parse of values")
    ax.grid(True, which="both", alpha=0.25)
    ax.legend(fontsize=8)
    save(fig, "fig3_arrays.png")

# 4. index demo
if R["index"]:
    d = R["index"]
    qs = d["queries"]
    fig, ax = plt.subplots(figsize=(9, 5))
    colors = {"scan": C_TEXT, "idx": C_JSONB, "shadow": C_HYB}
    vals, labels, cols = [], [], []
    for q in qs:
        vals.append(q["ms"]); labels.append(q["label"])
        phase = q.get("phase", "")
        cols.append(colors["shadow"] if phase == "shadow" else
                    colors["idx"] if phase == "expr idx" else colors["scan"])
    bars = ax.bar(range(len(vals)), vals, color=cols)
    for b, v in zip(bars, vals):
        ax.text(b.get_x() + b.get_width() / 2, v * 1.08, f"{v:.1f}", ha="center", fontsize=8)
    ax.set_yscale("log")
    ax.set_xticks(range(len(labels))); ax.set_xticklabels(labels, rotation=30, ha="right", fontsize=8)
    ax.set_ylabel("Query time, ms (log scale)")
    ax.set_title(f"Path lookup on {d['n_rows']:,} rows: full scan vs expression index vs shadow index")
    from matplotlib.patches import Patch
    ax.legend(handles=[Patch(color=C_TEXT, label="full scan"), Patch(color=C_JSONB, label="expression index on json_extract"),
                       Patch(color=C_HYB, label="shadow index table (extension prototype)")], fontsize=8)
    save(fig, "fig4_index_workarounds.png")

# 5. storage and load cost
if R["scan"]:
    fig, axes = plt.subplots(1, 2, figsize=(10, 4.2))
    names = list(R["scan"].keys())
    # per-document bytes (length(doc) / length(jsonb(doc))); whole-DB sizes include both tables
    t = [R["scan"][n]["avg_text_bytes"] for n in names]
    j = [R["scan"][n]["avg_jsonb_bytes"] for n in names]
    xx = np.arange(len(names))
    axes[0].bar(xx - 0.2, t, 0.4, color=C_TEXT, label="TEXT")
    axes[0].bar(xx + 0.2, j, 0.4, color=C_JSONB, label="JSONB")
    axes[0].set_xticks(xx); axes[0].set_xticklabels(names, rotation=20, ha="right", fontsize=8)
    axes[0].set_ylabel("Average bytes per document (TEXT vs jsonb(doc))")
    axes[0].set_yscale("log"); axes[0].legend(fontsize=8); axes[0].set_title("Stored size")
    for i, (a, b) in enumerate(zip(t, j)):
        axes[0].text(i, max(a, b) * 1.15, f"{b / a * 100:.0f}%", ha="center", fontsize=8)
    conv = [R["scan"][n]["text_to_jsonb_us_per_doc"] for n in names]
    axes[1].bar(xx, conv, color=C_GRAY)
    axes[1].set_xticks(xx); axes[1].set_xticklabels(names, rotation=20, ha="right", fontsize=8)
    axes[1].set_ylabel("Microseconds per document (in-memory insert)")
    axes[1].set_yscale("log"); axes[1].set_title("Write-side cost of text -> JSONB conversion")
    for i, v in enumerate(conv):
        axes[1].text(i, v * 1.15, f"{v:.1f}", ha="center", fontsize=8)
    save(fig, "fig5_storage_write_cost.png")

# 6. threads
if R["threads"]:
    th = R["threads"]
    fig, ax = plt.subplots(figsize=(6, 4.2))
    ns = sorted(int(k) for k in next(iter(th.values())).keys())
    for label, color in (("text", C_TEXT), ("jsonb", C_JSONB)):
        ax.plot(ns, [th[label][str(n)]["scans_per_s"] for n in ns], marker="o", color=color, label=label.upper())
    ax.set_xlabel("Reader threads (separate connections, file DB)")
    ax.set_ylabel("Full-table json_extract scans per second")
    ax.set_title("Read scaling (Neoverse-N1, 6 vCPU)")
    ax.set_xticks(ns); ax.grid(True, alpha=0.25); ax.legend()
    save(fig, "fig6_threads.png")
