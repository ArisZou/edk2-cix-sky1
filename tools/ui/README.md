# Modular UEFI Setup GUI & Dev Loop (`tools/ui`)

This directory provides a desktop iteration workflow for the zero-patch `DisplayEngineDxe` replacement in `edk2-project/MdeModulePkg/Universal/DisplayEngineDxe/`.

![1080p Adwaita UEFI Setup GUI](../../assets/setup-gui-1080p.png)

## Files

* `theme.yaml` — declarative screen resolution, font path/size, Adwaita color palette, and layout geometry.
* `build_theme.py` — compiles `theme.yaml` and a system TTF font into `Theme.h` and pre-baked anti-aliased `FontAtlas.h` (with automatic fallback to `DejaVuSans` / `LiberationSans` / `NotoSans` if `AdwaitaSans-Regular.ttf` is not installed).
* `preview.py` — renders a `<0.2s` 1920x1080 PIL mock preview to `/tmp/uefi-preview.png` without compiling C code.
* `run-qemu.sh` — runs `build_theme.py`, compiles an AArch64 `ArmVirtQemu` test image inside the `edk2-cix-build` container (~3-4s incremental), and launches `qemu-system-aarch64` at 1920x1080 with XHCI USB keyboard, mouse, and tablet input. The test image also includes the real OPI6Plus `SetupManagerDxe` ("Hardware & Tuning") and Secure Boot pages, backed by QEMU-only mock Sky1 protocols/variables in `MockSky1/` (never used by board builds).
* `MockSky1/` — QEMU-only mock CIX Sky1 protocols, mock CsuPmIpcLib/CpuInfoLib, an in-memory PMCF flash image, and default `PlatformSetupVar`/`PmConfigVar`/`SystemTableVar`/`NetworkStackVar` variables. Referenced only by the generated `Build/ArmVirtUiTest.{dsc,fdf}`.

## Quickstart

```bash
# 1. Regenerate Theme.h and FontAtlas.h from theme.yaml
python3 tools/ui/build_theme.py

# 2. Fast static PIL layout preview (/tmp/uefi-preview.png)
python3 tools/ui/preview.py

# 3. Compile & boot interactive 1080p Setup in QEMU
#    (--reset-vars recreates persistent variables and boot entries)
./tools/ui/run-qemu.sh

# 4. Build full Orange Pi 6 Plus 8 MiB SPI image & flash headlessly over SSH
./build.sh opi6plus
./tools/flash-opi6.sh opi6
```
