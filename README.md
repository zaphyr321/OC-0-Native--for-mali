<p align="center">
  <img src="Logo%20Futuristik%20Octopath%200%20Port.png" alt="Octopath 0 Port Banner" width="480">
</p>

# OC-0 Native for Mali

Native ARM64 Android runtime and compatibility shim for **Octopath Traveler 0** (Nintendo Switch Title ID `01005270232F2000`, Unreal Engine 5.4.2), specifically engineered for devices with **ARM Mali GPUs** (such as Mali-G615 MC2) and 8 GB RAM.

## Key Features
- **NSO/NRO Binary Loader & AArch64 TLS Patcher (`libmain.so`):** Loads native Switch executables directly on ARM64 Android with ELF relocation and `tpidr_el0` patching.
- **HLE System Service Wrappers (`libnnsdk.so`):** Reimplements core `nn::os`, `nn::fs`, `nn::hid`, and `nn::audio` (AAudio backend) services.
- **8 GB RAM Virtual Memory Management:** Caps `FMallocBinned3` virtual address space reservations (`nn::os::AllocateAddressRegion`) to prevent out-of-memory failures on 8 GB RAM Android devices.
- **NVN-to-Vulkan Translation & Mali BCn Software Decoder:** Automatically detects GPUs lacking hardware `textureCompressionBC` and decodes BC1–BC7 textures per-mipmap level on CPU using ARM NEON (`bcdec`), mapping them to native Mali-supported formats (`RGBA8`, `R8`, `RG8`, `RGBA16F`) with local disk caching.
- **SPIR-V & Pipeline Disk Caching:** Caches compiled shaders locally to minimize frame-time stutter.

## Directory Setup on Android
Place your extracted Nintendo Switch game dump in internal storage before launching the app:

```text
/sdcard/Octopath0/
├── exefs/
│   ├── main
│   └── main.npdm
└── romfs/
    └── ... (.pak, .utoc, .ucas archives)
```

## Building from Source
1. Clone this repository.
2. Build automatically via **GitHub Actions** (`.github/workflows/`) to download `app-debug.apk` from Artifacts, or compile locally using **JDK 17** and **Android NDK r28**:
   ```bash
   ./gradlew assembleDebug
   ```


