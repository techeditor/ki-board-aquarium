#!/usr/bin/env bash
# Host tests of the pure parts (detector, tank simulation, renderer). Needs only gcc.
#   firmware/tests/run.sh [--ppm <dir>]
set -euo pipefail

usage() {
    cat <<'EOF'
用途：在开发机上编译并运行固件里不依赖 SDK 的部分的测试（声音检测、鱼缸模拟、渲染、菜单、界面、时钟、存档升级、彩蛋、多组 Wi-Fi 存储、气泡声合成与检测屏蔽、屏幕上电顺序）。

用法：firmware/tests/run.sh [--ppm <目录>]

参数：
  --ppm <目录>          另外把各画面（白天、夜晚、开机、K6 信息页、配置菜单、口哨投食、Kiro 彩蛋等）写成 PPM 文件（用于看画面）
  -h, -help, --help, -? 显示本用法后退出
EOF
}

case "${1:-}" in
    -h|-help|--help|-\?) usage; exit 0 ;;
esac
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fw="${here}/../aquarium"
bin="$(mktemp -d)/test_host"
gcc -std=c11 -O1 -Wall -Wextra -Werror -DAQ_HOST -I"${fw}/include" \
    "${here}/test_host.c" "${fw}/src/aq_detect.c" "${fw}/src/aq_world.c" "${fw}/src/aq_render.c" "${fw}/src/aq_theme.c" "${fw}/src/aq_theme_builtin.c" "${fw}/src/aq_themeflash.c" "${fw}/src/aq_theme_xfer.c" "${fw}/src/aq_save.c" \
    "${fw}/src/aq_menu.c" "${fw}/src/aq_ui.c" "${fw}/src/aq_font12.c" "${fw}/src/aq_text.c" "${fw}/src/aq_clock.c" "${fw}/src/aq_kiro.c" \
    "${fw}/src/aq_crew.c" "${fw}/src/aq_crew_fx.c" "${fw}/src/aq_kiro_assets.c" "${fw}/src/aq_ble_cfg.c" "${fw}/src/aq_wifi_store.c" "${fw}/src/aq_wifi_cmd.c" "${fw}/src/aq_linebuf.c" "${fw}/src/aq_bubble_snd.c" -lm -o "${bin}"
"${bin}" "$@"
# 板上合成的气泡声和 Python 参考逐样本对比（固定种子，没有 python3 时跳过）
# 0.4.8: the panel start-up order of spec_lcd.c against a fake display stack (fake_sdk/)
gcc -std=c11 -O1 -Wall -Wextra -Werror -I"${here}/fake_sdk" -I"${fw}/include" "${here}/test_lcd.c" "${fw}/src/spec_lcd.c" -o "${bin}_lcd"
"${bin}_lcd" | tail -1

if command -v python3 >/dev/null 2>&1; then
    tmp="$(dirname "${bin}")"
    for seed in 1 2 3 4 5; do
        "${bin}" --bubble-wav "${seed}" 0.8 "${tmp}/b${seed}.wav" "${tmp}/b${seed}.plan"
        python3 "${here}/bubble_ref.py" "${tmp}/b${seed}.wav" "${tmp}/b${seed}.plan" | tail -1 | grep -qx PASS || {
            echo "bubble_ref.py seed ${seed} FAILED"
            python3 "${here}/bubble_ref.py" "${tmp}/b${seed}.wav" "${tmp}/b${seed}.plan"
            exit 1
        }
    done
    echo "bubble sound matches the Python reference (seeds 1-5)"
fi
