# OnePlus Pad 2 Pro (Erhai) UEFI

Author / Maintainer: Cc

Target: `erhai`, `OPD2413`, board `24926`, Snapdragon 8 Elite (SM8750), 3392×2400 CSOT DSI panel.

## Build

Install build dependencies, then build the UEFI firmware and Android boot image:

```sh
./setup_env.sh -p apt
python3 build_uefi.py -d erhai -r RELEASE
```

The output image is `erhai.img`. The firmware supports Windows, Linux and USB Mass Storage boot paths. Device-specific binary blobs (DXE drivers, panel XMLs, `NtfsDxe.efi`) are expected under `Binaries/erhai`.

## Windows Firmware Loading and Quiet Boot

`WindowsBoot` reads the Windows `SYSTEM` registry hive to locate the audio, GPU and NPU driver packages registered for the next normal boot. It resolves `Select\Default` (or `Select\Current` when `Default` is absent), then inspects the `ImagePath` values of the `sia9177`, `qcom_gpu` and `qcom_npu` services on the same Windows volume.

The hive reader supports modern hive cells and `HvLE` transaction logs (`SYSTEM.LOG1` / `SYSTEM.LOG2`) strictly in memory without modifying Windows files. Registry unit tests can be run with:

```sh
python3 Platforms/OnePlus/erhaiPkg/Applications/WindowsBoot/tests/run-registry.py
```

- **ADSP firmware**: loaded from the registered `sia9177` package's `ADSP` directory.
- **GPU firmware**: loads `gen80000_zap.mbn` from the registered `qcom_gpu` package and authenticates ZAP via PAS 13 (`0x9B09A000` / `0x2000`) before enabling `ACPI\HMRG0830`.
- **CDSP / NPU firmware**: exposes `ACPI\HMRN8750` for `qcom_npu`, shares `global_sync_mem` at `0x82600000` with HLOS and CDSP VMID 30, and authenticates split `CDSP/cdsp_dtb.*` (PAS `0x25`) and `CDSP/cdsp.*` (PAS `18`).
- **Apps SMMU**: ACPI enumerates Apps SMMU as `ACPI\HMRI8750` (`0x15000000` / `0x100000`) for `qcom_smmu`.
- **Sensors**: ACPI enumerates the sensor HID bridge (`ACPI\HMRS0001`), SensorsCx (`ACPI\HMRS0002`), Hall sensor (`ACPI\HMRS0003`) and thermal zones (`ACPI\HMRS0004`, `ACPI\HMRS0005`).
- **Boot splash & menu**: `SimpleFbDxe` preserves the framebuffer handed off by the bootloader and publishes BGRT; the volume-down shortcut enters Boot Menu (`Vol Move` / `Pwr Select`), and falling through all boot options enters Mass Storage mode.

## Bitmap Console Font

Boot Menu and the graphics console share a pre-generated 8-bit grayscale bitmap font atlas built via `Resources/Scripts/build_font.py` from `Resources/Fonts/Inconsolata/font.png`, preserving antialiased rendering without an outline font engine.
