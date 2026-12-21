# Build the Qt host and plugin SDK on Windows or Linux

The `mmp` target builds MikuMikuPerch with its builtin PMX provider. Model extensions are built as independent plugins.

Install a C++20 toolchain, CMake 3.24 or newer, Qt 6.8 LTS or newer (Widgets, Concurrent, Network and Multimedia), GLM, Bullet, zlib and OpenSSL 3.0 or newer. Linux also uses Qt DBus and XCB. PMX rendering uses desktop OpenGL 4.3. Optional FFmpeg development libraries (avcodec and avutil) enable native H.264 visits; a software libx264 or OpenH264 encoder is required at runtime. Without these codecs, visits use transparent pictures.

On Debian or Ubuntu, install the development packages before configuring the project. Distro Qt packages must provide Qt 6.8 or newer; otherwise install a Qt SDK and pass `-DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.3/gcc_64` to CMake. Independent plugins must use the same Qt installation and compiler as the host.

```sh
sudo apt install build-essential cmake qt6-base-dev qt6-multimedia-dev libglm-dev libbullet-dev libxcb1-dev libssl-dev zlib1g-dev libavcodec-dev libavutil-dev
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel 4
cmake --install build/release --prefix "$PWD/dist"
```

The Linux build helper supports `--test` and `--package`; pass an explicit staging directory:

```sh
tools/build-release-linux.sh --prefix "$PWD/dist" --build-dir "$PWD/build/package" --jobs 4 --test
```

For Windows, use an x64 Visual Studio developer shell, Qt built for the same MSVC toolchain, and vcpkg. Set `CMAKE_PREFIX_PATH` to the Qt SDK directory. A release package needs Qt DLLs, multimedia libraries, platform plugins, the MSVC runtime, motion resources and the host's MMD shaders.

```powershell
vcpkg install glm:x64-windows-static-md bullet3:x64-windows-static-md openssl:x64-windows-static-md zlib:x64-windows-static-md
cmake -S . -B build/windows -A x64 "-DCMAKE_PREFIX_PATH=$env:QT_ROOT" "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build/windows --config Release --parallel
cmake --install build/windows --config Release --prefix dist
windeployqt --release dist/MikuMikuPerch.exe
```

Installation also supplies `include/mmp/`, the SDK libraries and `MikuMikuPerchSDKConfig.cmake`. Independent plugins use `find_package(MikuMikuPerchSDK CONFIG REQUIRED)` with the installed prefix. [Plugin build and SDK guide](plugins.zh-CN.md)

`MMP_BUILD_QT=OFF` builds the SDK and shared 3D runtime without the desktop host; the SDK still requires Qt 6.8 or newer. Model-specific tools and rendering resources are built in their plugin projects. [Dual-platform host build and packaging](../.github/workflows/build.yml)

`MMP_VISIT_VIDEO=OFF` disables the optional native codecs without disabling visits or games. Linux packages use the system Qt 6.8 or newer, OpenSSL 3 and, when video was enabled at build time, matching FFmpeg runtimes; install runtimes matching the build on the receiving machine. Windows static-md vcpkg builds supply OpenSSL and zlib at link time. The Windows release script builds with `MMP_VISIT_VIDEO=OFF`, so the packaged Windows host uses transparent pictures for visits unless you supply a working FFmpeg build and turn the option back on.

Run all regression tests with `QT_QPA_PLATFORM=xcb ctest --test-dir build --output-on-failure` on X11/XWayland, matching the host's default placement backend. Dedicated native Wayland frame tests select their own backend. Visit tests include real loopback TCP/UDP, an independently assembled upstream wire peer, cryptographic vectors, transparent H.264, all 11 game adapters and SDK avatar lifecycle.
