#!/usr/bin/env bash
# Eseguire dalla directory contenente amca e data/original4096.png.
set -euo pipefail
seed=${1:-42}
budget=${AMCA_CPU_BUDGET:-12}
[[ $budget =~ ^[0-9]+$ && $budget -ge 3 ]] || { echo 'Servono almeno 3 thread.' >&2; exit 1; }
[[ -x ./amca && -f data/original4096.png ]] || { echo 'Mancano ./amca o data/original4096.png.' >&2; exit 1; }
mkdir -p logs
exec 9>logs/generate.lock
flock -n 9 || { echo 'Generazione gia in corso.' >&2; exit 1; }
active_dir=$(mktemp -d "$PWD/logs/active.XXXXXX")
export AMCA_ACTIVE_DIR=$active_dir AMCA_CPU_BUDGET=$budget
export OMP_NUM_THREADS=$budget OMP_THREAD_LIMIT=$budget OMP_DYNAMIC=FALSE OMP_PROC_BIND=FALSE OMP_WAIT_POLICY=PASSIVE
widths=(1024 2048 4096)
declare -A pids status
validate() {
    local w=$1 d="data/${1}x${1}"
    [[ -f $d/circles_10k.csv && -f $d/circles_100k.csv && -f $d/circles_1m.csv ]] || return 1
    [[ $(wc -l < "$d/circles_10k.csv") -eq 10001 && $(wc -l < "$d/circles_100k.csv") -eq 100001 && $(wc -l < "$d/circles_1m.csv") -eq 1000001 ]] || return 1
    cmp -s "$d/circles_10k.csv" <(head -n 10001 "$d/circles_1m.csv") && cmp -s "$d/circles_100k.csv" <(head -n 100001 "$d/circles_1m.csv")
}
cleanup() {
    local w
    for w in "${widths[@]}"; do
        if [[ ${status[$w]:-} == running ]]; then kill "${pids[$w]}" 2>/dev/null || true; fi
    done
    for w in "${widths[@]}"; do
        if [[ ${status[$w]:-} == running ]]; then wait "${pids[$w]}" 2>/dev/null || true; fi
    done
    rm -rf -- "$active_dir"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
# Creare tutti i marker prima di avviare i processi.
for w in "${widths[@]}"; do
    if validate "$w" && [[ ! -f .amca-$w.checkpoint ]]; then
        status[$w]=done
    else
        status[$w]=pending
        touch "$active_dir/$w.active"
    fi
done
for w in "${widths[@]}"; do
    if [[ ${status[$w]} == pending ]]; then
        ./amca data/original4096.png "$w" 1000000 "$seed" >"logs/$w.log" 2>&1 &
        pids[$w]=$!
        status[$w]=running
    fi
done
while :; do
    running=0
    for w in "${widths[@]}"; do
        if [[ ${status[$w]} == running ]]; then
            if kill -0 "${pids[$w]}" 2>/dev/null; then
                running=$((running+1))
            else
                if wait "${pids[$w]}" && validate "$w"; then status[$w]=done; else status[$w]=failed; fi
                rm -f "$active_dir/$w.active"
            fi
        fi
    done
    if [[ -t 1 ]]; then printf '\033[2J\033[H'; fi
    printf 'AMCA | %s vCPU disponibili | seed=%s\n\n' "$budget" "$seed"
    for w in "${widths[@]}"; do
        case ${status[$w]} in
            running)
                line=$(tail -c 4096 "logs/$w.log" | tr '\r' '\n' | grep -F "$w""x$w [" | tail -n 1 || true)
                printf '%s\n' "${line:-${w}x${w}: inizializzazione...}" ;;
            done) printf '%sx%s [##############################] 1000000/1000000 100%% | verificato\n' "$w" "$w" ;;
            failed) printf '%sx%s: ERRORE: vedere logs/%s.log\n' "$w" "$w" "$w" ;;
        esac
    done
    ((running > 0)) || break
    sleep 2
done
for w in "${widths[@]}"; do
    [[ ${status[$w]} == done ]] || { echo 'Generazione incompleta; consultare i log e i checkpoint.' >&2; exit 1; }
done
printf '\nCompletato: 9 CSV verificati (conteggi e prefissi).\n'
