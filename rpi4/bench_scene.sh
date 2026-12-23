#!/bin/bash
# No Pi, por SSH: repete um roteiro (scenes/*.input) desde data_seed e mede a cena em que ele termina (sem novos botoes).
#   bench_scene.sh TAG ROTEIRO [MEDIR_EM_s]     ambiente: MH4U_LAYOUT, MH4U_SCALE, MH4U_DUMP, MH4N_GPU_COUNTERS, MH4U_*
# ROTEIRO: caminho absoluto. MEDIR_EM_s: quando comeca a janela de 30 s (padrao: fim do roteiro + 20 s).
BASE="${MH4U_BASE:-/mnt/ssd/RetroPie/ports/mh4u_recomp}"
TAG="$1"; INPUT="$2"
LAST=$(grep -v '^#' "$INPUT" | tail -1 | cut -d: -f1)
AT="${3:-$(( LAST / 1000 + 20 ))}"
H="$BASE/data_scene"; OUT="$BASE/logs/bench"
rm -rf "$H"; cp -a "$BASE/data_seed" "$H"
[ -d "$BASE/data_play/user/cache" ] && cp -a "$BASE/data_play/user/cache/." "$H/user/cache/"
export MH4U_DUMP="${MH4U_DUMP:-450}" MH4N_GPU_COUNTERS="${MH4N_GPU_COUNTERS:-150}"
BENCH_HOME="$H" bash "$BASE/bench_ssh.sh" "$TAG" $(( AT + 45 )) --input-source script --input-file "$INPUT" \
    --swkbd-text Bench > "$OUT/$TAG.run" 2>&1 & B=$!
sleep "$AT"
{
    N0=$(grep -c '^\[stats\]' "$OUT/$TAG.log")
    top -H -b -n2 -d 30 -p "$(pgrep -x mh4u-rpi4 | head -1)" | awk '/^top/{n++} n==2' | sed -n '7,14p'
    echo "--- stats na janela"; grep '^\[stats\]' "$OUT/$TAG.log" | tail -n +$(( N0 + 1 ))
    echo "--- contadores"; grep 'vblank ' "$OUT/$TAG.log" | tail -n 4
    vcgencmd measure_temp; vcgencmd get_throttled
    echo "arm=$(vcgencmd measure_clock arm | cut -d= -f2) v3d=$(vcgencmd measure_clock v3d | cut -d= -f2)"
} > "$OUT/$TAG.scene"
wait $B
