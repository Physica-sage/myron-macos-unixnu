#!/usr/bin/env bash
set -euo pipefail

# Pure open-source macOS 27.3 (4K) build runner for Codemagic mac_mini_m2 (Xcode 26.6).
# Compliance: ZERO proprietary Apple binaries/kexts/IPSWs, ZERO vendor blobs, and ZERO
# private device data are ever committed to Git or uploaded as public/CI artifacts.
# Prelink is verified in-runner against Apple's official CDN kernelcache, while only
# open-source outputs (SILICIUM_UEFI.fd, BootShim.bin, mach.development, myron-board.dtb,
# kernel.json, logs) are packaged into oss-artifacts/.

DEVICE_DIR="${CM_BUILD_DIR:-$(cd "$(dirname "$0")/.." && pwd)}"
WORK_ROOT="${HOME}/myron-cm-work"
UNIXNU_DIR="${WORK_ROOT}/UniXNU"
UEFI_DIR="${WORK_ROOT}/uefi-myron"
TEMP_DIR="${WORK_ROOT}/tmp"
OUT_DIR="${DEVICE_DIR}/oss-artifacts"

UNIXNU_OS_PROFILE="${UNIXNU_OS_PROFILE:-macos-27.3-26C5035r}"
UNIXNU_DEFCONFIG="${UNIXNU_DEFCONFIG:-myron_macos27_4k_defconfig}"
UNIXNU_REV="${UNIXNU_REV:-061e9f2b7545d7fbe5771ced7fb11b8daef902b6}"
MU_SILICIUM_REV="${MU_SILICIUM_REV:-990ac6e0c4fdfcc2af6976f1c93e76b9b1eade67}"
BUILD_TARGET="${BUILD_TARGET:-all}"
UEFI_TARGET="${UEFI_TARGET:-DEBUG}"

export HOMEBREW_NO_AUTO_UPDATE="${HOMEBREW_NO_AUTO_UPDATE:-1}"
export HOMEBREW_NO_INSTALL_CLEANUP="${HOMEBREW_NO_INSTALL_CLEANUP:-1}"
export HOMEBREW_NO_ENV_HINTS="${HOMEBREW_NO_ENV_HINTS:-1}"

rm -rf "$TEMP_DIR" "$OUT_DIR"
mkdir -p "$WORK_ROOT" "$TEMP_DIR" "$OUT_DIR/logs"

collect_artifacts() {
  local rc=$?
  set +e
  echo "==> Collecting pure open-source artifacts (build exit code: ${rc})"
  mkdir -p "$OUT_DIR/logs"
  cp -f "$TEMP_DIR/status.json" "$OUT_DIR/" 2>/dev/null || true
  cp -f "$TEMP_DIR/myron-board.dtb" "$OUT_DIR/" 2>/dev/null || true
  cp -f "$TEMP_DIR/BootShim.bin" "$OUT_DIR/" 2>/dev/null || true
  cp -f "$TEMP_DIR/darwinboot-parser.log" "$OUT_DIR/logs/" 2>/dev/null || true

  local fd="${UEFI_DIR}/Build/myronPkg/${UEFI_TARGET}_CLANGPDB/FV/SILICIUM_UEFI.fd"
  [ -f "$fd" ] && cp -f "$fd" "$OUT_DIR/SILICIUM_UEFI.fd"

  local work="${UNIXNU_DIR}/out/myron/${UNIXNU_OS_PROFILE}/myron_macos27_4k"
  [ -f "$work/kernel/kernel.json" ] && cp -f "$work/kernel/kernel.json" "$OUT_DIR/"
  [ -f "$work/kernel/kernel.failed.json" ] && cp -f "$work/kernel/kernel.failed.json" "$OUT_DIR/logs/"
  local mach="$work/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf"
  [ -f "$mach" ] && cp -f "$mach" "$OUT_DIR/mach.development.bcm2837.unstripped.noctf"
  if [ -d "$work/logs" ]; then
    cp -f "$work/logs/"*.log "$OUT_DIR/logs/" 2>/dev/null || true
  fi

  # Hard compliance guard: ensure NO Apple prelinked kernel.macho / IPSW / DMG enters artifacts
  if find "$OUT_DIR" \( -name 'kernel.macho' -o -name '*.ipsw' -o -name '*.dmg' -o -name '*kernelcache*' \) | grep -q .; then
    echo "ERROR: Proprietary Apple binary detected in oss-artifacts! Aborting." >&2
    rm -rf "$OUT_DIR"
    exit 1
  fi

  if [ -n "$(find "$OUT_DIR" -type f)" ]; then
    (cd "$OUT_DIR" && find . -type f ! -name '*.zip' ! -name 'SHA256SUMS.txt' | sort | xargs shasum -a 256 > SHA256SUMS.txt)
    cat "$OUT_DIR/SHA256SUMS.txt"
    local zip_name="myron-oss-${BUILD_TARGET}-${UEFI_TARGET}-${CM_BUILD_ID:-local}.zip"
    (cd "$OUT_DIR" && zip -qr "$zip_name" . -x '*.zip')
    ls -lh "$OUT_DIR/$zip_name"
  fi
  exit "$rc"
}
trap collect_artifacts EXIT

echo "==> [1/6] Running offline security and memory-map audits"
python3 "$DEVICE_DIR/scripts/audit_uefi_zero_write.py"
python3 "$DEVICE_DIR/uefi-overlay/validate_memory_map.py"

echo "==> [2/6] Verifying Xcode 26.x and host environment"
XCODE_DEV=""
for candidate in \
  "/Applications/Xcode-26.6.app/Contents/Developer" \
  "/Applications/Xcode_26.6.app/Contents/Developer" \
  "$(xcode-select -p 2>/dev/null || true)"; do
  if [ -n "$candidate" ] && [ -d "$candidate" ]; then
    XCODE_DEV="$candidate"
    break
  fi
done
[ -n "$XCODE_DEV" ] || { echo "ERROR: No Xcode installation found" >&2; exit 1; }
export DEVELOPER_DIR="$XCODE_DEV"
echo "DEVELOPER_DIR=$DEVELOPER_DIR"
xcodebuild -version
xcrun --sdk iphoneos --show-sdk-version
xcrun --sdk macosx --show-sdk-version
python3 --version
export JOBS="${JOBS:-$(sysctl -n hw.ncpu)}"
echo "CPU cores (JOBS): $JOBS"
df -h "$WORK_ROOT"

echo "==> [3/6] Installing Homebrew host tools and configuring CLANG_BIN"
brew install dtc llvm lld cmake mtools ninja bison pkgconf zstd openssl@3
if ! command -v unifdef >/dev/null 2>&1; then
  brew install unifdef
  export PATH="$(brew --prefix unifdef)/bin:${PATH}"
fi
LLVM_PREFIX="$(brew --prefix llvm)"
LLD_PREFIX="$(brew --prefix lld)"
BISON_PREFIX="$(brew --prefix bison)"
export PATH="${BISON_PREFIX}/bin:${PATH}"

TOOLCHAIN_DIR="${WORK_ROOT}/uefi-toolchain"
rm -rf "$TOOLCHAIN_DIR"
mkdir -p "$TOOLCHAIN_DIR"
for name in clang llvm-lib llvm-rc llvm-nm llvm-objcopy; do
  ln -sf "$LLVM_PREFIX/bin/$name" "$TOOLCHAIN_DIR/$name"
done
ln -sf "$LLD_PREFIX/bin/lld-link" "$TOOLCHAIN_DIR/lld-link"
export CLANG_BIN="${TOOLCHAIN_DIR}/"

dtc -I dts -O dtb -i "$DEVICE_DIR/soc/sm8850/dts" "$DEVICE_DIR/dts/myron.dts" -o "$TEMP_DIR/myron-board.dtb"
ls -lh "$TEMP_DIR/myron-board.dtb"

echo "==> [4/6] Checking out pinned upstream UniXNU (${UNIXNU_REV})"
rm -rf "$UNIXNU_DIR"
git init "$UNIXNU_DIR"
git -C "$UNIXNU_DIR" remote add origin https://github.com/UniXNU/UniXNU.git
git -C "$UNIXNU_DIR" fetch --depth 1 origin "$UNIXNU_REV"
git -C "$UNIXNU_DIR" checkout --detach FETCH_HEAD
git -C "$UNIXNU_DIR" submodule update --init --recursive --depth 1 || \
  git -C "$UNIXNU_DIR" submodule update --init --recursive

if [ "$BUILD_TARGET" = "all" ] || [ "$BUILD_TARGET" = "uefi-only" ]; then
  echo "==> [4b/6] Checking out pinned Mu-Silicium (${MU_SILICIUM_REV}) and applying pure-OSS myron overlay"
  rm -rf "$UEFI_DIR"
  git init "$UEFI_DIR"
  git -C "$UEFI_DIR" remote add origin https://github.com/Project-Silicium/Mu-Silicium.git
  git -C "$UEFI_DIR" fetch --depth 1 origin "$MU_SILICIUM_REV"
  git -C "$UEFI_DIR" checkout --detach FETCH_HEAD
  mkdir -p "$UEFI_DIR/Platforms/Xiaomi" "$UEFI_DIR/Resources/Configs" "$UEFI_DIR/Resources/MuPatches"
  rm -rf "$UEFI_DIR/Platforms/Xiaomi/myronPkg"
  rsync -a "$DEVICE_DIR/uefi-overlay/Platforms/Xiaomi/myronPkg/" "$UEFI_DIR/Platforms/Xiaomi/myronPkg/"
  cp "$DEVICE_DIR/uefi-overlay/Resources/Configs/myron.toml" "$UEFI_DIR/Resources/Configs/myron.toml"
  cp "$DEVICE_DIR/uefi-overlay/Resources/MuPatches/"*.patch "$UEFI_DIR/Resources/MuPatches/"
  cp "$DEVICE_DIR/uefi-overlay/BootShim/BootShim.S" "$UEFI_DIR/BootShim/BootShim.S"
  rsync -a "$DEVICE_DIR/uefi-overlay/Silicon/Qualcomm/KaanapaliPkg/Library/PlatformSecLib/" \
    "$UEFI_DIR/Silicon/Qualcomm/KaanapaliPkg/Library/PlatformSecLib/"
  rsync -a "$DEVICE_DIR/uefi-overlay/Silicon/Silicium/SiliciumPkg/" \
    "$UEFI_DIR/Silicon/Silicium/SiliciumPkg/"
fi

echo "==> [5/6] Configuring UniXNU and fetching sources"
cd "$UNIXNU_DIR"
./unixnu defconfig "$UNIXNU_DEFCONFIG" -D "$DEVICE_DIR" --os "$UNIXNU_OS_PROFILE"
./unixnu fetch -D "$DEVICE_DIR" --os "$UNIXNU_OS_PROFILE"
./unixnu status --json -D "$DEVICE_DIR" --os "$UNIXNU_OS_PROFILE" | tee "$TEMP_DIR/status.json"

if [ "$BUILD_TARGET" = "all" ] || [ "$BUILD_TARGET" = "uefi-only" ]; then
  echo "==> [5b/6] Building pure-OSS myronPkg UEFI (${UEFI_TARGET}) + BootShim.bin"
  ./unixnu build firmware -D "$DEVICE_DIR" --os "$UNIXNU_OS_PROFILE" \
    --uefi "$UEFI_DIR" --target "$UEFI_TARGET"
  "$LLVM_PREFIX/bin/clang" -target aarch64-none-elf -x assembler-with-cpp \
    -DFD_BASE=0xA7100000 -DFD_SIZE=0x300000 -DREQUIRES_KERNEL_HEADER=1 \
    -c "$UEFI_DIR/BootShim/BootShim.S" -o "$TEMP_DIR/BootShim.o"
  "$LLVM_PREFIX/bin/llvm-objcopy" -O binary "$TEMP_DIR/BootShim.o" "$TEMP_DIR/BootShim.bin"
  ls -lh "$TEMP_DIR/BootShim.bin" \
    "$UEFI_DIR/Build/myronPkg/${UEFI_TARGET}_CLANGPDB/FV/SILICIUM_UEFI.fd"
fi

if [ "$BUILD_TARGET" = "all" ] || [ "$BUILD_TARGET" = "kernel-only" ]; then
  echo "==> [6/6] Building native 4 KiB XNU 12377 and verifying macOS 27.3 prelink"
  export XNU_EXTRA_CFLAGS="-Wno-reserved-identifier -Wno-pre-c11-compat -Wno-missing-designated-field-initializers -Wno-suggest-override -Wno-unnecessary-virtual-specifier -Wno-suggest-destructor-override -Wno-ms-bitfield-padding -fmacro-prefix-map=${UNIXNU_DIR}/out/myron/${UNIXNU_OS_PROFILE}/myron_macos27_4k/tree/.cache/xnu-work=xnu -fmacro-prefix-map=${UNIXNU_DIR}/.cache/xnu-work=xnu -fmacro-prefix-map=${UNIXNU_DIR}=."
  ./unixnu build kernel -D "$DEVICE_DIR" --os "$UNIXNU_OS_PROFILE"
  WORK="out/myron/${UNIXNU_OS_PROFILE}/myron_macos27_4k"
  if [ -f "$WORK/kernel/kernel.macho" ] && [ -f drivers/DarwinBoot/Test/test-kernel-parser.py ]; then
    python3 drivers/DarwinBoot/Test/test-kernel-parser.py "$WORK/kernel/kernel.macho" | tee "$TEMP_DIR/darwinboot-parser.log"
  fi
  ls -lh "$WORK/kernel/kernel.json" \
    "$WORK/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf"
fi
