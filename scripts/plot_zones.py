#!/usr/bin/env python3
"""Figures and result tables for docs/demand-zones.md.

Re-runs the clustering from hex_week_profiles (same defaults as
cluster_zones.py), compares it with k-means and shape-only Ward, and writes
PNGs to docs/media/. Prints the markdown tables quoted in the write-up.
`python scripts/plot_zones.py [--out docs/media]`.
"""
import argparse
import sys
from pathlib import Path

import h3
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from matplotlib.collections import PolyCollection  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cluster_zones import (  # noqa: E402
    DEFAULT_SPATIAL_WEIGHT, DEFAULT_ZONES, ROOT, cluster, connect, load_city, planar_km,
    rank_by_volume,
)
from app.demand.pca import weighted_pca  # noqa: E402
from app.demand.zones import connect_components, cut  # noqa: E402

SPATIAL_SWEEP = (0.0, 0.005, 0.01, 0.02, 0.04, 0.08)
K_RANGE = range(2, 61)
DAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")

STYLE = {
    "figure.dpi": 150,
    "savefig.dpi": 150,
    "savefig.bbox": "tight",
    "font.size": 10,
    "axes.titlesize": 12,
    "axes.labelsize": 10,
    "axes.facecolor": "#f1f2f5",
    "axes.edgecolor": "#222222",
    "axes.grid": True,
    "grid.color": "white",
    "grid.linewidth": 1.0,
    "axes.axisbelow": True,
    "legend.frameon": False,
}
UNLABELED = "#4c7bd9"
PICK, DROP = "#d9622b", "#2f6fde"


def palette(n):
    """Distinct colours: the 10 strong tab20 hues first, then the 10 light ones."""
    tab = plt.get_cmap("tab20").colors
    order = [tab[2 * i] for i in range(10)] + [tab[2 * i + 1] for i in range(10)]
    return [order[i % 20] for i in range(n)]


# ---- metrics -------------------------------------------------------------

def shape_matrix(result):
    s = np.array([f[:-2] for f in result.features])
    return s, np.array(result.weights)


def shape_r2(shapes, w, labels):
    """Share of the (volume-weighted) shape variance explained by the zones."""
    labels = np.asarray(labels)
    mean = np.average(shapes, axis=0, weights=w)
    sst = float(np.sum(w * np.sum((shapes - mean) ** 2, axis=1)))
    sse = 0.0
    for z in np.unique(labels):
        m = labels == z
        if w[m].sum() > 0:
            c = np.average(shapes[m], axis=0, weights=w[m])
            sse += float(np.sum(w[m] * np.sum((shapes[m] - c) ** 2, axis=1)))
    return 1 - sse / sst


def pieces(labels, neighbors):
    """Connected pieces per zone on the clustering graph (1 = contiguous)."""
    out = {}
    for z in set(labels):
        members = {i for i, l in enumerate(labels) if l == z}
        seen, count = set(), 0
        for start in members:
            if start in seen:
                continue
            count += 1
            stack = [start]
            while stack:
                x = stack.pop()
                if x in seen:
                    continue
                seen.add(x)
                stack.extend((neighbors[x] & members) - seen)
        out[z] = count
    return out


def diameters(labels, xy):
    out = {}
    labels = np.asarray(labels)
    for z in np.unique(labels):
        p = xy[labels == z]
        d = np.sqrt(((p[:, None, :] - p[None, :, :]) ** 2).sum(-1))
        out[int(z)] = float(d.max())
    return out


def summary(name, shapes, w, labels, city, xy):
    labels = list(labels)
    sizes = np.bincount(labels)
    vol = np.bincount(labels, weights=w)
    pc = pieces(labels, connect_components(city.neighbors, city.positions))
    return {
        "method": name,
        "r2": shape_r2(shapes, w, labels),
        "largest": int(sizes.max()),
        "median": int(np.median(sizes)),
        "singletons": int((sizes == 1).sum()),
        "min_vol": float(vol.min()),
        "fragmented": sum(1 for v in pc.values() if v > 1),
        "pieces": sum(pc.values()),
        "diameter": max(diameters(labels, xy).values()),
    }


# ---- k-means baseline -----------------------------------------------------

def weighted_kmeans(x, w, k, restarts=10, iterations=100, seed=0):
    """Lloyd's algorithm with k-means++ seeding; best of `restarts` by inertia."""
    rng = np.random.default_rng(seed)
    best, best_inertia = None, np.inf
    for _ in range(restarts):
        centres = [x[rng.choice(len(x), p=w / w.sum())]]
        for _ in range(1, k):
            d2 = np.min(((x[:, None, :] - np.array(centres)[None]) ** 2).sum(-1), axis=1)
            p = w * d2
            centres.append(x[rng.choice(len(x), p=p / p.sum())])
        centres = np.array(centres)
        for _ in range(iterations):
            labels = ((x[:, None, :] - centres[None]) ** 2).sum(-1).argmin(1)
            new = np.array([
                np.average(x[labels == j], axis=0, weights=w[labels == j])
                if w[labels == j].sum() > 0 else centres[j]
                for j in range(k)
            ])
            if np.allclose(new, centres):
                break
            centres = new
        inertia = float((w * ((x - centres[labels]) ** 2).sum(1)).sum())
        if inertia < best_inertia:
            best, best_inertia = labels, inertia
    return best


# ---- drawing helpers ------------------------------------------------------

def hex_polygons(city):
    """Hex outlines on the same km plane as the clustering, shifted to start at 0."""
    lat0 = np.mean([h3.cell_to_latlng(h)[0] for h in city.hexes])
    kx = 111.32 * np.cos(np.radians(lat0))
    polys = [np.array([(lon * kx, lat * 110.57) for lat, lon in h3.cell_to_boundary(h)])
             for h in city.hexes]
    origin = np.min(np.vstack(polys), axis=0)
    return [p - origin for p in polys], origin


def draw_map(ax, polys, colors, title, labels=None, xy=None):
    ax.add_collection(PolyCollection(polys, facecolors=colors, edgecolors="white", linewidths=0.35))
    ax.autoscale_view()
    ax.set_aspect("equal")
    ax.set_title(title)
    ax.set_xlabel("x (km)")
    ax.set_ylabel("y (km)")
    if labels is not None:
        labels = np.asarray(labels)
        for z in np.unique(labels):
            cx, cy = xy[labels == z].mean(axis=0)
            ax.text(cx, cy, str(z), ha="center", va="center", fontsize=7, weight="bold",
                    color="#111111",
                    bbox={"boxstyle": "round,pad=0.15", "fc": "white", "ec": "none", "alpha": 0.75})


def pca_limits(coords):
    lo, hi = np.percentile(coords, [1, 99], axis=0)
    pad = (hi - lo) * 0.08
    return (lo[0] - pad[0], hi[0] + pad[0]), (lo[1] - pad[1], hi[1] + pad[1])


def draw_pca(ax, coords, w, colors, title, axes_info, lims):
    size = 8 + 70 * np.sqrt(w / w.max())
    order = np.argsort(-w)
    ax.scatter(coords[order, 0], coords[order, 1], s=size[order],
               c=[colors[i] for i in order] if isinstance(colors, list) else colors,
               alpha=0.85, edgecolors="white", linewidths=0.3)
    ax.set_xlim(lims[0])
    ax.set_ylim(lims[1])
    ax.set_title(title)
    ax.set_xlabel(f"PC1 ({100 * axes_info[0]:.0f}% of shape variance)")
    ax.set_ylabel(f"PC2 ({100 * axes_info[1]:.0f}%)")


# ---- figures --------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description="Figures for docs/demand-zones.md.")
    parser.add_argument("--out", type=Path, default=ROOT / "docs" / "media")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    sys.stdout.reconfigure(encoding="utf-8")  # tables use λ and ²
    plt.rcParams.update(STYLE)

    conn = connect()
    try:
        city = load_city(conn)
    finally:
        conn.close()

    n = len(city.hexes)
    polys, _ = hex_polygons(city)
    xy = np.array([p.mean(axis=0) for p in polys])  # hex centres on the drawn plane

    main_result = cluster(city, DEFAULT_ZONES, DEFAULT_SPATIAL_WEIGHT)
    shapes, w = shape_matrix(main_result)
    zones = main_result.zones
    colors = palette(DEFAULT_ZONES)

    pca = weighted_pca(shapes.tolist(), w.tolist())
    coords = np.array(pca.coords)
    lims = pca_limits(coords)

    # Fig. 1 - unlabeled vs clustered, in demand-shape space.
    fig, axs = plt.subplots(1, 2, figsize=(11, 4.8), sharex=True, sharey=True)
    draw_pca(axs[0], coords, w, UNLABELED, "Unlabeled hexes", pca.explained, lims)
    draw_pca(axs[1], coords, w, [colors[z] for z in zones],
             f"Clustered hexes ({DEFAULT_ZONES} zones)", pca.explained, lims)
    fig.savefig(args.out / "zones-pca.png")
    plt.close(fig)

    # Fig. 2 - unlabeled vs clustered, on the city map.
    fig, axs = plt.subplots(1, 2, figsize=(11, 5.4), sharex=True, sharey=True)
    vol = w / w.max()
    draw_map(axs[0], polys, plt.get_cmap("Blues")(0.15 + 0.85 * np.sqrt(vol)),
             "Hexes, shaded by weekly volume")
    draw_map(axs[1], polys, [colors[z] for z in zones],
             f"Demand zones ({DEFAULT_ZONES})", labels=zones, xy=xy)
    fig.savefig(args.out / "zones-map.png")
    plt.close(fig)

    # Fig. 3 - k-means vs shape-only Ward vs spatially-weighted Ward.
    km = rank_by_volume(list(weighted_kmeans(shapes, w, DEFAULT_ZONES)), w.tolist())
    ward0 = cluster(city, DEFAULT_ZONES, 0.0).zones
    methods = [
        ("k-means (shape only)", km),
        ("Ward, neighbours only (λ = 0)", ward0),
        (f"Ward, neighbours + position (λ = {DEFAULT_SPATIAL_WEIGHT})", zones),
    ]
    fig, axs = plt.subplots(2, 3, figsize=(15, 9.5))
    for col, (name, labels) in enumerate(methods):
        cols = [colors[z] for z in labels]
        draw_pca(axs[0, col], coords, w, cols, name, pca.explained, lims)
        draw_map(axs[1, col], polys, cols, name)
    fig.tight_layout()
    fig.savefig(args.out / "zones-comparison.png")
    plt.close(fig)

    rows = [summary(name, shapes, w, labels, city, xy) for name, labels in methods]

    # Fig. 4 - choosing k: merge cost and explained variance.
    costs = np.array([m.cost for m in main_result.merges])
    remaining = n - 1 - np.arange(len(costs))  # zones left after each merge
    r2_by_k = [shape_r2(shapes, w, cut(main_result.merges, n, k)) for k in K_RANGE]
    fig, axs = plt.subplots(1, 2, figsize=(11, 4.2))
    mask = remaining <= 60
    axs[0].plot(remaining[mask] + 1, costs[mask], marker="o", ms=3, color=UNLABELED)
    axs[0].set_yscale("log")
    axs[0].set_xlabel("zones before the merge (k)")
    axs[0].set_ylabel("Ward merge cost  (k → k − 1)")
    axs[0].set_title("Cost of each further merge")
    axs[1].plot(list(K_RANGE), r2_by_k, marker="o", ms=3, color=UNLABELED)
    axs[1].set_xlabel("number of zones (k)")
    axs[1].set_ylabel("shape variance explained (R²)")
    axs[1].set_title("Explained shape variance")
    for ax in axs:
        ax.axvline(DEFAULT_ZONES, ls="--", color="#555555", lw=1)
        ax.invert_xaxis() if ax is axs[0] else None
    fig.tight_layout()
    fig.savefig(args.out / "zones-choosing-k.png")
    plt.close(fig)

    # Fig. 5 - the spatial-weight trade-off at the chosen k.
    sweep = []
    for lam in SPATIAL_SWEEP:
        labels = cluster(city, DEFAULT_ZONES, lam).zones
        s = summary(f"λ = {lam}", shapes, w, labels, city, xy)
        sweep.append((lam, s))
    lam_x = [str(lam) for lam, _ in sweep]
    fig, axs = plt.subplots(1, 3, figsize=(14, 4))
    axs[0].plot(lam_x, [s["r2"] for _, s in sweep], marker="o", color=UNLABELED)
    axs[0].set_title("Shape variance explained (R²)")
    axs[1].plot(lam_x, [s["largest"] for _, s in sweep], marker="o", color=UNLABELED)
    axs[1].set_title("Largest zone (hexes)")
    axs[2].plot(lam_x, [s["diameter"] for _, s in sweep], marker="o", color=UNLABELED)
    axs[2].set_title("Widest zone (km)")
    for ax in axs:
        ax.set_xlabel("spatial weight λ (per km)")
        ax.axvline(lam_x.index(str(DEFAULT_SPATIAL_WEIGHT)), ls="--", color="#555555", lw=1)
    fig.tight_layout()
    fig.savefig(args.out / "zones-spatial-weight.png")
    plt.close(fig)

    # Fig. 6 - weekly profile of every zone (mean per hex, per hour).
    pick = np.array(city.pickups)
    drop = np.array(city.dropoffs)
    labels = np.asarray(zones)
    cols_n = 5
    rows_n = int(np.ceil(DEFAULT_ZONES / cols_n))
    fig, axs = plt.subplots(rows_n, cols_n, figsize=(16, 2.3 * rows_n), sharex=True)
    hours = np.arange(168)
    for z, ax in enumerate(axs.flat):
        if z >= DEFAULT_ZONES:
            ax.axis("off")
            continue
        m = labels == z
        ax.plot(hours, pick[m].sum(0), color=PICK, lw=1)
        ax.plot(hours, drop[m].sum(0), color=DROP, lw=1)
        ax.set_title(f"Zone {z} · {m.sum()} hexes", fontsize=9)
        ax.set_xticks(np.arange(0, 168, 24), DAYS, fontsize=7)
        ax.tick_params(axis="y", labelsize=7)
    fig.legend(["pickups / hour", "dropoffs / hour"], loc="upper center", ncol=2,
               bbox_to_anchor=(0.5, 1.02))
    fig.tight_layout()
    fig.savefig(args.out / "zones-profiles.png")
    plt.close(fig)

    # Tables for the write-up.
    print("PCA explained:", [round(x, 4) for x in pca.explained])
    for comp in pca.components:
        top = np.argsort(comp)
        name = lambda j: f"{'pickups' if j < 168 else 'dropoffs'} {DAYS[(j % 168) // 24]} {(j % 168) % 24:02d}h"
        print("  +", [name(j) for j in top[::-1][:4]], " -", [name(j) for j in top[:4]])
    header = ("| Method | Shape R² | Largest zone (hexes) | Median zone | Single-hex zones "
              "| Min weekly pickups+dropoffs | Zones split in pieces | Widest zone (km) |")
    print("\n" + header + "\n|---|---|---|---|---|---|---|---|")
    for r in rows:
        print(f"| {r['method']} | {r['r2']:.2f} | {r['largest']} | {r['median']} | {r['singletons']} "
              f"| {r['min_vol']:.0f} | {r['fragmented']} ({r['pieces']} pieces) | {r['diameter']:.1f} |")
    print("\n| λ | Shape R² | Largest zone | Median zone | Min weekly volume | Widest zone (km) |")
    print("|---|---|---|---|---|---|")
    for lam, s in sweep:
        print(f"| {lam} | {s['r2']:.2f} | {s['largest']} | {s['median']} | {s['min_vol']:.0f} "
              f"| {s['diameter']:.1f} |")
    print("\nR² at k:", {k: round(r, 3) for k, r in zip(K_RANGE, r2_by_k) if k in (5, 10, 15, 20, 25, 30, 40, 60)})
    print(f"\nFigures written to {args.out}")


if __name__ == "__main__":
    main()
