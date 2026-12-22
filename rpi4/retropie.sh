#!/bin/bash
# Monster Hunter 4 Ultimate (3DS, USA 1.3.0) - recompilacao estatica nativa para Linux ARM64 (Raspberry Pi 4)
# KMSDRM + Vulkan (V3DV). Copiar para roms/ports/ com o nome do jogo.
# Uma tela so, como num desktop. Sair: Select + Start por 1 s (ou Esc).
# Tela de toque (criacao de personagem, teclado, mapa da cidade): R3 mostra/esconde; analogico direito move, ZR toca.
# Ajustes: data/user/mh4u.ini; MH4U_SCALE (resolucao interna, 1 = 400x240), MH4U_LAYOUT, MH4U_STATS=1 (FPS no log).
BASE="${MH4U_BASE:-/mnt/ssd/RetroPie/ports/mh4u_recomp}"
mkdir -p "$BASE/logs" "$BASE/data"

# Governor performance durante o jogo; restaurado ao sair
OLD_GOV=""
if [[ -r /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor ]]; then
    OLD_GOV="$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor)"
    set_gov() {
        for cpu in /sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_governor; do
            echo "$1" | sudo -n tee "$cpu" >/dev/null 2>&1 || true
        done
    }
    trap 'set_gov "$OLD_GOV"' EXIT
    set_gov performance
fi

unset DISPLAY WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER="${SDL_VIDEO_DRIVER:-kmsdrm}"
"$BASE/bin/mh4u-rpi4" \
    "$BASE/game_files/Monster Hunter 4 Ultimate (USA).3ds" \
    "$BASE/game_files/MH4U update v1.3.0 (USA).cia" \
    "$BASE/bin/mh4u_code_native.so" "$BASE/data" \
    --scale "${MH4U_SCALE:-2}" "$@" > "$BASE/logs/last_run.log" 2>&1
RC=$?
echo "[launcher] exit code=$RC" >> "$BASE/logs/last_run.log"
[[ -t 1 ]] && clear
exit 0
