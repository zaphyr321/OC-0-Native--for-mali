# Third-Party Dependencies

Place the single-header BCn decoder library **`bcdec.h`** from upstream
`iOrange/bcdec` in this directory:

    app/src/main/cpp/third_party/bcdec.h

When `bcdec.h` is present, `CMakeLists.txt` automatically detects it and defines
`OCTOPATH0_HAS_BCDEC=1`, activating the full software BC1–BC7 decoding path for
Mali GPUs that report `textureCompressionBC == VK_FALSE`.
