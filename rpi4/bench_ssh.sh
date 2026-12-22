#!/bin/bash
# No Pi, por SSH: roda o jogo sem tocar na TV (MH4U_OFFSCREEN) com o EmulationStation so pausado (SIGSTOP), retomado sempre.
#   bench_ssh.sh TAG SEGUNDOS [opcoes do runner...]     ambiente: MH4U_SCALE, MH4U_DUMP, MH4U_OFFSCREEN, BENCH_HOME, MH4U_*
# Usa uma pasta de dados propria (data_bench): nunca o save do jogador.
BASE="${MH4U_BASE:-/mnt/ssd/RetroPie/ports/mh4u_recomp}"
TAG="$1"; SECS="$2"; shift 2
OUT="$BASE/logs/bench"; HOME_DIR="${BENCH_HOME:-$BASE/data_bench}"; mkdir -p "$OUT" "$HOME_DIR"
GOV=/sys/devices/system/cpu/cpufreq/policy0/scaling_governor; OLD=$(cat $GOV)
ES=$(pgrep -x emulationstatio)
trap 'echo "$OLD" | sudo -n tee $GOV >/dev/null; [ -n "$ES" ] && kill -CONT $ES' EXIT
echo performance | sudo -n tee $GOV >/dev/null
[ -n "$ES" ] && kill -STOP $ES
( cd "$BASE" && MH4U_OFFSCREEN="${MH4U_OFFSCREEN:-1280x720}" SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy MH4U_STATS=1 \
    timeout -s TERM -k 5 "$SECS" ./bin/mh4u-rpi4 "game_files/Monster Hunter 4 Ultimate (USA).3ds" \
    "game_files/MH4U update v1.3.0 (USA).cia" bin/mh4u_code_native.so "$HOME_DIR" --scale "${MH4U_SCALE:-2}" "$@" \
    > "$OUT/$TAG.log" 2>&1 ) & P=$!
sleep $(( SECS > 8 ? SECS - 4 : 1 ))
echo "carga: $(vcgencmd measure_temp) $(vcgencmd get_throttled) arm=$(vcgencmd measure_clock arm | cut -d= -f2) v3d=$(vcgencmd measure_clock v3d | cut -d= -f2)"
top -b -n1 -H -p "$(pgrep -x mh4u-rpi4 | head -1)" 2>/dev/null | sed -n '7,16p'
wait $P; echo "rc=$?"
grep -E '^\[stats\]' "$OUT/$TAG.log" | tail -4
