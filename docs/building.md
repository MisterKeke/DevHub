# Building DevHub

Codex is optional and is not a build/CTest dependency. Assistant setup accepts
the tested native `codex-cli 0.160.1` and `0.162.0-alpha.17.2` Windows executables. Select it with Settings
→ Assistant → Browse/Recheck, or leave the override empty for native `codex.exe`
on PATH. Installation locations are not guessed; `.cmd`, `.bat` and PowerShell
wrappers are unsupported. An invalid override never falls back to PATH.
No API key is required or accepted by DevHub. Explicit ChatGPT/device-code
authorization uses Codex-managed sign-in; native Send still requires the runtime
safety gate. Tests use synthetic protocol fixtures, without real sign-in or
inference. The Qt 6.11.2 Windows CI job also runs chat/settings checks at
100/125/150/200% scaling with `tools/verify-assistant-ui.ps1` and retains snapshots.
See [Assistant setup](architecture/assistant-settings.md) for the boundaries.

Windows CI pins `aqtinstall` to upstream commit
`8c3695d4a4e1ceabf6a74dc6c79681656dc6b74b` through the Qt action's `aqtsource`
input. The action's default `aqtinstall 3.3.0` uses the old Windows repository
layout and cannot install Qt 6.11.2. The pinned commit contains
[upstream fix #1000](https://github.com/miurahr/aqtinstall/pull/1000).
Replace this source override with a pinned released installer version once a
release containing that fix has been verified with the selected Windows kit.

## Prerequisites

- Windows 11 x64.
- CMake 3.28 or newer.
- Ninja.
- Visual Studio 2022 C++ build tools with v143 14.44 for the CI preset.
- Qt 6.11.0 or newer, including Qt Svg, for a supported Windows x64 compiler kit, available via `QT_ROOT_DIR` when configuring outside Qt Creator. CI is pinned to Qt 6.11.2 for MSVC 2022 x64. Qt 6.8.0–6.8.3 is excluded because its Markdown importer is affected by CVE-2025-3512. Later advisories are reviewed against APIs DevHub actually uses; linking a Qt module alone does not establish an exploitable path.
- vcpkg checkout matching the baseline in `vcpkg.json`. Set `VCPKG_ROOT` to use an external checkout.
- clang-format and clang-tidy for formatting and static analysis.

## Configure and build

```powershell
$env:QT_ROOT_DIR = 'C:\Qt\6.11.0\mingw_64'
$env:VCPKG_ROOT = 'C:\src\vcpkg'
$env:PATH = 'C:\Qt\Tools\mingw1310_64\bin;' + $env:PATH
cmake --preset windows-dev
cmake --build --preset windows-dev-debug
ctest --preset windows-dev-debug
```

DevHub uses a checkout under `.tools/vcpkg` if `VCPKG_ROOT` is unset. Set
`DEVHUB_VCPKG_DATA_DIR` to keep DevHub's `vcpkg_installed` and packaging
`vcpkg_binary_cache` directories outside the repository. Both default to
`.tools`. Use a fresh CMake build directory after changing the toolchain path.

Use the compiler paired with the selected Qt kit. The `windows-dev` preset uses the static-library `x64-mingw-static` vcpkg triplet so libsodium is linked into DevHub. For an MSVC Qt kit, use the `windows-ci` preset and its `x64-windows` triplet instead.

## Make shortcuts

The root `Makefile` wraps the existing Windows CMake presets and packaging script.
Use GNU Make (`make` or `mingw32-make`), not Visual Studio's NMake. From the repository root:

```powershell
mingw32-make portable
mingw32-make portable ZIP_NAME=DevHub-Retro.zip
mingw32-make portable "ZIP_NAME=DevHub Retro.zip"
mingw32-make test
mingw32-make test TEST_FILTER=planner
mingw32-make help
```

`portable` builds Release, stages and verifies the runtime, and creates a ZIP in
`out/release/` with an entry in `SHA256SUMS.txt`. `ZIP_NAME` accepts a plain `.zip`
filename, including spaces; directory paths and invalid Windows filenames are
rejected. Omit it to use `DevHub-Portable-<version>-x64.zip`.

`test` configures and builds the Debug application and test executables before
running CTest. A failed configure, build, runtime check, or test makes the command
fail. `TEST_FILTER` optionally selects CTest target names with a regular expression.
Tests retain their existing opt-in native checks; this shortcut does not log in or
enable inference.

The wrapper reads the Qt kit and compiler from an existing `windows-dev` or
`windows-package` CMake cache. On a fresh checkout, specify the kit:

```powershell
mingw32-make portable QT_ROOT_DIR=D:/Qt/6.11.0/mingw_64
mingw32-make test QT_ROOT_DIR=D:/Qt/6.11.0/mingw_64 JOBS=4
```

Override `COMPILER_BIN` if multiple MinGW compilers are installed, `CMAKE_PATH`
to select `cmake.exe`, or `VCPKG_ROOT` / `VCPKG_INSTALLED_DIR` for another vcpkg
checkout or installed dependency tree. Environment variables work too. `JOBS`
controls build/test concurrency (default 4, range 1–64). The test environment
resolves Qt DLLs, QML imports, and plugins from the selected kit.

Dependency installation follows the configured `VCPKG_MANIFEST_INSTALL` policy,
defaulting to `ON` for a fresh build. Set `INSTALL_DEPS=ON` to install/update
manifest dependencies, or `INSTALL_DEPS=OFF` to reuse an already installed set.

## Workspace Planner verification

From a configured preset build, run the complete registered suite with:

```powershell
cmake --build --preset windows-dev-debug --parallel
ctest --preset windows-dev-debug
```

Planner storage, UI-controller, migration, SomethingQt reader, and QML runtime checks use temporary
fixtures. The scale profile is opt-in and creates only synthetic data in a temporary test database:

```powershell
$env:DEVHUB_RUN_PLANNER_PERF = '1'
ctest --test-dir out/build/windows-dev -C Debug -R '^devhub\.planner$' --verbose
Remove-Item Env:DEVHUB_RUN_PLANNER_PERF
```

It reports repository loading, model reset, in-memory search, board status filtering, and an
estimated model payload at 100, 1,000, and 10,000 tasks. The estimate is not process RSS, and the
profile does not substitute for a manual signed-in UI run. See
[Workspace Planner database and import contract](architecture/workspace-planner-database.md).

For a Qt Creator MinGW kit, use the same triplet when configuring:

```powershell
cmake -S . -B out/build/qtcreator-mingw -G Ninja `
  -DCMAKE_PREFIX_PATH='C:/Qt/6.11.0/mingw_64' `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-mingw-static
```

Set the same `CMAKE_TOOLCHAIN_FILE` and `VCPKG_TARGET_TRIPLET` in Qt Creator's CMake configuration. The manifest installs libsodium for the selected triplet.

When Qt Creator supplies an absolute `CMAKE_CXX_COMPILER` for a MinGW kit,
DevHub puts that compiler's directory first on the configure process's `PATH`
before vcpkg installs dependencies. This keeps dependencies on the same MinGW
compiler/runtime as the application even when MSYS2 is also installed.
If linking reports `libsodium.a ... undefined reference to memset_explicit`,
run **Build → Run CMake** and rebuild. This error can occur when libsodium was
built with a newer MSYS2 compiler while DevHub uses Qt's MinGW compiler;
reconfiguration rebuilds the dependencies for the selected kit.

Build configurations are Debug, RelWithDebInfo, and Release. The CI preset turns warnings into errors and pins the MSVC v143 14.44 toolset.

If Qt Creator reports missing project headers while the compiler builds normally,
check its clangd compilation database. An empty
`out/build/windows-dev/.qtc_clangd/compile_commands.json` loses both the source
and Qt include paths and produces cascading diagnostics. Check that the selected
kit has its C/C++ compilers and Qt version assigned. Absolute compiler paths in
CMake can still permit successful builds with an incomplete Qt Creator kit.
For this MinGW preset, select Qt's paired MinGW compilers and the corresponding
Qt version in the kit, then reopen the project/run CMake to regenerate the code
model. Copying CMake's database into `.qtc_clangd` is only temporary: Qt Creator
generates that file again. Newer Qt Creator versions also offer an
[external compilation database setting](https://doc.qt.io/qtcreator/creator-preferences-cpp-clangd.html);
the installed Qt Creator 19 does not support that option.

When diagnosing a crash after a class layout changed, ensure the caller was
rebuilt too. For Ninja, `ninja -C out/build/windows-dev -t deps
CMakeFiles/devhub.dir/Debug/src/app/ApplicationBootstrapper.cpp.obj` should list
its included headers, including `AssistantController.h`. A stale object with an
empty dependency list can be linked against a newer library despite allocating
the old object size. Close the debugger and clean/rebuild the affected target;
the normal CMake compiler rules regenerate the header dependencies. Do not mix
objects or executables from different build directories.

## Formatting and analysis

Run `tools/format-check.ps1` to check C++ formatting with clang-format. Configure `windows-analysis`, then run clang-tidy over the generated compilation database, for example:

```powershell
cmake --preset windows-analysis -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake"
clang-tidy -p out/build/windows-analysis src/app/main.cpp tests/smoke_test.cpp
```

`DEVHUB_ENABLE_SANITIZERS` enables AddressSanitizer and UndefinedBehaviorSanitizer for supported non-MSVC toolchains. MSVC sanitizer builds are not configured.

## Windows release package

Install Inno Setup 6 and set `QT_ROOT_DIR` to the Qt kit used by the `windows-package` preset. The packaging script chooses its paired MinGW compiler (or accept `-CompilerBin` when multiple MinGW toolchains are installed). Then run:

```powershell
tools/package-windows.ps1
```

The script builds Release, stages the Qt runtime and QSQLITE plugin, validates SQLite and both QML entry views, adds vcpkg and Qt notices plus a dependency inventory, creates a portable ZIP and a per-user installer, and writes SHA-256 checksums. Use `tools/package-windows.ps1 -PortableOnly` when Inno Setup is unavailable. `-VcpkgInstalledDirectory` selects a separate vcpkg install tree when the shared install is locked or needs isolation. The installer is unsigned by default. See [packaging/README.md](../packaging/README.md) for signing hooks and release gates. Do not distribute until Qt license obligations and clean-machine checks have been reviewed.

CTest includes failure tests for notes recovery, profile reset rollback, export collisions, background-worker shutdown, and QML imports. Windows CI also installs the Release runtime into an isolated staging folder and checks it with development Qt environment variables cleared. It verifies that removing either a QML plugin or QSQLITE causes failure with useful diagnostics, then restores the plugin. To repeat the positive check manually:

```powershell
tools/check-packaged-runtime.ps1 -Executable out/portable-stage/bin/devhub.exe `
  -ReportPath out/runtime-check.txt
```

The `--check-runtime` executable mode opens only an in-memory SQLite database and instantiates authentication (sign-in and account creation) and the main shell with populated presentation models. It exits nonzero for failed roots or QML warnings; `--check-runtime-report=<path>` records diagnostics. It does not authenticate or open the local profile. This smoke check complements interactive testing on a clean Windows machine.
