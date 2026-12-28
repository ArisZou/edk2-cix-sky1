# AGENTS.md

Repository rules and workflow notes for `edk2-cix-sky1-adwaita`.

## Repo & Branch Layout
- `origin` = upstream (`HeyMeco/edk2-cix-sky1`); `fork` = `ArisZou/edk2-cix-sky1-adwaita`.
- `main` tracks the 1080p Adwaita Setup GUI and Orange Pi 6 Plus platform fixes.
- `feat/deblob-auto-20261216-0144` is active driver deblobbing work.

## Directory & Context Boundaries
- Skip reading inside `Build/`, `edk2/`, `edk2-platforms/`, and binary blobs inside `edk2-non-osi/`.
- Never edit `edk2/` or `edk2-platforms/` directly without a corresponding patch under `patches/` (applied by `scripts/prepare.py`).
- Lowercase `m` dirty submodule status on `edk2` and `edk2-platforms` is expected from applied patch queues.

## `PACKAGES_PATH` Overrides
- `edk2-project/` is resolved first in `PACKAGES_PATH` (before `edk2/` and `edk2-platforms/`).
- It overrides board packages and provides zero-patch `MdeModulePkg` UI replacements: `DisplayEngineDxe`, `UiApp`, `BootManagerUiLib`, and `BootMaintenanceManagerUiLib`.

## Git Safety Rules
- Never delete a remote branch on `fork` without first checking open upstream PRs (several `fork/*` branches back open PRs):
  ```sh
  gh pr list -R HeyMeco/edk2-cix-sky1 --author @me --state open
  ```
- Never run `git commit` or `git push` unless explicitly requested.

## Build & UI Dev Commands
- Docker build image: `edk2-cix-build:5f46f83fe537` (tag is derived from the first 12 hex chars of `sha256sum docker/Dockerfile`; set `EDK2CIX_NO_DOCKER=1` only when already inside the container).
- Full Orange Pi 6 Plus firmware image (`dist/opi6plus_2026Q3.bin`):
  ```sh
  ./build.sh opi6plus
  ```
- Fast UI iteration loop:
  ```sh
  python3 tools/ui/build_theme.py && \
  ./tools/ui/preview.py && \
  ./tools/ui/run-qemu.sh
  ```
  Pass `--reset-vars` to `./tools/ui/run-qemu.sh` to recreate persistent variables and boot entries.

## Shell Formatting
- Chain multiline shell commands with `&& \` (for Termux pasting).
- Brace `zsh` variables before colons (e.g., `${VAR}:refs/...`).
