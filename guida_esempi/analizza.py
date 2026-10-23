"""Analizza un solo esperimento omogeneo prodotto da omp_demo; non dati del renderer."""
import argparse
import csv
import math
import random
import statistics as st
from collections import defaultdict
from pathlib import Path


def percentile(values, probability):
    ordered = sorted(values)
    position = (len(ordered) - 1) * probability
    lo = int(position)
    hi = min(lo + 1, len(ordered) - 1)
    return ordered[lo] + (ordered[hi] - ordered[lo]) * (position - lo)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    parser.add_argument("--out", type=Path, default=Path("results/analysis"))
    args = parser.parse_args()
    groups = defaultdict(list)
    checksums = {}
    for filename in sorted(args.files):
        with filename.open(newline="") as stream:
            for row in csv.DictReader(stream):
                n, simd, threads = (int(row[k]) for k in ("n", "simd", "threads"))
                seconds = float(row["seconds"])
                checksum = float(row["checksum"])
                if (row["correct"] != "1" or not math.isfinite(seconds)
                        or seconds <= 0 or not math.isfinite(checksum)):
                    raise ValueError(f"Campione non valido in {filename}")
                if n in checksums and checksum != checksums[n]:
                    raise ValueError(f"Checksum incoerente per n={n}")
                checksums[n] = checksum
                key = (n, simd, row["mode"], threads, row["schedule"])
                groups[key].append(seconds)
    if not groups:
        raise ValueError("Nessun campione")
    for key, times in groups.items():
        if len(times) < 5:
            raise ValueError(f"Servono almeno 5 misure per {key}")
        n, simd, mode, threads, schedule = key
        if mode not in ("seq", "omp") or threads < 1 or simd not in (0, 1):
            raise ValueError(f"Configurazione non valida: {key}")
        if mode == "seq" and (threads != 1 or schedule != "none"):
            raise ValueError(f"Baseline sequenziale non valida: {key}")
        if (n, simd, "seq", 1, "none") not in groups:
            raise ValueError(f"Baseline sequenziale mancante per n={n}, simd={simd}")
    rng = random.Random(2026)
    bootstrap = {}
    for key, times in sorted(groups.items()):
        bootstrap[key] = [st.mean(rng.choices(times, k=len(times))) for _ in range(3000)]
    records = []
    for key, times in sorted(groups.items()):
        n, simd, mode, threads, schedule = key
        baseline = (n, simd, "seq", 1, "none")
        one_thread = (n, simd, "omp", 1, schedule)
        mean = st.mean(times)
        speedup = st.mean(groups[baseline]) / mean
        ratios = ([1.0] * 3000 if key == baseline else
                  [a / b for a, b in zip(bootstrap[baseline], bootstrap[key])])
        records.append(dict(n=n, simd=simd, mode=mode, threads=threads, schedule=schedule,
                            samples=len(times), mean_s=mean, std_s=st.stdev(times),
                            min_s=min(times), max_s=max(times), median_s=st.median(times),
                            mean_ci95_lo=percentile(bootstrap[key], 0.025),
                            mean_ci95_hi=percentile(bootstrap[key], 0.975),
                            speedup_seq=speedup, efficiency=speedup / threads,
                            speedup_ci95_lo=percentile(ratios, 0.025),
                            speedup_ci95_hi=percentile(ratios, 0.975),
                            speedup_omp1=(st.mean(groups[one_thread]) / mean
                                          if mode == "omp" and one_thread in groups else "")))
    args.out.mkdir(parents=True, exist_ok=True)
    with (args.out / "summary.csv").open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    curves = defaultdict(list)
    for row in records:
        if row["mode"] == "omp":
            curves[(row["n"], row["simd"], row["schedule"])].append(row)
    if not curves:
        raise ValueError("Mancano misure OpenMP per i grafici")
    for field, low, high, ylabel, name in [
        ("mean_s", "mean_ci95_lo", "mean_ci95_hi", "Tempo medio kernel (s)", "tempi.pdf"),
        ("speedup_seq", "speedup_ci95_lo", "speedup_ci95_hi", "Speedup rispetto al sequenziale", "speedup.pdf"),
    ]:
        fig, ax = plt.subplots(figsize=(7.5, 4.5), layout="constrained")
        for key, rows in sorted(curves.items()):
            rows.sort(key=lambda row: row["threads"])
            x = [row["threads"] for row in rows]
            line, = ax.plot(x, [row[field] for row in rows], "o-",
                            label=f"n={key[0]}, SIMD={key[1]}, {key[2]}")
            ax.fill_between(x, [row[low] for row in rows], [row[high] for row in rows],
                            color=line.get_color(), alpha=0.15)
        if field == "speedup_seq":
            maximum = max(row["threads"] for row in records)
            ax.plot([1, maximum], [1, maximum], "--", color="gray", label="Ideale S(p)=p")
        ax.set_xlabel("Thread effettivi")
        ax.set_ylabel(ylabel)
        ax.grid(alpha=0.25)
        ax.legend(fontsize=7)
        fig.savefig(args.out / name)
        plt.close(fig)
    print(f"{len(records)} configurazioni: {args.out / 'summary.csv'}")
    print("IC 95% bootstrap percentile: 3000 ricampionamenti, seed 2026; non prova di assenza di bias.")


if __name__ == "__main__":
    main()
