# Versioning and releases

The root `VERSION` file is the single version source. It uses
`X.Y.Z-alpha|beta|rc|release`, with an optional `.N` after alpha, beta, or rc
(for example `1.4.0-beta.2`). The core version can stay at `1.4.0` across any
number of commits; increase the channel iteration only when you want to identify
a new prerelease. Iterations run from 1 to 999. Existing unnumbered versions
remain supported; `release` does not take an iteration.

| VERSION | Runtime display | Release tag | GitHub release type |
|---|---|---|---|
| `1.4.0-beta.1` | `1.4.0-Beta.1` | `v1.4.0-beta.1` | Prerelease |
| `1.4.0-beta.2` | `1.4.0-Beta.2` | `v1.4.0-beta.2` | Prerelease |
| `1.4.0-rc.1` | `1.4.0-RC.1` | `v1.4.0-rc.1` | Prerelease |
| `1.4.0-release` | `1.4.0-Release` | `v1.4.0-release` | Release |

CMake, Android/iOS/macOS metadata, runtime output, package names, and release CI
all derive from this file. Pull requests targeting `main` and manual
runs build and test. Updates to an open PR run CI through the pull request
event. Branch pushes, including merges into `main`, trigger no separate build. See the
[branch and PR policy](task-workflow.md#git-completion-policy).
Desktop CI continues to run CTest. A `v*` tag push publishes all
platform packages only if the tag exactly matches `v<VERSION>` and every platform
job passes. Manual runs do not publish, including runs on a tag. Package filenames include the full version
(for example `MinecraftC-1.4.0-beta.2-linux-x86_64.tar.gz`).

Windows produces separate `MinecraftC-<version>-windows-x86_64.zip` and
`MinecraftC-<version>-windows-arm64.zip` portable packages. The Windows matrix
builds and runs CTest on `windows-2025` (x64) and `windows-11-arm` (native ARM64),
using the pinned Vulkan SDK 1.4.350.0 installer and checksum for each architecture.
Each job checks the installed executable's PE machine type, GUI subsystem, version, assets and
dependencies before packaging. Both Windows jobs must pass before publication;
both ZIPs are included in the release assets and `SHA256SUMS`.

## Which version to compare

For a source value of `1.5.0-rc.1`, the menu and `--version` display
`1.5.0-RC.1`, the tag is `v1.5.0-rc.1` and the mobile build number is
`105003001`. Plugin game-version checks use the source prerelease string
or the numeric core for a release. A release bump alone does not change the
[world, LAN or profile formats](saves-and-commands.md#compatibility-and-recovery).
Reconfigure the build after editing `VERSION` so compiled metadata matches.

Android versionCode and Apple bundle build numbers use
`(major * 10000 + minor * 100 + patch) * 10000 + channel * 1000 + iteration`,
where alpha/beta/rc/release are 1/2/3/4 and an omitted iteration is 0. This keeps
iterations and subsequent stages increasing and upgrades over the former codes.
Major is limited to 20, minor/patch to 99, and the final code must be at most
Android's 2100000000 limit. The Apple short version remains `X.Y.Z`.

Source of truth: [VERSION](../VERSION), [shared parser](../tools/project_version.cmake),
[CI workflow](../.github/workflows/cross-platform.yml), and
[Android version mapping](../android/app/build.gradle).

Platform signing and distribution: [Android](../android/README.md),
[iOS](../ios/README.md), [package instructions](../packaging/README-release.md).
