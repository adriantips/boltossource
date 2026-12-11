#!/usr/bin/env bash
# U-Boot + TF-A for the Orange Pi 4 Pro (Allwinner A733).
# Mainline U-Boot 2026.07 doesn't know the A733 yet, so this applies the
# patches from Armbian's Orange Pi 4 Pro port (armbian/build#10712), pinned.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W="$ROOT/build/mini-fw"
O="$W/opi4pro"
mkdir -p "$W/src" "$O"
cd "$W"

UBOOT=u-boot-2026.07
GCC=arm-gnu-toolchain-14.3.rel1-darwin-arm64-aarch64-none-elf
GCC_SHA=8636ad0e42acab8227974c8180916b114040f5c77f8b7f5480fe58af4911d484
PR_REPO=deece/armbian-mellowflyc5-build
PR_SHA=3db140c9fa4b6292723f19ab053095516ae0ae41
TFA_REPO=jernejsk/arm-trusted-firmware
TFA_SHA=5bc9605cbfc175276920c3204658c025da3ae279

UB_PATCHES=(
    0001-mmc-increase-stabilization-delay-from-1ms-to-20ms.patch
    0002-board-sunxi-Enable-CLDO3-for-MMC-power-on-A523.patch
    0003-dt-bindings-clock-Add-Allwinner-A733-CCU-and-PRCM-CC.patch
    0004-sunxi-Add-Allwinner-A733-SoC-support.patch
    0005-pinctrl-sunxi-Add-Allwinner-A733-and-R-PIO-pin-contr.patch
    0006-clk-sunxi-Add-Allwinner-A733-CCU-and-R-CCU-clock-dri.patch
    0007-mmc-sunxi-Support-Allwinner-A733-MMC-clock-divider-a.patch
    0008-net-dwc_eth_qos-Add-Allwinner-A733-sun60iw2-GMAC-glu.patch
    0009-arm64-dts-allwinner-Add-Allwinner-A733-and-Orange-Pi.patch
    0010-configs-sunxi-Add-defconfig-for-Orange-Pi-4-Pro.patch
    0011-net-dwc_eth_qos_sunxi-Fix-MDIO-clock-frequency-and-k.patch
    0012-sunxi-a733-Add-PCIe-DW-and-NVMe-support-alongside-US.patch
    0013-clk-sunxi-a733-Fix-CCU-base-address-to-0x02002000-an.patch
    0014-power-pmic-axp-Add-support-for-AXP8191-PMIC-and-regu.patch
    0015-adc-sun20i-Add-Allwinner-12-bit-GPADC-driver.patch
    0016-thermal-sun8i-Add-Allwinner-THS-thermal-sensor-drive.patch
    0017-button-sunxi-Add-Allwinner-LRADC-key-ladder-button-d.patch
    0018-spi-spi-sunxi-Add-Allwinner-A733-SPI-controller-supp.patch
    0019-rng-sun8i_ce-Add-Allwinner-Crypto-Engine-CE-TRNG-dri.patch
    0020-pwm-sun50i-Add-Allwinner-modern-enhanced-PWM-control.patch
    0021-board-sunxi-orangepi_4_pro-Enable-Tier-1-and-2-perip.patch
    0022-drivers-pci-sunxi-Fix-A733-PCIe-Gen3-link-training-a.patch
    0023-video-drm-Add-Allwinner-A733-HDMI-and-display-engine.patch
    0024-video-drm-Enable-A733-HDMI-scanout-and-simplefb-Linu.patch
    0025-video-drm-Fix-Allwinner-A733-DE3.5-clock-matrix-PLL-.patch
    0026-sunxi-a733-fix-CPU-hotplug-configuration-for-FEL-boo.patch
    0027-sunxi-a733-Configure-CONFIG_SUNXI_BL31_BASE-to-0x480.patch
    0028-sunxi-dram-Build-clean-C-PMU-firmware-from-source-an.patch
    0029-board-sunxi-Drop-redundant-Secure-EL3-SPC-and-CCU-SM.patch
)
TFA_PATCHES=(
    0001-fix-allwinner-a733-disable-SCPI-in-favor-of-native-P.patch
    0002-feat-allwinner-a733-relocate-BL31-to-DRAM.patch
    0003-feat-allwinner-a733-enlarge-per-core-stack-to-4KB.patch
    0004-feat-allwinner-a733-enable-Cortex-A76-errata-workaro.patch
    0005-feat-allwinner-a733-un-gate-SPC-interconnect-DMA-and.patch
    0006-fix-allwinner-ncat2-re-apply-security-configuration-.patch
)

fetch() {  # url file
    [ -s "$2" ] && return 0
    curl -fsSL --retry 3 -o "$2.tmp" "$1" && mv "$2.tmp" "$2"
}

[ -f src/$UBOOT.tar.bz2 ] || curl -fsSL -o src/$UBOOT.tar.bz2 https://ftp.denx.de/pub/u-boot/$UBOOT.tar.bz2
if [ ! -d tc/$GCC ]; then
    [ -f src/gnu-aarch64.tar.xz ] || curl -fsSL -o src/gnu-aarch64.tar.xz \
        https://developer.arm.com/-/media/Files/downloads/gnu/14.3.rel1/binrel/$GCC.tar.xz
    echo "$GCC_SHA  src/gnu-aarch64.tar.xz" | shasum -a 256 -c -
    mkdir -p tc && tar -xf src/gnu-aarch64.tar.xz -C tc
fi
P="src/opi4pro-$PR_SHA"
mkdir -p "$P/u-boot" "$P/atf"
for f in "${UB_PATCHES[@]}"; do
    fetch "https://raw.githubusercontent.com/$PR_REPO/$PR_SHA/patch/u-boot/v2026.07-sun60iw2/$f" "$P/u-boot/$f"
done
for f in "${TFA_PATCHES[@]}"; do
    fetch "https://raw.githubusercontent.com/$PR_REPO/$PR_SHA/patch/atf/atf-sun60iw2/$f" "$P/atf/$f"
done
fetch "https://codeload.github.com/$TFA_REPO/tar.gz/$TFA_SHA" "src/tfa-a733-$TFA_SHA.tar.gz"

# Fresh trees every time: the patches don't apply twice.
rm -rf "$O/u-boot" "$O/tfa" "$O/ub"
mkdir -p "$O/u-boot" "$O/tfa"
tar -xjf src/$UBOOT.tar.bz2 -C "$O/u-boot" --strip-components=1
tar -xzf "src/tfa-a733-$TFA_SHA.tar.gz" -C "$O/tfa" --strip-components=1

echo "[1/3] patching"
# Their own git dirs, or git apply would treat paths as BoltOS's and skip them all.
git -C "$O/u-boot" init -q && git -C "$O/tfa" init -q
for f in "${UB_PATCHES[@]}"; do
    git -C "$O/u-boot" apply --whitespace=nowarn "$W/$P/u-boot/$f" || { echo "ERROR: $f didn't apply"; exit 1; }
done
for f in "${TFA_PATCHES[@]}"; do
    git -C "$O/tfa" apply --whitespace=nowarn "$W/$P/atf/$f" || { echo "ERROR: TF-A $f didn't apply"; exit 1; }
done
# Ours: the screen's own mode, and a pixel clock that matches it.
git -C "$O/u-boot" apply --whitespace=nowarn "$ROOT/mini/firmware/uboot-opi4pro-hdmi.patch" \
    || { echo "ERROR: uboot-opi4pro-hdmi.patch didn't apply"; exit 1; }
# BL31 to the bottom of DRAM (see uboot-opi4pro.config).
perl -pi -e 's/^#define SUNXI_BL31_DRAM_BASE.*/#define SUNXI_BL31_DRAM_BASE\t\t0x40000000/' \
    "$O/tfa/plat/allwinner/sun60i_a733/include/sunxi_mmap.h"
perl -pi -e 's/tf-a\@48000000/tf-a\@40000000/' "$O/tfa/plat/allwinner/common/sunxi_prepare_dtb.c"
perl -pi -e 's/default 0x48000000 if MACH_SUN60I_A733/default 0x40000000 if MACH_SUN60I_A733/' \
    "$O/u-boot/arch/arm/mach-sunxi/Kconfig"
grep -q 'SUNXI_BL31_DRAM_BASE[[:space:]]*0x40000000' "$O/tfa/plat/allwinner/sun60i_a733/include/sunxi_mmap.h" \
    || { echo "ERROR: couldn't move BL31"; exit 1; }

export PATH="$W/tc/$GCC/bin:$ROOT/build/.tools/env/bin:$PATH"
export CROSS_COMPILE=aarch64-none-elf-

echo "[2/3] TF-A BL31 for sun60i_a733"
gmake -C "$O/tfa" -j8 PLAT=sun60i_a733 DEBUG=0 bl31 > "$O/tfa-build.log" 2>&1 \
    || { tail -30 "$O/tfa-build.log"; exit 1; }
BL31="$O/tfa/build/sun60i_a733/release/bl31.bin"

echo "[3/3] U-Boot for orangepi_4_pro"
perl -pi -e 's/PyInt_AsLong/PyLong_AsLong/g; s/PyString_FromString/PyUnicode_FromString/g' \
    "$O/u-boot/scripts/dtc/pylibfdt/libfdt.i_shipped"
gmake -C "$O/u-boot" O="$O/ub" orangepi_4_pro_defconfig > "$O/ub-config.log" 2>&1
cat "$ROOT/mini/firmware/uboot-opi4pro.config" >> "$O/ub/.config"
gmake -C "$O/u-boot" O="$O/ub" olddefconfig >> "$O/ub-config.log" 2>&1
gmake -C "$O/u-boot" O="$O/ub" -j8 CONFIG_SHELL="$ROOT/build/.tools/env/bin/bash" \
    HOSTCFLAGS=-fcommon HOSTLDFLAGS="-undefined dynamic_lookup" BINMAN_ALLOW_MISSING=1 \
    BL31="$BL31" SCP=/dev/null < /dev/null > "$O/ub-build.log" 2>&1 \
    || { tail -40 "$O/ub-build.log"; exit 1; }
grep -q '^CONFIG_SUNXI_BL31_BASE=0x40000000' "$O/ub/.config" || { echo "ERROR: BL31 base didn't stick"; exit 1; }

cp "$O/ub/u-boot-sunxi-with-spl.bin" "$ROOT/mini/firmware/u-boot-opi4pro-with-spl.bin"
echo "OK -> mini/firmware/u-boot-opi4pro-with-spl.bin ($(wc -c < "$ROOT/mini/firmware/u-boot-opi4pro-with-spl.bin" | tr -d ' ') bytes)"
