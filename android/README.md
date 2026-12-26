# Android build

Requirements: Android SDK 35, NDK 28.2.13676358, SDK CMake 3.31.5, JDK 17, and
Gradle 8.9 or newer. The first configuration downloads the pinned SDL 3.4.10
source archive and verifies its SHA-256 checksum.

The launcher icon shares the deterministic floating-island artwork used by iOS.
Regenerate it from the repository root with
`python3 tools/texture_generator.py --build-android-icon`.

Android builds use the Vulkan 1.0 gameplay renderer exclusively. Vulkan is a
required device feature, so devices without Vulkan support cannot install the
application and initialization failures do not use a fallback renderer.

```bash
gradle -p android assembleDebug
gradle -p android assembleRelease
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

The release APK is intentionally unsigned. Sign it outside the repository with
the publisher's keystore before distribution.

The APK includes `LICENSE` in its assets. MinecraftC is distributed under
GPL-3.0-only except for third-party components and assets that identify a
different license; their notices remain beside the corresponding source or
asset and are summarized in [third-party licenses](../docs/licenses.md).

## Data and diagnostics

The arm64 APK targets Android 10 (API 29) and newer. The app uses packaged
assets and private preferences for worlds, settings and installed plugins.
[Touch profiles](../docs/controls.md#touch-layout) can be edited in Settings.

For a frame capture, use **Settings → Performance** and export recent samples.
The app prefers its external files directory for reports. See the
[ADB retrieval command](../docs/performance.md#retrieve-and-compare-results)
and private-storage fallback. Plugin imports use the separate flow below.

## Plugin installation

In **Plugins → Import ZIP**, select a ZIP containing one package with `mod.json`
at its root or inside a single enclosing folder. Review the ID, version, dependencies
and code warning before choosing **Install and enable**. Fully exit and relaunch
the game. Updates require the same confirmation. Only one pending version per ID
is accepted. Import dependencies separately. Data packages use this flow too.

The standalone APK permits external native plugins by default. Native code runs
with the game's permissions, can modify saves and can crash the process. Only
import trusted packages. SHA-256 detects changes after approval, it does not
establish publisher identity. A changed package requires reimport. After interrupted
native initialization the next launch disables external native plugins. Re-enable
trusted ones in Plugins, then restart. Use `-PminecraftcAndroidNativePlugins=false`
for builds that must exclude external native libraries, including store builds
where required. Built-in providers and data packages remain available.

The system document picker grants read access to the chosen ZIP. The game copies
it into private storage and checks at most 256 MiB compressed, 512 MiB unpacked,
4096 entries, no links, traversal, encryption, split archives or ZIP64. The game
publishes approved packages under its private `mods/` directory on startup.

### Building a plugin

Use the pinned NDK above and put the SDK CMake and Ninja on PATH. For a new
mixed data/code plugin, run these commands from the repository root.

```bash
ndk="$ANDROID_HOME/ndk/28.2.13676358"
python3 tools/content_package.py create my_plugin --type native --id my_plugin
python3 tools/content_package.py build my_plugin --platform android --ndk "$ndk" --zip --output dist
```

Import `dist/my_plugin.zip`. For the standalone native example run

```bash
cmake -S examples/plugins/native_demo -B build-local/android-demo -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared
cmake --build build-local/android-demo
```

Import `build-local/android-demo/native_demo.zip`. Existing manifests add
`"android": "android/arm64-v8a/libmy_plugin.so"` inside `native`. Export
`MCPlugin_Query` using the ABI 1 SDK. Link private dependencies statically and
reuse the app's shared C++ runtime. Linux binaries cannot substitute for NDK
libraries. The tool builds one target per invocation. For a universal ZIP combine
the target libraries at their declared paths with the same manifest and assets.
Keep identical package bytes across installations for save compatibility.

### Host checks

Run `tests/PluginArchiveTest.java` with the two ZIP and library-path pairs used
in the Android CI job. `tests/PluginStoreTest.java` additionally needs Android's
`org.json` implementation on the host JVM classpath (the SDK stub jar alone
cannot execute these tests). Compile both tests alongside `PluginArchive.java`
and `PluginStore.java`, then run `org.minecraftc.PluginStoreTest` with the
native demo ZIP as its only argument. The modified-package case logs an expected
rejection. On device, verify import, cancel, enable after relaunch, the demo's
crystal interaction, same-ID update, and startup recovery after a failed load.

## Experimental C++20 modules

Pass the absolute path to Ninja 1.11 or newer to opt in. Gradle continues to
use the pinned SDK CMake and NDK. The Ninja bundled with SDK CMake 3.31.5
is too old for module dependency scanning.

```bash
gradle -p android assembleRelease "-PminecraftcModulesNinja=$(command -v ninja)"
```

See the [toolchain matrix](../docs/modularization.md#c20-named-module-builds)
for the other platforms.

## Versioning and releases

The root `VERSION` supplies Gradle's full `versionName`, including an optional
alpha/beta/rc iteration. For example, `1.4.0-beta.1` uses `versionName`
`1.4.0-beta.1` and `versionCode` `104002001`. Increasing the iteration advances
the installation code without changing the core `1.4.0`. See the root
[version rules](../docs/releasing.md) for channel ordering,
numbering limits and the shared mobile version-code formula.

GitHub Actions builds the same unsigned arm64 release APK on every workflow run.
Only a pushed tag exactly matching `v<VERSION>` publishes it as
`MinecraftC-<version>-android-arm64-unsigned.apk` alongside the other platform
packages, after all platform jobs pass. For example, `v1.4.0-beta.1` publishes
`MinecraftC-1.4.0-beta.1-android-arm64-unsigned.apk` as a GitHub prerelease.
Alpha/beta/rc are prereleases; `release` is a normal release. Branch pushes and
manual workflow runs build without publishing.
