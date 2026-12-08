#!/usr/bin/env bash
# Build the Ki-board Aquarium (赛博鱼缸) firmware against a TuyaOpen checkout.
#
#   TUYAOPEN_ROOT=<path to TuyaOpen> scripts/build_firmware.sh [--no-clean]
#
# The TuyaOpen tree is only read, but its platform/T5AI/t5_os/build directory is
# shared by every build that uses the same checkout. So the whole run is wrapped
# in the build lock of that checkout (flock) and the shared build directory is
# emptied first, because a previous build with another profile leaves a stale
# SDK configuration there. Use --no-clean only when you know it is not needed.
#
# A stale firmware/aquarium/.build makes tos.py run "make distclean" on the shared
# t5_os/build, so this script removes it before and after the build.
#
# Output: build/firmware/<name>_QIO_<version>.bin (+ the other files tos.py produced),
#         build/release/firmware/ki_board_aquarium_QIO_<version>.bin + SHA256SUMS,
#         build/hash-before.txt and build/hash-after.txt (hash of the shared t5_os/build).
set -euo pipefail

usage() {
    cat <<'EOF'
用途：在 Linux 上构建赛博鱼缸固件，输出 build/firmware/<名字>_QIO_<版本>.bin，并复制到 build/release/firmware/。

用法：TUYAOPEN_ROOT=<TuyaOpen 检出目录> scripts/build_firmware.sh [--no-clean]

参数：
  --no-clean            不清空共享的 platform/T5AI/t5_os/build（确定不需要时才用）
  -h, -help, --help, -? 显示本用法后退出

环境变量：
  TUYAOPEN_ROOT         TuyaOpen 检出目录（必填；只读，不修改）
  AQUARIUM_BUILD_LOCK   构建锁文件路径（可选）

示例：
  TUYAOPEN_ROOT=<TuyaOpen 路径> scripts/build_firmware.sh
  TUYAOPEN_ROOT=<TuyaOpen 路径> scripts/build_firmware.sh --no-clean

注意事项：
  - 整个构建在该 TuyaOpen 检出的构建锁（默认 platform/T5AI/.aquarium-build.lock，用 AQUARIUM_BUILD_LOCK 改路径；没有 flock 命令时不加锁）里运行。
  - 构建前按 firmware/aquarium/VERSION 改写两个 config 里的 CONFIG_PROJECT_VERSION。
  - 构建前后各对共享的 t5_os/build 做一次哈希，写入 build/hash-before.txt、build/hash-after.txt。
  - 构建后检查镜像小于 0x4EA000 字节（再往后是主题槽和用户数据区），并打印镜像大小。
EOF
}

case "${1:-}" in
    -h|-help|--help|-\?) usage; exit 0 ;;
esac
if [[ -z "${TUYAOPEN_ROOT:-}" ]]; then
    echo "错误：缺少环境变量 TUYAOPEN_ROOT（TuyaOpen 检出目录）。加 -help 查看用法：scripts/build_firmware.sh -help" >&2
    exit 1
fi
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
lock="${AQUARIUM_BUILD_LOCK:-${TUYAOPEN_ROOT}/platform/T5AI/.aquarium-build.lock}"

if [[ -z "${AQUARIUM_BUILD_LOCKED:-}" ]] && command -v flock >/dev/null 2>&1; then
    exec flock -w 1740 "${lock}" env AQUARIUM_BUILD_LOCKED=1 bash "${BASH_SOURCE[0]}" "$@"
fi

clean=1
if [[ "${1:-}" == "--no-clean" ]]; then
    clean=0
fi

shared="${TUYAOPEN_ROOT}/platform/T5AI/t5_os/build"
hash_dir() {
    if [[ -d "$1" ]]; then
        (cd "$1" && find . -type f -print0 | sort -z | xargs -0 -r sha256sum; find . | sort | wc -l)
    else
        echo "(directory missing)"
    fi
}
mkdir -p "${repo_root}/build"
hash_dir "${shared}" > "${repo_root}/build/hash-before.txt"
echo "shared build dir hash before: $(sha256sum < "${repo_root}/build/hash-before.txt" | cut -c1-16)"

# export.sh takes the SDK root from the current directory when that is an SDK
# checkout, so source it from a directory that is not one.
cd "${repo_root}"
unset OPEN_SDK_ROOT OPEN_SDK_PYTHON OPEN_SDK_PIP OPEN_SDK_UV
# shellcheck disable=SC1091
source "${TUYAOPEN_ROOT}/export.sh"
if [[ "${OPEN_SDK_ROOT}" != "${TUYAOPEN_ROOT}" ]]; then
    echo "OPEN_SDK_ROOT is ${OPEN_SDK_ROOT}, expected ${TUYAOPEN_ROOT}" >&2
    exit 1
fi

app_dir="${repo_root}/firmware/aquarium"
python3 - "${app_dir}/.build" <<'PY'
import os
import shutil
import sys

if os.path.isdir(sys.argv[1]):
    shutil.rmtree(sys.argv[1], ignore_errors=True)
PY

if ((clean)); then
    python3 - "${shared}" <<'PY'
import os
import shutil
import sys

root = sys.argv[1]
if os.path.isdir(root):
    for name in os.listdir(root):
        shutil.rmtree(os.path.join(root, name), ignore_errors=True)
PY
fi

cd "${app_dir}"
# VERSION is the single source; keep CONFIG_PROJECT_VERSION in both configs in step with it.
ver="$(tr -d '[:space:]' < VERSION)"
sed -i "s/^CONFIG_PROJECT_VERSION=.*/CONFIG_PROJECT_VERSION=\"${ver}\"/" app_default.config config/TUYA_T5AI_CORE.config
cmp app_default.config config/TUYA_T5AI_CORE.config
tos.py config choice -c TUYA_T5AI_CORE.config
tos.py build

artifact="$(find "${app_dir}/dist" -type f -name '*_QIO_*.bin' -print | sort | tail -1)"
if [[ -z "${artifact}" ]]; then
    echo "QIO artifact not found" >&2
    exit 1
fi
size="$(stat -c %s "${artifact}")"
printf 'image size: %d bytes (0x%X), limit 0x4EA000 = %d (the theme slots start there)\n' "${size}" "${size}" $((0x4EA000))
if ((size >= 0x4EA000)); then
    echo "image does not fit before the theme slots (0x4EA000)" >&2
    exit 1
fi

out="${repo_root}/build/firmware"
mkdir -p "${out}"
cp -r "$(dirname "${artifact}")"/. "${out}/"
echo "built: ${out}/$(basename "${artifact}")"

# Release image: build/release/firmware/ki_board_aquarium_QIO_<version>.bin + SHA256SUMS (one line per image).
dist="${repo_root}/build/release/firmware"
mkdir -p "${dist}"
name="ki_board_aquarium_QIO_${ver}.bin"
cp "${artifact}" "${dist}/${name}"
(cd "${dist}" && sha256sum ./*_QIO_*.bin | sed 's#\./##' > SHA256SUMS)
echo "release image: ${dist}/${name}"

# Leave nothing in the app directory that could trigger a distclean of the shared build directory next time.
python3 - "${app_dir}/.build" <<'PY'
import os
import shutil
import sys

if os.path.isdir(sys.argv[1]):
    shutil.rmtree(sys.argv[1], ignore_errors=True)
PY
hash_dir "${shared}" > "${repo_root}/build/hash-after.txt"
echo "shared build dir hash after: $(sha256sum < "${repo_root}/build/hash-after.txt" | cut -c1-16)"
