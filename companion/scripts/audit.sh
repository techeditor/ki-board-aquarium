#!/usr/bin/env bash
# 用 cargo audit 检查 src-tauri/Cargo.lock 里的依赖有没有已知漏洞（RustSec 漏洞库）。
#
# 用法：scripts/audit.sh
#   有漏洞：列出来并以 1 退出（scripts/build-windows.sh 因此停下，不出安装包）。
#   拉不到漏洞库（开发机离线、网络不通）或没装 cargo-audit：只打印警告，以 0 退出，构建继续。
#   unmaintained / yanked 之类的警告不算失败（cargo audit 自己的规则）。
# 安装 cargo-audit：cargo install cargo-audit --locked
set -uo pipefail
case "${1:-}" in -h | -help | --help | '-?')
    sed -n '2,8p' "$0"
    exit 0
    ;;
esac
here="$(cd "$(dirname "$0")/.." && pwd)"
if ! cargo audit --version > /dev/null 2>&1; then
    echo "警告：没装 cargo-audit，跳过依赖漏洞检查（cargo install cargo-audit --locked）" >&2
    exit 0
fi
log="$(mktemp)"
cargo audit --file "$here/src-tauri/Cargo.lock" > "$log" 2>&1
rc=$?
if [ "$rc" = 0 ]; then
    tail -n 1 "$log"
    echo "cargo audit：0 个漏洞"
    rm -f "$log"
    exit 0
fi
if grep -q "vulnerabilit.* found" "$log"; then
    cat "$log"
    echo "错误：cargo audit 发现依赖漏洞，先 cargo update -p <crate> 升到有补丁的版本" >&2
    rm -f "$log"
    exit 1
fi
tail -n 5 "$log" >&2
echo "警告：cargo audit 没能完成（多半是拉不到漏洞库，开发机离线？），这次没有检查依赖漏洞" >&2
rm -f "$log"
exit 0
