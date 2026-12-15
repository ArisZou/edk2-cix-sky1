#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
IMAGE="${EDK2CIX_IMAGE:-edk2-cix-build}"
TAG="$(sha256sum "$ROOT/docker/Dockerfile" | cut -c1-12)"

# 1. Regenerate Theme.h + FontAtlas.h from tools/ui/theme.yaml
python3 "$ROOT/tools/ui/build_theme.py"

# 2. Generate Build/ArmVirtUiTest.{dsc,fdf,FvMain.fdf.inc} without NetworkPkg
mkdir -p "$ROOT/Build"
python3 - "$ROOT" <<'PY'
import sys
from pathlib import Path
root = Path(sys.argv[1])

fvmain = (root / "edk2/ArmVirtPkg/ArmVirtQemuFvMain.fdf.inc").read_text()
fvmain = fvmain.replace("!include NetworkPkg/Network.fdf.inc", "# skipped Network.fdf.inc")
fvmain = fvmain.replace(
    "  INF MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n",
    "  INF MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf\n"
    "  INF MdeModulePkg/Bus/Usb/UsbMouseDxe/UsbMouseDxe.inf\n"
    "  INF MdeModulePkg/Bus/Usb/UsbMouseAbsolutePointerDxe/UsbMouseAbsolutePointerDxe.inf\n",
)
# Remove NvmExpressDxe.inf from FDF include file
fvmain = fvmain.replace("  INF MdeModulePkg/Bus/Pci/NvmExpressDxe/NvmExpressDxe.inf\n", "")
(root / "Build/ArmVirtUiTestFvMain.fdf.inc").write_text(fvmain)

fdf = (root / "edk2/ArmVirtPkg/ArmVirtQemu.fdf").read_text()
fdf = fdf.replace("!include VarStore.fdf.inc", "!include edk2/ArmVirtPkg/VarStore.fdf.inc")
fdf = fdf.replace("!include ArmVirtQemuFvMain.fdf.inc", "!include Build/ArmVirtUiTestFvMain.fdf.inc")
fdf = fdf.replace("!include ArmVirtRules.fdf.inc", "!include edk2/ArmVirtPkg/ArmVirtRules.fdf.inc")
(root / "Build/ArmVirtUiTest.fdf").write_text(fdf)

dsc = (root / "edk2/ArmVirtPkg/ArmVirtQemu.dsc").read_text()
dsc = dsc.replace("FLASH_DEFINITION               = ArmVirtPkg/ArmVirtQemu.fdf",
                  "FLASH_DEFINITION               = Build/ArmVirtUiTest.fdf")
dsc = dsc.replace("!include NetworkPkg/NetworkComponents.dsc.inc", "# skipped NetworkComponents.dsc.inc")
dsc = dsc.replace(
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
# Remove NvmExpressDxe.inf from DSC file
dsc = dsc.replace("  MdeModulePkg/Bus/Pci/NvmExpressDxe/NvmExpressDxe.inf\n", "")
(root / "Build/ArmVirtUiTest.dsc").write_text(dsc)
PY

# 3. Build ArmVirtQemu (AArch64) with edk2-project/DisplayEngineDxe override
docker run --rm \
  --user "$(id -u):$(id -g)" -e HOME=/tmp \
  -e WORKSPACE=/work \
  -e EDK_TOOLS_PATH=/work/edk2/BaseTools \
  -e PACKAGES_PATH=/work/edk2-project:/work/edk2 \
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
    --pcd gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution=1080

# 4. Prepare 64 MiB pflash images (code + persistent vars)
FD="$ROOT/Build/ArmVirtQemu-AARCH64/RELEASE_GCC5/FV/QEMU_EFI.fd"
CODE="/tmp/opi6-qemu-code.fd"
VARS="/tmp/opi6-qemu-vars.fd"

cp "$FD" "$CODE"
truncate -s 64M "$CODE"
if [[ ! -f "$VARS" ]]; then
  truncate -s 64M "$VARS"
fi

# Auto-exit UEFI Shell straight into Setup via a tiny virtual FAT drive
ESP="/tmp/opi6-qemu-esp"
mkdir -p "$ESP"
printf 'exit\r\n' > "$ESP/startup.nsh"

echo ">>> Launching QEMU (auto-entering UEFI Setup...) <<<"
exec qemu-system-aarch64 \
  -M virt -cpu cortex-a72 -smp 4 -m 1024 \
  -drive if=pflash,format=raw,readonly=on,file="$CODE" \
  -drive if=pflash,format=raw,file="$VARS" \
  -drive format=raw,file=fat:rw:"$ESP" \
  -device virtio-gpu-pci,xres=1920,yres=1080 \
  -device qemu-xhci \
  -device usb-kbd \
  -device usb-mouse \
  -device usb-tablet \
  -nic none \
  -serial stdio \
  -display gtk,zoom-to-fit=on
