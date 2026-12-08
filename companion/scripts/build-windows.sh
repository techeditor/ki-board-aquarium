#!/usr/bin/env bash
# 在 Linux 开发机上交叉编译 Windows x64（x86_64-pc-windows-msvc）的 Tauri 应用：独立 exe + NSIS 安装包。
# 路线和键盘 Companion 的 ci/build-linux-xwin.sh 一样：xwin（微软 CRT 和 Windows SDK）+ LLVM（clang-cl、lld-link、llvm-rc）。
# 微软 CRT / SDK 受微软许可约束（https://go.microsoft.com/fwlink/?LinkId=2086102），只用于本地构建，产物里不含它们的文件；
# 运行 xwin 带 --accept-license，即表示接受该许可。
# 全部装在用户目录（不用 sudo），缓存在 $AQ_BUILD_CACHE（默认 ~/.cache/aquarium-companion-build），第二次构建直接复用。
#
# 用法：scripts/build-windows.sh [--exe-only] [--out <目录>]
#   --exe-only   只出 exe，不出 NSIS 安装包（不需要 makensis）
#   --out <目录> 交付物目录（默认仓库的 build/release/companion/）：aquarium-companion_<版本>_x64.exe、_x64-setup.exe 和 SHA256SUMS
# 前提：rustup（会自动装 x86_64-pc-windows-msvc target）、node/npm、curl、tar、python3。
# 产物：build/release/companion/aquarium-companion_<版本>_x64.exe（原件在 src-tauri/target/x86_64-pc-windows-msvc/release/）
#       build/release/companion/aquarium-companion_<版本>_x64-setup.exe（原件在 .../release/bundle/nsis/）
set -euo pipefail
case "${1:-}" in -h | -help | --help | '-?')
    sed -n '2,13p' "$0"
    exit 0
    ;;
esac
exe_only=0
out=""
while [ $# -gt 0 ]; do
    case "$1" in
        --exe-only) exe_only=1 ;;
        --out) out="$2"; shift ;;
        *) echo "不认识的参数 $1（-h 看用法）" >&2; exit 2 ;;
    esac
    shift
done

here="$(cd "$(dirname "$0")/.." && pwd)"
cache="${AQ_BUILD_CACHE:-$HOME/.cache/aquarium-companion-build}"
target=x86_64-pc-windows-msvc
splat="$cache/xwin-splat"
mkdir -p "$cache/dl" "$cache/shim-bin"

# 下载到文件，核对 SHA-256 之后才解包。
fetch_verified() {
    local url="$1" sha="$2" f="$3"
    [ -f "$f" ] || curl -fsSL -o "$f" "$url"
    echo "$sha  $f" | sha256sum -c - > /dev/null || { echo "SHA-256 不符：$url（应为 $sha）" >&2; rm -f "$f"; return 1; }
}

stage() { echo "=== [$1] $(date -Is)"; }

stage rust-target
rustup target add "$target"

stage llvm
if [ ! -x "$cache/llvm/bin/clang-cl" ]; then
    # LLVM 23.1.7 官方发布包（约 2 GB）；SHA-256 取自 GitHub 发布页的 digest。只解出需要的 bin 和 lib/clang。
    fetch_verified "https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.7/LLVM-23.1.7-Linux-X64.tar.xz" \
        18d3b71c62d87d2593e10fb8043b2c7484f3467fd2628c0055ff4629bfe48d78 "$cache/dl/LLVM.tar.xz"
    mkdir -p "$cache/llvm"
    tar -xJf "$cache/dl/LLVM.tar.xz" -C "$cache/llvm" --strip-components=1 --wildcards '*/bin/*' '*/lib/clang/*'
fi

stage xwin
if [ ! -f "$splat/DONE" ]; then
    # xwin 0.10.0，SHA-256 和键盘 CI 里固定的一样。
    fetch_verified "https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/xwin-0.10.0-x86_64-unknown-linux-musl.tar.gz" \
        d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88 "$cache/dl/xwin.tar.gz"
    mkdir -p "$cache/xwin-bin"
    tar -xzf "$cache/dl/xwin.tar.gz" -C "$cache/xwin-bin" --strip-components=1
    rm -rf "$splat" "$cache/xwin-dl"
    "$cache/xwin-bin/xwin" --accept-license --arch x86_64 --cache-dir "$cache/xwin-dl" splat --output "$splat"
    rm -rf "$cache/xwin-dl"
    touch "$splat/DONE"
fi

if [ "$exe_only" = 0 ] && ! command -v makensis > /dev/null 2>&1; then
    stage nsis
    # makensis 来自 conda-forge 的 nsis 包（micromamba 装在缓存里，conda 自己核对包的校验和）。micromamba 本身是
    # micro.mamba.pm 的最新版，没有固定哈希。已装有 makensis 时跳过。
    if [ ! -x "$cache/mamba/envs/nsisenv/bin/makensis" ]; then
        [ -x "$cache/mm/bin/micromamba" ] || {
            curl -fsSL -o "$cache/dl/mm.tar.bz2" https://micro.mamba.pm/api/micromamba/linux-64/latest
            mkdir -p "$cache/mm"
            tar -xjf "$cache/dl/mm.tar.bz2" -C "$cache/mm"
        }
        MAMBA_ROOT_PREFIX="$cache/mamba" "$cache/mm/bin/micromamba" create -y -n nsisenv -c conda-forge nsis=3.13
    fi
    export PATH="$cache/mamba/envs/nsisenv/bin:$PATH"
fi

# tauri CLI 在 Linux 主机上会为托盘应用探测 libappindicator（只为 Linux 打包用），交叉编译 Windows 也会触发并 panic。
# 这个垫片只回答那一个探测，其余查询都失败，效果和没装 pkg-config 一样。
cat > "$cache/shim-bin/pkg-config" << 'EOF'
#!/bin/sh
case "$*" in
  *ayatana-appindicator3-0.1*) echo "-L/nonexistent"; exit 0 ;;
esac
exit 1
EOF
chmod +x "$cache/shim-bin/pkg-config"

# 和键盘 CI 的 setup_direct_env 一样：clang-cl 编 C 代码，lld-link 链接，SDK 路径指向 xwin 的输出。
export PATH="$cache/shim-bin:$cache/llvm/bin:$PATH"
inc="/imsvc$splat/crt/include /imsvc$splat/sdk/include/ucrt /imsvc$splat/sdk/include/um /imsvc$splat/sdk/include/shared"
export CC_x86_64_pc_windows_msvc=clang-cl CXX_x86_64_pc_windows_msvc=clang-cl AR_x86_64_pc_windows_msvc=llvm-lib
export CFLAGS_x86_64_pc_windows_msvc="--target=x86_64-pc-windows-msvc -Wno-unused-command-line-argument -fuse-ld=lld-link $inc"
export CXXFLAGS_x86_64_pc_windows_msvc="$CFLAGS_x86_64_pc_windows_msvc"
export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=lld-link
# /IGNORE:4099：微软的静态库带的 pdb 路径不存在，只是警告，不影响产物。
export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS="-Clink-arg=/IGNORE:4099 -Lnative=$splat/crt/lib/x86_64 -Lnative=$splat/sdk/lib/um/x86_64 -Lnative=$splat/sdk/lib/ucrt/x86_64"

stage audit
# 依赖有已知漏洞就不出安装包；离线或没装 cargo-audit 只警告（见 scripts/audit.sh）
"$here/scripts/audit.sh"

stage build
cd "$here"
npm ci --no-audit --no-fund
if [ "$exe_only" = 1 ]; then
    npx tauri build --target "$target" --no-bundle
else
    npx tauri build --target "$target"
fi

rel="$here/src-tauri/target/$target/release"
exe="$rel/aquarium-companion.exe"
echo "$exe"
# 交付物按版本命名放进 build/release/companion/（和 scripts/build_firmware.sh 写 build/release/firmware/ 一样），旧版本不覆盖；
# SHA256SUMS 每次按目录里全部 exe 重写。
[ -n "$out" ] || out="$here/../build/release/companion"
mkdir -p "$out"
ver="$(node -p "require('./package.json').version")"
cp "$exe" "$out/aquarium-companion_${ver}_x64.exe"
# 安装包文件名里没有空格：aquarium-companion_<版本>_x64-setup.exe
[ "$exe_only" = 1 ] || cp "$rel"/bundle/nsis/*-setup.exe "$out/aquarium-companion_${ver}_x64-setup.exe"
(cd "$out" && sha256sum -- *.exe > SHA256SUMS && cat SHA256SUMS)
