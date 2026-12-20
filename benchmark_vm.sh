#!/usr/bin/env bash

# Benchmark dei renderer.
# Il seguente codice è generato con l'ausilio dell'AI.

set -euo pipefail
export LC_ALL=C
export OMP_DYNAMIC=FALSE
export OMP_PLACES="${OMP_PLACES:-threads}"
export OMP_PROC_BIND="${OMP_PROC_BIND:-close}"

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
ROOT="$PWD"

# Configurazione (modificabile anche da terminale)
read -r -a threadList <<< "${THREADS:-1 2 4 6 8 12}"
read -r -a tileList <<< "${TILES:-32 64 128 256}"
read -r -a resolutions <<< "${RESOLUTIONS:-1024 2048 4096}"
read -r -a sizes <<< "${SIZES:-10k 100k 1m}"
REPS=${REPS:-5}
VALIDATE=${VALIDATE:-1}
CXX=${CXX:-g++}

# Sorgenti
SEQ_SRC="$ROOT/src/renderer/seq_renderer.cpp"
PAR_SRC="$ROOT/src/renderer/par_renderer.cpp"

# Un solo file permanente per tutta la campagna sperimentale
mkdir -p "$ROOT/results/benchmarks"
RESULT="$ROOT/results/benchmarks/benchmark_$(date +%Y%m%d_%H%M%S)_$$.txt"

# Compilazione e PNG temporanei: non sovrascriviamo le immagini del progetto.
WORK=$(mktemp -d)
trap 'rm -rf -- "$WORK"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir -p "$WORK/src/renderer/"{seq_results,tile_optimized_results}

flags=(-std=c++17 -O3 -march=native -ffp-contract=off -Wall -Wextra -Wpedantic)
read -r -a pngFlags <<< "$(pkg-config --cflags --libs libpng)"

# Il supporto di --no-png dipende dalla versione del sorgente.
seqArgs=(); parArgs=()
if grep -Fq '"--no-png"' "$SEQ_SRC"; then seqArgs=(--no-png); fi
if grep -Fq '"--no-png"' "$PAR_SRC"; then parArgs=(--no-png); fi

# Informazioni per rendere riproducibili gli esperimenti
{
    echo '# BENCHMARK RENDERER C++ / OPENMP'
    echo "# Data: $(date -Is)"
    echo "# Host: $(hostname)"
    echo "# Kernel: $(uname -srmo)"
    echo "# Compilatore: $($CXX --version | sed -n '1p')"
    echo "# libpng: $(pkg-config --modversion libpng)"
    echo "# Flag comuni: ${flags[*]}"
    echo '# Flag aggiuntivi per i paralleli: -fopenmp'
    echo "# Thread: ${threadList[*]} | Tile: ${tileList[*]} | Ripetizioni: $REPS"
    echo "# Risoluzioni: ${resolutions[*]} | Dataset: ${sizes[*]}"
    echo "# OMP_DYNAMIC=$OMP_DYNAMIC OMP_PLACES=$OMP_PLACES OMP_PROC_BIND=$OMP_PROC_BIND"
    echo "# OMP_THREAD_LIMIT=${OMP_THREAD_LIMIT:-default}"
    echo "# PNG durante benchmark: seq=${seqArgs[*]:-salva} tile_opt=${parArgs[*]:-salva}"
    echo '# Tempi in secondi, esclusi caricamento CSV e scrittura PNG.'
    echo '# Hardware:'
    lscpu | sed 's/^/# /'
    free -h | sed 's/^/# /'
    if git -C "$ROOT" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "# Git commit: $(git -C "$ROOT" rev-parse HEAD)"
        echo '# Git status:'
        git -C "$ROOT" status --short | sed 's/^/# /'
    fi
    echo '# SHA256 dei sorgenti e dei dataset:'
    sha256sum "$SEQ_SRC" "$PAR_SRC" | sed 's/^/# /'
    for w in "${resolutions[@]}"; do
        for size in "${sizes[@]}"; do
            sha256sum "$ROOT/data/${w}x${w}/circles_${size}.csv" | sed 's/^/# /'
        done
    done
} > "$RESULT"

echo "Risultati: $RESULT"
echo 'Compilazione dei due renderer...'
"$CXX" "${flags[@]}" "$SEQ_SRC" -o "$WORK/seq_renderer" "${pngFlags[@]}"
"$CXX" "${flags[@]}" -fopenmp "$PAR_SRC" -o "$WORK/par_renderer" "${pngFlags[@]}"
cd "$WORK"

# Verifica dei PNG sui nove dataset, separata dai benchmark.
# 128 se presente nella lista, altrimenti il primo tile configurato.
if [[ "$VALIDATE" == 1 ]]; then
    checkTile=${tileList[0]}
    for tile in "${tileList[@]}"; do
        if [[ "$tile" == 128 ]]; then checkTile=128; fi
    done
    checkThreads=${threadList[${#threadList[@]}-1]}
    echo '# Verifica di correttezza (confronto PNG byte per byte):' >> "$RESULT"
    for w in "${resolutions[@]}"; do
        for size in "${sizes[@]}"; do
            dataset="$ROOT/data/${w}x${w}/circles_${size}.csv"
            stem="${w}x${w}_circles_${size}"
            seqPNG="src/renderer/seq_results/${stem}.png"
            optPNG="src/renderer/tile_optimized_results/${stem}_tile${checkTile}.png"
            echo "Verifica: ${w}x${w}, $size (thread=$checkThreads, tile=$checkTile)"
            "$WORK/seq_renderer" "$dataset" "$w" >/dev/null
            OMP_NUM_THREADS="$checkThreads" "$WORK/par_renderer" "$dataset" "$w" "$checkTile" >/dev/null
            if ! cmp -s "$seqPNG" "$optPNG"; then
                echo "# ERRORE verifica PNG: $w $size" | tee -a "$RESULT"
                exit 1
            fi
            echo "# OK $w $size threads=$checkThreads tile=$checkTile" >> "$RESULT"
            rm -f -- "$seqPNG" "$optPNG"
        done
    done
else
    echo '# Verifica PNG disabilitata (VALIDATE=0).' >> "$RESULT"
fi

# Misurazioni grezze: una riga per esecuzione (tabulazioni).
echo '# BEGIN RAW' >> "$RESULT"
printf 'renderer\tresolution\tcircles\tthreads\ttile\trun\tpreprocessing_s\trasterization_s\ttotal_s\n' >> "$RESULT"

numDatasets=$(( ${#resolutions[@]} * ${#sizes[@]} ))
numConfigs=$(( numDatasets * (1 + ${#threadList[@]} * ${#tileList[@]}) ))
numRuns=$(( numConfigs * REPS ))
current=0

# Esegue una configurazione ed estrae esclusivamente i tempi interni del C++.
run_benchmark() {
    local method=$1 w=$2 size=$3 p=$4 tile=$5 run=$6
    local dataset="$ROOT/data/${w}x${w}/circles_${size}.csv"
    local output total pre raster
    current=$((current + 1))
    printf '[%d/%d] %s | %s | %s | thread=%s | tile=%s | run=%s ... ' \
        "$current" "$numRuns" "$method" "$w" "$size" "$p" "$tile" "$run"
    case "$method" in
        seq) output=$("$WORK/seq_renderer" "$dataset" "$w" "${seqArgs[@]}") ;;
        tile_opt) output=$(OMP_NUM_THREADS="$p" "$WORK/par_renderer" "$dataset" "$w" "$tile" "${parArgs[@]}") ;;
    esac
    total=$(awk '/^Tempo di rendering: / {print $4}' <<< "$output")
    pre=$(awk '/^Tempo di preprocessing: / {print $4}' <<< "$output")
    raster=$(awk '/^Tempo di rasterizzazione: / {print $4}' <<< "$output")
    if ! [[ "$total" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
        echo "Errore: tempo non rilevato: $output" >&2; exit 1
    fi
    if [[ "$method" == tile_opt ]]; then
        if ! [[ "$pre" =~ ^[0-9]+([.][0-9]+)?$ && "$raster" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
            echo "Errore: tempi parziali non rilevati: $output" >&2; exit 1
        fi
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$method" "$w" "$size" "$p" "$tile" "$run" "${pre:--}" "${raster:--}" "$total" >> "$RESULT"
    echo "$total s"
}

# Fase 1: baseline sequenziale, senza parametri OpenMP o tile.
echo "Benchmark: $numConfigs configurazioni, $numRuns esecuzioni (oltre alla verifica)."
echo '=== SEQUENZIALE ==='
for w in "${resolutions[@]}"; do
    for size in "${sizes[@]}"; do
        for ((run=1; run<=REPS; ++run)); do
            run_benchmark seq "$w" "$size" 1 - "$run"
        done
    done
done

# Fase 2: tile-based ottimizzato.
# Le ripetizioni sono distribuite in passate, non tutte consecutive.
echo '=== TILE-BASED OTTIMIZZATO ==='
for w in "${resolutions[@]}"; do
    for size in "${sizes[@]}"; do
        for ((run=1; run<=REPS; ++run)); do
            for tile in "${tileList[@]}"; do
                for p in "${threadList[@]}"; do
                    run_benchmark tile_opt "$w" "$size" "$p" "$tile" "$run"
                done
            done
        done
    done
done

# Riepilogo nello stesso .txt: mediane, min/max, speedup ed efficienza.
python3 - "$RESULT" "$REPS" "$numRuns" <<'PY'
import csv
import sys
from collections import defaultdict
from statistics import median

path, reps, expected = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(path) as f:
    for line in f:
        if line.strip() == '# BEGIN RAW':
            break
    rows = list(csv.DictReader(f, delimiter='\t'))

assert len(rows) == expected, 'Numero di esecuzioni inatteso'
groups = defaultdict(list)
for r in rows:
    key = (r['renderer'], int(r['resolution']), r['circles'], int(r['threads']), r['tile'])
    groups[key].append(r)
assert all(len(g) == reps for g in groups.values()), 'Ripetizioni incomplete'
med = {k: median(float(r['total_s']) for r in g) for k, g in groups.items()}

def fmt(value):
    return '-' if value is None else f'{value:.6f}'

def ratio(a, b):
    return None if a is None or b is None or b <= 0 else a / b

def phase(g, field):
    values = [float(r[field]) for r in g if r[field] != '-']
    return median(values) if values else None

order = {'seq': 0, 'tile_opt': 1}
size_order = {'10k': 0, '100k': 1, '1m': 2}
with open(path, 'a', newline='') as f:
    f.write('\n# END RAW\n# BEGIN SUMMARY\n')
    f.write('# speedup_seq = T_seq / T(P); speedup_rel = T(1) / T(P) per stesso renderer e tile.\n')
    f.write('# efficiency_rel = speedup_rel / P.\n')
    writer = csv.writer(f, delimiter='\t', lineterminator='\n')
    writer.writerow(['renderer','resolution','circles','threads','tile','reps','median_s','min_s','max_s',
                     'median_pre_s','median_raster_s','speedup_seq','efficiency_seq','speedup_rel','efficiency_rel'])
    for k in sorted(groups, key=lambda x: (order[x[0]], x[1], size_order.get(x[2], 99), x[2], x[3], int(x[4]) if x[4]!='-' else 0)):
        method, w, size, p, tile = k
        g = groups[k]
        times = [float(r['total_s']) for r in g]
        t = med[k]
        s = ratio(med.get(('seq',w,size,1,'-')), t)
        rel = ratio(med.get((method,w,size,1,tile)), t)
        writer.writerow([*k,len(g),fmt(t),fmt(min(times)),fmt(max(times)),fmt(phase(g,'preprocessing_s')),
                         fmt(phase(g,'rasterization_s')),fmt(s),fmt(s/p if s is not None else None),
                         fmt(rel),fmt(rel/p if rel is not None else None)])
    f.write('# END SUMMARY\n')
    f.write('# BEGIN BEST (migliore mediana per dataset e renderer parallelo)\n')
    writer.writerow(['renderer','resolution','circles','threads','tile','median_s','speedup_seq'])
    for method in ('tile_opt',):
        datasets = sorted({(k[1], k[2]) for k in med if k[0] == method}, key=lambda x: (x[0], size_order.get(x[1],99)))
        for w, size in datasets:
            k = min((k for k in med if k[:3] == (method,w,size)), key=med.get)
            writer.writerow([*k,fmt(med[k]),fmt(ratio(med.get(('seq',w,size,1,'-')),med[k]))])
    f.write('# END BEST\n')
PY

echo "# COMPLETATO: $(date -Is)" >> "$RESULT"
echo "Benchmark completato. Risultati: $RESULT"
