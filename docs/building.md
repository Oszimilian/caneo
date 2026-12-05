# Building caneo

caneo is built with **CMake** and **Conan 2**. All C++ dependencies come from
Conan, except Dear ImGui (docking branch) and ImPlot, which CMake downloads
itself (see [Dear ImGui](#dear-imgui-docking-branch)).

The recommended way is the Docker build. It needs nothing installed on the
host except Docker, and it works around two problems of native builds:

* **dbcppp does not compile with GCC ≥ 14.** Fedora and other current
  distributions ship GCC 15. The image uses Ubuntu 24.04 with GCC 13.
* **Cross builds for ARM** (Raspberry Pi, embedded Linux boards) use the
  same image under QEMU, without setting up a cross toolchain.

## TL;DR

```bash
./docker-build.sh                  # -> build/caneo         (x86_64, Release)
./docker-build.sh --arch arm64     # -> build-arm64/caneo   (aarch64, Release)
./docker-build.sh --debug          # -> build-debug/caneo
```

## Docker build in detail

### `docker-build.sh`

| Option            | Effect                                                         |
|-------------------|----------------------------------------------------------------|
| `--arch arm64`    | Build for aarch64 (via QEMU). Default: host architecture.      |
| `--debug`         | Debug build (`build-debug/`, `build-arm64-debug/`)             |
| `--clean`         | Delete the build directory first                               |
| `--shell`         | Interactive shell in the build container (repo at `/build`)   |
| `--rebuild-image` | Rebuild the Docker image (e.g. after editing the `Dockerfile`) |
| `-j N`            | Parallel compile jobs (default: `nproc`)                       |

What the script does:

1. It builds the image `caneo-builder:<arch>` from the [`Dockerfile`](../Dockerfile)
   if the image does not exist yet. The image has Ubuntu 24.04, GCC 13, CMake,
   Conan 2, and the X11/OpenGL dev packages that GLFW needs.
2. It mounts the repository at `/build` and the named volume
   `caneo-conan-<arch>` at `/root/.conan2`. The volume holds the **Conan
   package cache**, so boost, gRPC, protobuf and the other dependencies are
   compiled once per architecture. After that, a build only compiles caneo
   itself.
3. It runs `conan install`, `cmake` and `cmake --build`.
4. It `chown`s the build directory back to your user, so `build/` is no
   longer owned by root.

The first build of an architecture takes a while (gRPC alone takes
10–20 min on x86_64). Builds after that take about a minute.

> **SELinux (Fedora/RHEL):** the repository is mounted with `:Z`, which
> relabels it for container access. The script does this for you.

### ARM64 (cross build via QEMU)

Docker runs the arm64 image through QEMU user emulation. Register QEMU
once per boot, or permanently via your distribution's `qemu-user-static`
package:

```bash
docker run --privileged --rm tonistiigi/binfmt --install arm64
./docker-build.sh --arch arm64
```

Notes:

* Emulation is slow. The **first** arm64 build compiles all Conan dependencies
  under QEMU and can take **several hours** (gRPC is the main cost). After
  that, the `caneo-conan-arm64` volume has everything cached and builds take
  minutes.
* Cross builds link `libstdc++`/`libgcc` statically (`-DCANEO_STATIC_RUNTIME=ON`),
  so the target does not need GCC 13 runtime libraries. It still needs
  **glibc ≥ 2.39** (Ubuntu 24.04, Debian 13 "trixie", Raspberry Pi OS based on
  trixie). For older targets, build on an older base image, e.g.
  `docker build --build-arg BASE_IMAGE=... -t caneo-builder:arm64 --platform linux/arm64 .`
  However, it needs a C++23-capable GCC ≥ 13.
* Copy `build-arm64/caneo` to the target. Runtime requirements are the same
  as on x86_64: SocketCAN (kernel), and for `--gui` an X11/Wayland session
  with OpenGL 3.3.

### Using Docker manually

The image's default command still does a plain release build:

```bash
docker build -t caneo-builder:amd64 .
docker run --rm -v .:/build:Z -v caneo-conan-amd64:/root/.conan2 caneo-builder:amd64
```

Without the volume, every `docker run` starts with an empty Conan cache and
rebuilds all dependencies.

### Housekeeping

```bash
docker volume ls | grep caneo-conan       # cached dependencies per arch
docker volume rm caneo-conan-arm64        # forget them (next build recompiles)
docker image rm caneo-builder:amd64       # image is rebuilt on the next run
```

## Native build

This needs **GCC 13** (GCC ≥ 14 breaks dbcppp), CMake ≥ 3.25, and Conan 2:

```bash
pip install conan
conan profile detect

conan install . --output-folder=build --build=missing -c tools.system.package_manager:mode=install
cmake -B build -DCMAKE_TOOLCHAIN_FILE=build/conan_toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

`-c tools.system.package_manager:mode=install` lets Conan install the X11
development packages that `glfw` (via `xorg/system`) needs. It uses
sudo/apt/dnf.

For a debug build, pass `--settings=build_type=Debug` to conan and
`-DCMAKE_BUILD_TYPE=Debug` to CMake, ideally in a separate build directory.

## Dear ImGui (docking branch)

Conan's `imgui` package is built from the master branch, which has no
docking support. [`cmake/ImGui.cmake`](../cmake/ImGui.cmake) therefore fetches:

| Library   | Version (CMake cache variable)                       |
|-----------|-----------------------------------------------------|
| Dear ImGui| `CANEO_IMGUI_VERSION`  = `1.90.5-docking`            |
| ImPlot    | `CANEO_IMPLOT_VERSION` = `0.16`                      |

CMake downloads both as release tarballs from GitHub during configure
(SHA256-pinned) and builds them as static libraries, together with the
GLFW/OpenGL3 backends and `imgui_stdlib`. ImPlot must be compiled against the
same ImGui, which is why it is no longer taken from Conan.

The fonts Roboto (UI) and Cousine (script editor) from the ImGui repository
are embedded into the binary (`cmake/EmbedFile.cmake`). That way the GUI
scales without blurring and needs no font files at runtime.

**Offline builds:** point CMake at local checkouts:

```bash
cmake -B build ... \
  -DFETCHCONTENT_SOURCE_DIR_IMGUI=/path/to/imgui \
  -DFETCHCONTENT_SOURCE_DIR_IMPLOT=/path/to/implot
```

**Updating ImGui:** set a different `*-docking` tag and update `URL_HASH` in
`cmake/ImGui.cmake` (`curl -sL <url> | sha256sum`). Newer ImGui versions usually
also need a newer ImPlot commit.

## Trying the build without hardware

`scripts/demo_server.py` simulates a caneo `--grpc_server` with two channels (`demo0`, `demo1`) carrying the
messages of `docs/demo/demo.dbc`. It needs Python 3 with `grpcio` and `grpcio-tools` (the stubs are generated
from `src/proto/can_stream.proto` at start):

```bash
pip install grpcio grpcio-tools
python scripts/demo_server.py --bus-errors        # --bus-errors: demo1 goes error passive / bus off every 40 s
build/caneo --config docs/demo/demo.yaml          # Windows: build-win\Release\caneo.exe; then press Start
```

## Bus errors on Linux (SocketCAN)

caneo shows the controller state (warning / passive / bus off) and the error counters of every SocketCAN
channel. Protocol errors (stuff, form, CRC, bit, ACK) are only reported by the driver with bus error reporting
switched on:

```bash
sudo ip link set can0 down
sudo ip link set can0 type can bitrate 500000 berr-reporting on
sudo ip link set can0 up
```

On a busy, faulty bus this can produce many error frames; caneo counts them and shows the last one.

## Installing as a service

See `install-service.sh` / `caneo.service` (headless logging with `--log`).
After each rebuild:

```bash
sudo cp build/caneo /usr/local/bin/caneo
sudo restorecon -v /usr/local/bin/caneo   # SELinux
sudo systemctl restart caneo
```

## Headless build (no GUI)

For targets without a display, the GUI (Dear ImGui, GLFW, OpenGL) can be left out:

```bash
conan install . --output-folder=build-nogui --build=missing -o "&:gui=False"
cmake -B build-nogui -DCMAKE_TOOLCHAIN_FILE=build-nogui/conan_toolchain.cmake \
      -DCMAKE_BUILD_TYPE=Release -DCANEO_GUI=OFF
```

Without a mode flag such a binary runs `--headless`; `--tui` and the gRPC
server/client work as usual. The Raspberry Pi 5 image (`plat/rpi5`, Yocto)
cross-builds caneo this way with the Yocto SDK, see `plat/rpi5/README.md`.

## Windows (native, MSVC)

On Windows caneo is built without SocketCAN (`CANEO_SOCKETCAN=OFF`, the default
on every non-Linux system). Local CAN channels, the interface setup (`ip link`,
pkexec) and XCP on a local CAN channel are left out; the files
`src/socket/NoSocketCAN.cpp` and `src/xcp/NoXcpCanTransport.cpp` take their place
and report a channel of that kind as "not available". Everything else works:
CAN channels of a caneo `--grpc_server` (block "gRPC SocketCAN", `grpc.enabled`
is on by default there, or `--grpc_client=host:port`), XCP over such a channel,
the ETH (UDP/protobuf) mode, Debug / DBC / PROTO, logging, flows, TUI.

Requirements:

* Visual Studio 2022 with the "Desktop development with C++" workload (tested with 17.6 / MSVC 14.36)
* CMake ≥ 3.25, Python 3 + Conan 2 (`pip install conan`, then `conan profile detect`)

In a "x64 Native Tools Command Prompt for VS 2022" (or PowerShell after `vcvars64.bat`):

```powershell
conan install . --output-folder=build-win --build=missing -s compiler.cppstd=17 -s compiler.runtime=static -s build_type=Release
cmake -B build-win -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=build-win/conan_toolchain.cmake
cmake --build build-win --config Release -- /m
```

The first `conan install` compiles gRPC, protobuf and boost from source and takes
a long time (30–60 min). The binary is `build-win/Release/caneo.exe`; the tests run with
`ctest --test-dir build-win -C Release`.

`compiler.runtime=static` links the MSVC runtime into the exe (`/MT`; the conan toolchain
sets `CMAKE_MSVC_RUNTIME_LIBRARY`, so caneo and the fetched ImGui use it too): `caneo.exe`
is a single file that runs on any Windows 10 (1903+) / 11 x64 without the Visual C++
Redistributable. Check with `dumpbin /dependents caneo.exe`: only Windows system DLLs
(KERNEL32, USER32, WS2_32, OPENGL32, ...), no `MSVCP140` / `VCRUNTIME140`.
The dependencies are compiled with C++17 (`compiler.cppstd=17`); caneo itself sets C++23 in CMake.

Note: Conan's `install` also rewrites `CMakeUserPresets.json` in the repository root;
undo that with `git checkout -- CMakeUserPresets.json`.

If linking fails with an unresolved `_Thrd_sleep_for` (or another `_Thrd_*` / `__std_*`
symbol), a prebuilt ConanCenter package was made with a newer MSVC than yours. Build that
package locally, e.g. for ftxui: add `--build="ftxui/*"` to the `conan install` command.

Platform differences: the per-user files (`recent_configs`, `recent_files`) live in
`%APPDATA%\caneo`, `~` means `%USERPROFILE%`, "Save & Restart" starts a new process
instead of `exec`, and the ETH mode stamps UDP packets with the time they are read
(no kernel receive timestamp).

### PEAK PCAN adapters (Windows)

Install the [PEAK device driver setup](https://www.peak-system.com/support/software-information/software/device-driver-setup/)
and select the PCAN-Basic API in it. caneo loads `PCANBasic.dll` at runtime, so nothing has to be shipped with
`caneo.exe`, and it also runs on PCs without the driver (only PCAN channels are then unavailable). Without the
driver, the PCAN block and the *?* menu show the installation steps with a link to the download page.
Bus errors: caneo enables PCAN error frames and polls the controller state every 100 ms.
In Settings > Channels add the block "PCAN (PEAK)", tick the channels and connect Baudrate -> Decode -> Live / Log.
On the command line: `caneo.exe --headless pcan_usb1:file.dbc` (500 kbit/s).

### Vector interfaces (Windows)

Vector interfaces (VN1610, VN1630, VN1640, ...) are used through Vector's XL Driver Library. It is free of
charge for Vector hardware: no CANoe / CANalyzer license is needed. Install the **Vector Driver Setup** (on PCs
with CANoe it is already there); it puts `vxlapi64.dll` into System32. caneo loads it at runtime, so nothing has
to be shipped with `caneo.exe` (alternatively put `vxlapi64.dll` from the XL Driver Library next to it).

In Settings > Channels add the block "Vector (XL)": it lists the CAN channels the driver sees as
`<device>_<serial>_ch<n>` (e.g. `vn1630_571234_ch1`; names stay the same when the device is plugged into another
USB port) plus the driver's virtual channels `vector_virtual_ch1` / `_ch2` (a virtual bus for tests without
hardware). Tick the channels and connect Baudrate -> Decode -> Live / Log. CAN FD (VN1610 / VN1630A) is set in the
Baudrate block; bit timing as for PCAN (80 MHz, CiA sample points). The channels do not have to be assigned to an
application in "Vector Hardware Config". If CANoe has the channel open at the same time, caneo shares it but
cannot change the bit rate (a warning is printed). XCP blocks work on Vector channels too.
On the command line: `caneo.exe --headless vn1630_571234_ch1:file.dbc` (500 kbit/s).
Without the driver, the Vector block and the *?* menu show the installation steps with a link to the
[XL Driver Library page](https://www.vector.com/int/en/products/products-a-z/libraries-drivers/xl-driver-library/).
Bus errors: caneo requests the chip state (TEC / REC) every 500 ms and reports error frames / CAN FD error events.

There is no Vector driver for Linux. To use a Vector interface from Linux, run `caneo.exe --headless --grpc_server`
on the Windows PC with the interface and add a "gRPC SocketCAN" block on the Linux side.
