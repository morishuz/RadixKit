#!/usr/bin/env python3
"""Turn results.csv from bench.cpp into the Markdown tables used in the docs.

usage: python3 tables.py results.csv > tables.md
"""
import csv
import sys
from collections import defaultdict

rows = list(csv.DictReader(open(sys.argv[1])))
data = {}
for r in rows:
    if r["ns_per_element"] == "FAIL":
        continue
    data[(r["task"], r["type"], r["dist"], int(r["n"]), r["method"])] = float(r["ns_per_element"])

methods = defaultdict(list)  # task -> methods in first-seen order
for r in rows:
    if r["method"] not in methods[r["task"]]:
        methods[r["task"]].append(r["method"])

TYPE = {"u32": "`uint32_t`", "u64": "`uint64_t`", "f32": "`float`", "f64": "`double`",
        "kv32": "32-bit key + payload", "kv64": "64-bit key + payload"}
DIST = {"uniform": "Uniform random", "few256": "256 distinct values", "zipf": "Zipf-like (many duplicates)",
        "sorted": "Already sorted", "nearly": "Nearly sorted (1% swapped)"}
STD = {"sort": "std::sort", "stable_sort": "std::stable_sort",
       "nth_element": "std::nth_element", "partial_sort": "std::partial_sort"}
LABEL = {"std::sort": "`std::sort`", "std::stable_sort": "`std::stable_sort`",
         "std::nth_element": "`std::nth_element`", "std::partial_sort": "`std::partial_sort`",
         "radixkit": "**RadixKit**", "floyd_rivest": "Floyd-Rivest"}


def size(n):
    return {1000: "1K", 100000: "100K", 1000000: "1M", 10000000: "10M"}.get(n, str(n))


def fmt(v):
    if v is None:
        return "–"
    return f"{v:.2f}" if v < 10 else f"{v:.1f}"


def grid(task, keys, label_of):
    """Rows = keys (type, dist, n); columns = methods; fastest per row in bold."""
    ms = [m for m in methods[task] if any((task, *k, m) in data for k in keys)]
    if "ska_sort" in ms:  # ska_sort is reported in the detailed tables only, after the others
        ms.remove("ska_sort")
        ms.insert(len(ms) - 1, "ska_sort")
    out = ["| " + " | ".join([""] + [LABEL.get(m, m) for m in ms]) + " |",
           "|---|" + "---:|" * len(ms)]
    for k in keys:
        vals = [data.get((task, *k, m)) for m in ms]
        if all(v is None for v in vals):
            continue
        best = min(v for v in vals if v is not None)
        cells = [f"**{fmt(v)}**" if v is not None and v <= best * 1.0001 else fmt(v) for v in vals]
        out.append("| " + " | ".join([label_of(k)] + cells) + " |")
    return "\n".join(out)


def headline(n):
    """One row per task: std baseline, fastest alternative, RadixKit, ratio.

    ska_sort is left out here (it is a small, unmaintained project) but appears in
    the detailed tables."""
    items = [("Sort 32-bit keys", "sort", "u32"), ("Sort 64-bit keys", "sort", "u64"),
             ("Sort `double`", "sort", "f64"),
             ("Sort records, 32-bit key", "sort", "kv32"), ("Sort records, 64-bit key", "sort", "kv64"),
             ("Stable sort records, 64-bit key", "stable_sort", "kv64"),
             ("Median (`nth_element`), 32-bit keys", "nth_element", "u32"),
             ("Median (`nth_element`), records", "nth_element", "kv64"),
             ("Smallest 100, sorted, 32-bit keys", "partial_sort", "u32")]
    out = ["| Task | `std::` | Fastest alternative | **RadixKit** | RadixKit vs. fastest |",
           "|---|---:|---|---:|---|"]
    for title, task, t in items:
        std = data.get((task, t, "uniform", n, STD[task]))
        rk = data.get((task, t, "uniform", n, "radixkit"))
        alts = [(v, m) for (ta, ty, d, nn, m), v in data.items()
                if ta == task and ty == t and d == "uniform" and nn == n and m not in ("radixkit", "ska_sort")]
        bv, bm = min(alts)
        if rk <= bv:
            ratio = f"**{bv / rk:.1f}x faster**"
        else:
            ratio = f"{rk / bv:.1f}x slower"
        name = LABEL.get(bm, bm)
        out.append(f"| {title} | {fmt(std)} | {fmt(bv)} ({name}) | {fmt(rk)} | {ratio} |")
    return "\n".join(out)


types_keys = ["u32", "u64", "f32", "f64"]
types_all = types_keys + ["kv32", "kv64"]
sizes = sorted({k[3] for k in data})
big = max(sizes)
dists = ["uniform", "few256", "zipf", "sorted", "nearly"]

print(f"## Headline ({size(big)} uniform random elements)\n")
print(headline(big))
print(f"\n## Sort, {size(big)} uniform random elements\n")
print(grid("sort", [(t, "uniform", big) for t in types_all], lambda k: TYPE[k[0]]))
for t in ["u32", "kv64"]:
    print(f"\n## Sort {TYPE[t]}, uniform random, by size\n")
    print(grid("sort", [(t, "uniform", n) for n in sizes], lambda k: size(k[2])))
for t in ["u32", "kv64"]:
    print(f"\n## Sort {TYPE[t]}, {size(big)} elements, by distribution\n")
    print(grid("sort", [(t, d, big) for d in dists], lambda k: DIST[k[1]]))
print("\n## Stable sort of records, uniform random\n")
print(grid("stable_sort", [(t, "uniform", n) for t in ["kv32", "kv64"] for n in sizes],
           lambda k: f"{TYPE[k[0]]}, {size(k[2])}"))
print(f"\n## Stable sort of records, {size(big)} elements, by distribution\n")
print(grid("stable_sort", [("kv64", d, big) for d in dists], lambda k: DIST[k[1]]))
for task, title in [("nth_element", "Median (`nth_element`)"), ("partial_sort", "Smallest 100, sorted (`partial_sort`)")]:
    print(f"\n## {title}, {size(big)} uniform random elements\n")
    print(grid(task, [(t, "uniform", big) for t in types_all], lambda k: TYPE[k[0]]))
    print(f"\n## {title}, `uint32_t`, by size\n")
    print(grid(task, [("u32", "uniform", n) for n in sizes], lambda k: size(k[2])))
    print(f"\n## {title}, `uint32_t`, {size(big)} elements, by distribution\n")
    print(grid(task, [("u32", d, big) for d in dists], lambda k: DIST[k[1]]))
