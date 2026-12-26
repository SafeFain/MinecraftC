# MinecraftC Release Package

This is a portable MinecraftC build. Keep the extracted directory structure intact.
On macOS the assets reside inside the app bundle.

Package filenames contain the full version, including prerelease iterations such
as `1.4.0-beta.1`. Running `--version` for that build prints
`MinecraftC 1.4.0-Beta.1`. Alpha/beta/rc support iterations 1..999; `release`
remains unnumbered. The included `docs/releasing.md` describes the version-code mapping
and release rules. GitHub publishes packages only for pushed tags exactly
matching `v<VERSION>` after all platform jobs pass; prerelease channels create
GitHub prereleases, while `release` creates a normal release. Manual workflow
runs build without publishing.

MinecraftC is licensed under GPL-3.0-only. The complete terms are in `LICENSE`;
third-party licenses are summarized in `docs/licenses.md` and retained beside the
corresponding assets and source dependencies.

- Windows: select the `windows-x86_64.zip` package for x64 PCs or
  `windows-arm64.zip` for Windows 11 on Arm, then run `minecraftc.exe` or
  `run-minecraftc.cmd`. Launch the executable directly for a console-free start.
  A Vulkan-capable graphics driver is required.
- Linux: run `./run-minecraftc.sh` from a terminal. A desktop entry and hicolor
  application icon are included under `share/`.
- macOS: open `MinecraftC.app` or run `./run-minecraftc.sh`. The application
  bundle includes the Apache-2.0-licensed MoltenVK runtime.
- Android: install `MinecraftC-<version>-android-arm64-unsigned.apk` after signing it
  with a trusted publisher or local developer key. It requires Android 10,
  arm64, and Vulkan 1.0.
- iOS: the simulator ZIP runs only in an arm64 iOS Simulator. The device
  unsigned IPA targets iOS 14+ arm64 and must be signed and provisioned before
  installation; it is Vulkan-only and statically links MoltenVK. Simulator
  binaries cannot be converted into device applications by renaming or signing
  them, even though both builds use arm64.
- Print build information without opening a window with `--version`.

All supported platforms use Vulkan exclusively. `--renderer=vulkan` remains a
compatibility alias; initialization failures have no fallback renderer.

Worlds and settings use the platform user-data directory documented in
`docs/saves-and-commands.md`. An existing `saves/` in the
launch directory overrides the desktop default. If startup fails, record the
error dialog or capture standard output and error. File logging defaults to off.
Use `--safe-mode` to diagnose optional plugins. Cancel any world recovery prompt
while troubleshooting. For frame delays, see `docs/performance.md`.
Unsigned macOS downloads may require Control-clicking the executable and
choosing Open the first time.
The Android release APK is intentionally unsigned and cannot be installed until
it has been signed.
The iOS device IPA is intentionally unsigned and cannot be installed until it
has been signed with a compatible certificate and provisioning profile.
