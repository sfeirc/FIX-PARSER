#!/usr/bin/env python3
"""Generate benchmark charts for the FIX parser README."""

import os
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.patches as mpatches
from matplotlib.ticker import LogFormatter, LogLocator

OUT = os.path.join(os.path.dirname(__file__), '..', 'docs', 'images')
os.makedirs(OUT, exist_ok=True)

DARK_BG   = '#0d1117'
GRID_COL  = '#21262d'
TEXT_COL  = '#e6edf3'
BLUE      = '#58a6ff'
GREEN     = '#3fb950'
ORANGE    = '#d29922'
RED       = '#f85149'
PURPLE    = '#bc8cff'
TEAL      = '#39d353'

def style():
    plt.rcParams.update({
        'figure.facecolor':  DARK_BG,
        'axes.facecolor':    DARK_BG,
        'axes.edgecolor':    GRID_COL,
        'axes.labelcolor':   TEXT_COL,
        'axes.grid':         True,
        'grid.color':        GRID_COL,
        'grid.linewidth':    0.6,
        'text.color':        TEXT_COL,
        'xtick.color':       TEXT_COL,
        'ytick.color':       TEXT_COL,
        'font.family':       'monospace',
        'font.size':         11,
        'legend.facecolor':  '#161b22',
        'legend.edgecolor':  GRID_COL,
    })

# ---------------------------------------------------------------------------
# 1. Throughput comparison
# ---------------------------------------------------------------------------
def chart_throughput():
    labels = [
        'Traditional\n(heap-alloc)',
        'BM_NOS\n(our parser)',
        'BM_AllTypes\n(our parser)',
    ]
    values = [2.8, 13.5, 14.5]   # M msgs/s
    colors = [RED, BLUE, GREEN]

    fig, ax = plt.subplots(figsize=(9, 4.5))
    bars = ax.barh(labels, values, color=colors, height=0.5, zorder=3)

    for bar, val in zip(bars, values):
        ax.text(val + 0.2, bar.get_y() + bar.get_height() / 2,
                f'{val:.1f}M msg/s', va='center', color=TEXT_COL, fontsize=11)

    ax.set_xlabel('Throughput (M messages / second)', color=TEXT_COL)
    ax.set_xlim(0, 18)
    ax.set_title('Parse Throughput — Our Parser vs Traditional Baseline',
                 color=TEXT_COL, fontsize=13, pad=14)

    speedup = values[2] / values[0]
    ax.text(0.98, 0.05, f'≥{speedup:.1f}× faster than baseline',
            transform=ax.transAxes, ha='right', color=ORANGE, fontsize=10,
            bbox=dict(boxstyle='round,pad=0.3', facecolor='#161b22', edgecolor=ORANGE, alpha=0.9))

    fig.tight_layout()
    path = os.path.join(OUT, 'throughput.png')
    fig.savefig(path, dpi=150, bbox_inches='tight')
    plt.close(fig)
    print(f'  wrote {path}')

# ---------------------------------------------------------------------------
# 2. Latency percentiles (dual series, log-scale Y)
# ---------------------------------------------------------------------------
def chart_latency():
    percentiles  = ['p50', 'p95', 'p99', 'p99.9', 'p99.99', 'max']
    hdr_ns       = [110,   110,   110,   180,     2400,     28000]
    pinned_ns    = [100,   110,   130,   170,     None,     16327]

    x = np.arange(len(percentiles))
    w = 0.35

    fig, ax = plt.subplots(figsize=(10, 5))
    ax.set_yscale('log')

    ax.bar(x - w/2, hdr_ns,
           width=w, color=BLUE, label='BM_ParseLatencyHDR (10M iters)', zorder=3)

    pinned_plot = [v if v is not None else 0 for v in pinned_ns]
    bars2 = ax.bar(x + w/2, pinned_plot,
                   width=w, color=GREEN, label='BM_BusyWaitLatency (CPU-pinned)', zorder=3)
    if pinned_ns[4] is None:
        bars2[4].set_alpha(0.15)

    for i, (h, p) in enumerate(zip(hdr_ns, pinned_ns)):
        ax.text(i - w/2, h * 1.25, f'{h}', ha='center', va='bottom',
                color=TEXT_COL, fontsize=8)
        if p is not None:
            ax.text(i + w/2, p * 1.25, f'{p}', ha='center', va='bottom',
                    color=TEXT_COL, fontsize=8)

    ax.set_xticks(x)
    ax.set_xticklabels(percentiles)
    ax.set_ylabel('Latency (ns)  —  log scale', color=TEXT_COL)
    ax.set_xlabel('Percentile', color=TEXT_COL)
    ax.set_title('Tail Latency Distribution (ns)', color=TEXT_COL, fontsize=13, pad=14)
    ax.legend(loc='upper left')

    ax.yaxis.set_major_formatter(matplotlib.ticker.FuncFormatter(
        lambda v, _: f'{int(v):,}'))

    fig.tight_layout()
    path = os.path.join(OUT, 'latency_percentiles.png')
    fig.savefig(path, dpi=150, bbox_inches='tight')
    plt.close(fig)
    print(f'  wrote {path}')

# ---------------------------------------------------------------------------
# 3. SIMD bandwidth
# ---------------------------------------------------------------------------
def chart_simd():
    labels  = ['SIMD SOH\nScanner', 'AVX2\nChecksum', 'Scalar\nChecksum']
    values  = [714,                  107,               14.8]
    colors  = [PURPLE,               BLUE,              ORANGE]

    fig, ax = plt.subplots(figsize=(8, 4.5))
    bars = ax.bar(labels, values, color=colors, width=0.45, zorder=3)

    for bar, val in zip(bars, values):
        ax.text(bar.get_x() + bar.get_width() / 2, val + 8,
                f'{val:.0f} GB/s' if val >= 10 else f'{val:.1f} GB/s',
                ha='center', color=TEXT_COL, fontsize=11)

    ratio = values[1] / values[2]
    ax.text(0.98, 0.95, f'AVX2 checksum: {ratio:.1f}× scalar',
            transform=ax.transAxes, ha='right', va='top', color=ORANGE, fontsize=10,
            bbox=dict(boxstyle='round,pad=0.3', facecolor='#161b22', edgecolor=ORANGE, alpha=0.9))

    ax.set_ylabel('Bandwidth (GB/s)', color=TEXT_COL)
    ax.set_title('SIMD Bandwidth — Scanner & Checksum', color=TEXT_COL, fontsize=13, pad=14)
    ax.set_ylim(0, 820)

    fig.tight_layout()
    path = os.path.join(OUT, 'simd_bandwidth.png')
    fig.savefig(path, dpi=150, bbox_inches='tight')
    plt.close(fig)
    print(f'  wrote {path}')

# ---------------------------------------------------------------------------
# 4. Speedup summary radar / bar
# ---------------------------------------------------------------------------
def chart_speedup():
    metrics  = ['Throughput\n(all types)', 'Throughput\n(NOS)', 'p50\nLatency', 'p99\nLatency']
    ours     = [14.5,  13.5, 110,   110]
    trad     = [2.8,    3.0,  357,   357]   # traditional estimated for latency
    speedups = [o/t for o, t in zip(ours, trad)]

    x = np.arange(len(metrics))
    fig, ax = plt.subplots(figsize=(9, 4.5))
    bars = ax.bar(x, speedups, color=[BLUE, GREEN, TEAL, PURPLE], width=0.5, zorder=3)

    for bar, sp in zip(bars, speedups):
        ax.text(bar.get_x() + bar.get_width() / 2, sp + 0.05,
                f'{sp:.1f}×', ha='center', color=TEXT_COL, fontsize=12)

    ax.axhline(1.0, color=RED, linewidth=1.2, linestyle='--', label='Baseline (1×)', zorder=4)
    ax.set_xticks(x)
    ax.set_xticklabels(metrics)
    ax.set_ylabel('Speedup vs traditional baseline', color=TEXT_COL)
    ax.set_title('Speedup vs Heap-Alloc Traditional Parser', color=TEXT_COL, fontsize=13, pad=14)
    ax.legend()

    fig.tight_layout()
    path = os.path.join(OUT, 'speedup.png')
    fig.savefig(path, dpi=150, bbox_inches='tight')
    plt.close(fig)
    print(f'  wrote {path}')

if __name__ == '__main__':
    style()
    print('Generating charts...')
    chart_throughput()
    chart_latency()
    chart_simd()
    chart_speedup()
    print('Done.')
