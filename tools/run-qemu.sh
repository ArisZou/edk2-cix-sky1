#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${EDK2CIX_IMAGE:-edk2-cix-build}"
TAG="$(sha256sum "$ROOT/docker/Dockerfile" | cut -c1-12)"

for arg in "$@"; do
  case "$arg" in
    --no-record)  ;;
    --reset-vars) rm -f /tmp/opi6-qemu-vars.fd /tmp/opi6-qemu-esp/.seeded ;;
    --help|-h)
      echo "Usage: $0 [--no-record] [--reset-vars]"
      echo "  --no-record   Accepted for compatibility (QEMU is always launched directly)"
      echo "  --reset-vars  Recreate persistent QEMU variables and boot entries"
      exit 0
      ;;
    *) echo "Unknown option: $arg" >&2; exit 1 ;;
  esac
done

# 1. Regenerate Theme.h + FontAtlas.h from tools/theme.yaml
python3 "$ROOT/tools/build_theme.py"

# 2. Generate Build/ArmVirtUiTest.{dsc,fdf,FvMain.fdf.inc} without NetworkPkg
#    (recreated unconditionally so a wiped Build/ directory works cleanly)
mkdir -p "$ROOT/Build"
for src in \
  edk2/ArmVirtPkg/ArmVirtQemuFvMain.fdf.inc \
  edk2/ArmVirtPkg/ArmVirtQemu.fdf \
  edk2/ArmVirtPkg/ArmVirtQemu.dsc \
  edk2/ArmVirtPkg/VarStore.fdf.inc \
  edk2/ArmVirtPkg/ArmVirtRules.fdf.inc
do
  [[ -f "$ROOT/$src" ]] || { echo "Error: missing required source $src" >&2; exit 1; }
done
python3 - "$ROOT" <<'PY'
import sys
from pathlib import Path
root = Path(sys.argv[1])
build = root / "Build"
build.mkdir(parents=True, exist_ok=True)

def write_if_changed(path, text):
    if path.is_file() and path.read_text() == text:
        return
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text)
    tmp.replace(path)

def replace_once(text, old, new):
    if old not in text:
        raise SystemExit(f"generator: expected text not found:\n{old}")
    return text.replace(old, new, 1)

fvmain = (root / "edk2/ArmVirtPkg/ArmVirtQemuFvMain.fdf.inc").read_text()
fvmain = fvmain.replace("!include NetworkPkg/Network.fdf.inc", "# skipped Network.fdf.inc")
fvmain = fvmain.replace(
    "  INF MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n",
    "  INF MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n"
    "  INF MdeModulePkg/Bus/Usb/UsbMouseDxe/UsbMouseDxe.inf\n"
    "  INF MdeModulePkg/Bus/Usb/UsbMouseAbsolutePointerDxe/UsbMouseAbsolutePointerDxe.inf\n",
)
fvmain = fvmain.replace("  INF MdeModulePkg/Bus/Pci/NvmExpressDxe/NvmExpressDxe.inf\n", "")
# QEMU-only Sky1 mock (protocols, setup variables, in-memory PMCF flash)
fvmain = replace_once(
    fvmain,
    "  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf\n",
    "  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf\n"
    "  INF tools/MockSky1/MockSky1Dxe.inf\n",
)
# Real SetupManagerDxe from edk2-project (resolved through PACKAGES_PATH)
fvmain = replace_once(
    fvmain,
    "  INF MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf\n",
    "  INF MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf\n"
    "  INF Platform/CIX/Sky1/Drivers/SetupManagerDxe/SetupManagerDxe.inf\n",
)
# Factory PMCF for "Reset PMCF", as in OPI6Plus.fdf
fvmain = replace_once(
    fvmain,
    "  INF tools/MockSky1/MockSky1Dxe.inf\n",
    "  INF tools/MockSky1/MockSky1Dxe.inf\n"
    "  FILE FREEFORM = 64be59e4-9126-4dfe-a98c-e2be4439bae1 {\n"
    "    SECTION RAW = vendor/orangepi/opi6plus/csu_pm_config.bin\n"
    "  }\n",
)
write_if_changed(build / "ArmVirtUiTestFvMain.fdf.inc", fvmain)

fdf = (root / "edk2/ArmVirtPkg/ArmVirtQemu.fdf").read_text()
fdf = fdf.replace("!include VarStore.fdf.inc", "!include edk2/ArmVirtPkg/VarStore.fdf.inc")
fdf = fdf.replace("!include ArmVirtQemuFvMain.fdf.inc", "!include Build/ArmVirtUiTestFvMain.fdf.inc")
fdf = fdf.replace("!include ArmVirtRules.fdf.inc", "!include edk2/ArmVirtPkg/ArmVirtRules.fdf.inc")
write_if_changed(build / "ArmVirtUiTest.fdf", fdf)

dsc = (root / "edk2/ArmVirtPkg/ArmVirtQemu.dsc").read_text()
dsc = dsc.replace("FLASH_DEFINITION               = ArmVirtPkg/ArmVirtQemu.fdf",
                  "FLASH_DEFINITION               = Build/ArmVirtUiTest.fdf")
dsc = dsc.replace("!include NetworkPkg/NetworkComponents.dsc.inc", "# skipped NetworkComponents.dsc.inc")
dsc = dsc.replace(
    "  DEFINE SECURE_BOOT_ENABLE      = FALSE",
    "  DEFINE SECURE_BOOT_ENABLE      = TRUE",
)
dsc = replace_once(
    dsc,
    "  MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n",
    "  MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n"
    "  MdeModulePkg/Bus/Usb/UsbMouseDxe/UsbMouseDxe.inf\n"
    "  MdeModulePkg/Bus/Usb/UsbMouseAbsolutePointerDxe/UsbMouseAbsolutePointerDxe.inf\n",
)
dsc = dsc.replace(
    "  NetworkPkg/UefiPxeBcDxe/UefiPxeBcDxe.inf {\n"
    "    <LibraryClasses>\n"
    "      NULL|OvmfPkg/Library/PxeBcPcdProducerLib/PxeBcPcdProducerLib.inf\n"
    "  }",
    "# skipped UefiPxeBcDxe",
)
dsc = dsc.replace("  MdeModulePkg/Bus/Pci/NvmExpressDxe/NvmExpressDxe.inf\n", "")
# SetupManagerDxe reads these as FixedPcdGet8(), so move them out of the
# ArmVirtQemu dynamic PCD section into PcdsFixedAtBuild below.
dsc = replace_once(
    dsc,
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv4PXESupport|0x01\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv6PXESupport|0x01\n",
    "  # PcdIPv4PXESupport/PcdIPv6PXESupport moved to PcdsFixedAtBuild.common\n",
)
# QEMU-only mock libraries for CIX SetupManagerDxe
dsc = replace_once(
    dsc,
    "[LibraryClasses.common]\n",
    "[LibraryClasses.common]\n"
    "  CsuPmIpcLib|tools/MockSky1/MockCsuPmIpcLib.inf\n"
    "  CpuInfoLib|tools/MockSky1/MockCpuInfoLib.inf\n",
)
# Real SetupManagerDxe + QEMU-only Sky1 mock
dsc = replace_once(
    dsc,
    "  MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf\n",
    "  MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf\n"
    "  Platform/CIX/Sky1/Drivers/SetupManagerDxe/SetupManagerDxe.inf\n"
    "  tools/MockSky1/MockSky1Dxe.inf\n",
)
# Match OPI6Plus BuildOptions (x4 RP0 slot labels/options in PcieConfig.hfr)
dsc = replace_once(
    dsc,
    "[BuildOptions]\n",
    "[BuildOptions]\n"
    "  GCC:*_*_*_VFRPP_FLAGS           = -DPCIE_RP0_X4_SLOT\n",
)
# SetupManagerDxe PCD defaults matching the OPI6Plus board
dsc = replace_once(
    dsc,
    "[PcdsFixedAtBuild.common]\n",
    "[PcdsFixedAtBuild.common]\n"
    "  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L\"OPI6Plus-QEMU\"\n"
    "  gCixTokenSpaceGuid.PcdSystemTableSelect|0x00\n"
    "  gCixTokenSpaceGuid.PcdSocWatchdogTimer|0x01\n"
    "  gCixTokenSpaceGuid.PcdI2cCtrlEn|0xF7\n"
    "  gCixTokenSpaceGuid.PcdI2c0En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c0BusFreq|400000\n"
    "  gCixTokenSpaceGuid.PcdI2c1En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c1BusFreq|100000\n"
    "  gCixTokenSpaceGuid.PcdI2c2En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c2BusFreq|100000\n"
    "  gCixTokenSpaceGuid.PcdI2c3En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c3BusFreq|400000\n"
    "  gCixTokenSpaceGuid.PcdI2c4En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c4BusFreq|100000\n"
    "  gCixTokenSpaceGuid.PcdI2c5En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c5BusFreq|100000\n"
    "  gCixTokenSpaceGuid.PcdI2c6En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c6BusFreq|50000\n"
    "  gCixTokenSpaceGuid.PcdI2c7En|TRUE\n"
    "  gCixTokenSpaceGuid.PcdI2c7BusFreq|100000\n"
    "  gCixTokenSpaceGuid.PcdUsb2Control0Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsb2Control1Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsb2Control2Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsb2Control3Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsb3Control0Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsb3Control0DataRole|FALSE\n"
    "  gCixTokenSpaceGuid.PcdUsb3Control1Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsbCDrdControl0Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsbCDrdControl0DataRole|FALSE\n"
    "  gCixTokenSpaceGuid.PcdUsbCControl0Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsbCControl1Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdUsbCControl2Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort0Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort1Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort2Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort3Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort4Enable|TRUE\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort0MaxSpeed|0x03\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort1MaxSpeed|0x03\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort2MaxSpeed|0x03\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort3MaxSpeed|0x03\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort4MaxSpeed|0x03\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort0LaneNum|0x02\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort1LaneNum|0x02\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort2LaneNum|0x00\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort3LaneNum|0x00\n"
    "  gCixTokenSpaceGuid.PcdPcieRootPort4LaneNum|0x00\n"
    "  gCixTokenSpaceGuid.PcdGmac0Enable|FALSE\n"
    "  gCixTokenSpaceGuid.PcdGmac1Enable|FALSE\n"
    "  gCixTokenSpaceGuid.PcdIspCamera0Power|0x00\n"
    "  gCixTokenSpaceGuid.PcdIspCamera1Power|0x00\n"
    "  gCixTokenSpaceGuid.PcdIspCamera2Power|0x00\n"
    "  gCixTokenSpaceGuid.PcdIspCamera3Power|0x00\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdNetworkStackSupport|FALSE\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv4PXESupport|0x01\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv6PXESupport|0x01\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv4HttpSupport|TRUE\n"
    "  gEfiNetworkPkgTokenSpaceGuid.PcdIPv6HttpSupport|TRUE\n",
)
write_if_changed(build / "ArmVirtUiTest.dsc", dsc)
PY

# 3. Build ArmVirtQemu (AArch64) with edk2-project/DisplayEngineDxe override
docker run --rm \
  --user "$(id -u):$(id -g)" -e HOME=/tmp \
  -e WORKSPACE=/work \
  -e EDK_TOOLS_PATH=/work/edk2/BaseTools \
  -e PACKAGES_PATH=/work/edk2-project:/work/edk2:/work/edk2-platforms \
  -e CONF_PATH=/work/Conf \
  -e PATH=/work/edk2/BaseTools/BinWrappers/PosixLike:/work/edk2/BaseTools/Source/C/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  -v "$ROOT:/work" -w /work \
  "$IMAGE:$TAG" \
  /work/edk2/BaseTools/BinWrappers/PosixLike/build \
    -a AARCH64 -t GCC5 -b RELEASE -n "$(nproc)" \
    -p Build/ArmVirtUiTest.dsc \
    --pcd gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution=1920 \
    --pcd gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution=1080 \
    --pcd gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution=1920 \
    --pcd gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution=1080 \
    --pcd gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultPlatformLangCodes="en-US;fr-FR;de-DE;es-ES;it-IT;pt-PT"

# 4. Prepare 64 MiB pflash images (code + persistent vars)
FD="$ROOT/Build/ArmVirtQemu-AARCH64/RELEASE_GCC5/FV/QEMU_EFI.fd"
CODE="/tmp/opi6-qemu-code.fd"
VARS="/tmp/opi6-qemu-vars.fd"

cp "$FD" "$CODE"
truncate -s 64M "$CODE"
if [[ ! -f "$VARS" ]]; then
  truncate -s 64M "$VARS"
fi

# Auto-exit UEFI Shell straight into Setup (and seed fake OS boot entries once per fresh VARS)
ESP="/tmp/opi6-qemu-esp"
mkdir -p "$ESP/EFI/systemd" "$ESP/EFI/ubuntu" "$ESP/EFI/cachyos" "$ESP/EFI/debian" "$ESP/EFI/Microsoft/Boot" "$ESP/EFI/fedora"
DUMMY_EFI=""
if [[ -d "$ROOT/Build/ArmVirtQemu-AARCH64" ]]; then
  DUMMY_EFI="$(find "$ROOT/Build/ArmVirtQemu-AARCH64" -name "Shell.efi" 2>/dev/null | head -n 1 || true)"
fi
if [[ -n "$DUMMY_EFI" && -f "$DUMMY_EFI" ]]; then
  cp -f "$DUMMY_EFI" "$ESP/EFI/systemd/systemd-bootaa64.efi"
  cp -f "$DUMMY_EFI" "$ESP/EFI/ubuntu/grubaa64.efi"
  cp -f "$DUMMY_EFI" "$ESP/EFI/cachyos/grubaa64.efi"
  cp -f "$DUMMY_EFI" "$ESP/EFI/debian/grubaa64.efi"
  cp -f "$DUMMY_EFI" "$ESP/EFI/Microsoft/Boot/bootmgfw.efi"
  cp -f "$DUMMY_EFI" "$ESP/EFI/fedora/shimaa64.efi"
fi
cat <<'NSH' | sed 's/$/\r/' > "$ESP/startup.nsh"
@echo -off
if not exist fs0:\.seeded then
  echo seeded > fs0:\.seeded
  bcfg boot add 0 fs0:\EFI\systemd\systemd-bootaa64.efi "Linux Boot Manager (NVMe SSD)"
  bcfg boot add 1 fs0:\EFI\ubuntu\grubaa64.efi "Ubuntu 26.04.1 LTS (Home Assistant)"
  bcfg boot add 2 fs0:\EFI\cachyos\grubaa64.efi "CachyOS Linux"
  bcfg boot add 3 fs0:\EFI\debian\grubaa64.efi "Debian GNU/Linux"
  bcfg boot add 4 fs0:\EFI\Microsoft\Boot\bootmgfw.efi "Windows Boot Manager"
  bcfg boot add 5 fs0:\EFI\fedora\shimaa64.efi "Fedora Workstation 43"
endif
exit
NSH

display_available() {
  if [[ -n "${DISPLAY:-}" ]]; then
    if [[ "$DISPLAY" =~ ^:([0-9]+)(\.[0-9]+)?$ ]]; then
      [[ -S "/tmp/.X11-unix/X${BASH_REMATCH[1]}" ]] && return 0
    else
      return 0
    fi
    return 1
  fi
  if [[ -n "${WAYLAND_DISPLAY:-}" ]]; then
    local wl_dir="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
    [[ -S "$wl_dir/$WAYLAND_DISPLAY" ]] && return 0
  fi
  return 1
}

if [[ -z "${QEMU_DISPLAY:-}" ]]; then
  if display_available; then
    QEMU_DISPLAY="gtk,zoom-to-fit=on"
    # When an explicit X display is used (for example Xvfb on :99), make GTK
    # connect to it instead of silently preferring an inherited Wayland session.
    if [[ -n "${DISPLAY:-}" ]]; then
      export GDK_BACKEND=x11
    fi
  else
    QEMU_DISPLAY="none"
    echo ">>> No usable display (${DISPLAY:-unset}); running QEMU headless (-display none) <<<" >&2
  fi
fi

QEMU_ARGS=(
  -M virt -cpu cortex-a72 -smp 4 -m 1024
  -drive "if=pflash,format=raw,readonly=on,file=$CODE"
  -drive "if=pflash,format=raw,file=$VARS"
  -drive "format=raw,file=fat:rw:$ESP"
  -device virtio-gpu-pci,xres=1920,yres=1080
  -device qemu-xhci
  -device usb-kbd
  -device usb-mouse
  -device usb-tablet
  -nic none
  -serial stdio
  -display "$QEMU_DISPLAY"
)

echo ">>> Launching QEMU (auto-entering UEFI Setup...) <<<"
exec qemu-system-aarch64 "${QEMU_ARGS[@]}"
