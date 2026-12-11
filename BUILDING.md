# Building

- Visual Studio 2022+ (MSVC, C++23), CMake 3.21+, Ninja.
- CommonLibSSE-NG 15.5.0 (alandtse fork): `-DCOMMONLIB_DIR=<path to its source>`.
- spdlog, fmt and tomlplusplus as static libs under `deps/x64-windows-static-md` (vcpkg triplet `x64-windows-static-md`).
- `src/SKSEMenuFramework.h` is NOT in this repo. Take it from the SKSE Menu Framework 3 repository
  (https://github.com/QTR-Modding/SKSE-Menu-Framework-3) and put it in `src/`.
- `cmake --preset release -DCOMMONLIB_DIR=<path> && cmake --build --preset release` -> `dist/SKSE/Plugins/GoatsGamepad.dll`.
