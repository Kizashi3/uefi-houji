# uefi-houji

Pure-source Project Mu / Silicium UEFI firmware tree for **Xiaomi 14 (`houji`, SM8650)** used by [`Kizashi3/UniXNU-houji`](https://github.com/Kizashi3/UniXNU-houji).

## Compliance & Zero Vendor Binaries

Per UniXNU distribution policy, this repository contains **source code only**:

- **No Qualcomm proprietary DXE binaries** (`Binaries/houji/` is excluded and generated locally or in CI from an official Xiaomi 14 HyperOS fastboot image via `scripts/import-houji-uefi.py` in `UniXNU-houji`).
- **No signed OEM GPU ZAP headers** (`GpuZapAssets.h` is excluded and generated at build time from `gen70900_zap.mbn` via `scripts/make-gpu-zap-assets.py`).
- **No prebuilt firmware volumes (`SILICIUM_UEFI.fd`), BootShim binaries, or binary DTBs**.

## Key Platform Components

- `Platforms/Xiaomi/houjiPkg/`: Xiaomi 14 SM8650 memory map (`UEFI_FD` relocated to `0xA2D00000` to preserve stock `ramoops_region@0xA7000000`), `HoujiInitrdDxe` (FAT32 `HOUJIXNU` ramdisk + WCN7850 10-rail `ldok6` PCIe0 handoff), `HoujiGpuPowerDxe` (Adreno 750 power/QMP pre-init), and `HoujiMsdRamDxe`.
- `UniXNUPkg/`: `DarwinBoot` (with `HoujiWifiBindAdt()` and `GpuPowerAdt.h` ADT handoff), `UniXNUDxe`, `UniXNU` boot menu application, and `UniXNULib`.
- `BootShim/BootShim.S`: ARM64 relocation & cache-maintenance (`dc cvau` / `ic ivau`) shim targeting `0xA2D00000`.
- `Resources/Configs/houji.toml`: Board boot-image and FD layout configuration.
- `Resources/MuPatches/Houji-MuBasecore.patch`: Minimal `Mu_Basecore` patch set applied during EDK II compilation and reverted cleanly afterward.

## Building

This repository is built automatically as part of the one-click packaging workflow in [`Kizashi3/UniXNU-houji`](https://github.com/Kizashi3/UniXNU-houji):

```bash
git clone --recursive https://github.com/Kizashi3/uefi-houji.git
cd ../UniXNU-houji
scripts/package.sh --uefi ../uefi-houji
```

## License

BSD-2-Clause-Patent (see `LICENSE`). Upstream Project Mu / EDK II / OpenSSL submodules retain their respective licenses.
