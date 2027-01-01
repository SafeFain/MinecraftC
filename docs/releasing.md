# Versioning and releases

The root `VERSION` file is the single version source. It uses
`X.Y.Z-alpha|beta|rc|release`, with an optional `.N` after alpha, beta, or rc
(for example `1.4.0-beta.2`). Each task that produces a PR increments
`VERSION` once, before final validation. This includes documentation and CI tasks.
Keep fixes, retries and follow-up commits on that PR at the same version.

- For alpha, beta or rc, increment the iteration, for example `1.5.0-rc.1` to
  `1.5.0-rc.2`. Start an unnumbered prerelease at `.1`. Iterations run through 999.
- For a stable release, increment the patch, for example `1.5.0-release` to
  `1.5.1-release`. Stable releases have no iteration.
- Respect an explicit version requested by the owner. Ask before changing channels
  or exceeding the supported range. Read-only and local-only work needs no bump.

| VERSION | Runtime display | Automatic tag | GitHub publication |
|---|---|---|---|
| `1.5.0-alpha.1` | `1.5.0-Alpha.1` | None | Paused |
| `1.5.0-beta.2` | `1.5.0-Beta.2` | None | Paused |
| `1.5.0-rc.2` | `1.5.0-RC.2` | None | Paused |
| `1.5.0-release` | `1.5.0-Release` | `v1.5.0-release` | Latest |

## Concurrent PRs

Prefer one task at a time. The required `version` check compares the proposed
merge commit's mobile version code with its first parent's code. Equal and lower
codes fail. Manual builds have no base-version requirement.

Fetch `origin/main` before each push and when resuming development on an open PR.
If another PR lands first, refresh the task branch against the new base and
check `git show origin/main:VERSION`. Keep a still-valid bump. If the version
is taken or lower, replace it with the next iteration or patch from the new
base. For example, if both PRs chose `1.5.0-rc.3`, the second now needs
`1.5.0-rc.4`. This replaces the original choice for that PR. Ask the owner
if the new base conflicts with a requested version or changes the channel.
Repeat local validation before pushing the refreshed head. Update the PR
description and [pause for the user](task-workflow.md#pause-after-creating-or-updating-a-pr).
The user checks CI on the latest head before deciding whether to merge.

## Automatic publication

CMake, mobile metadata, runtime output and package names derive from `VERSION`.
The [build workflow](../.github/workflows/cross-platform.yml) runs on PRs targeting
`main` and on manual dispatch. It records the tested merge tree for a stable
PR bump. Branch and tag pushes do not trigger it.

Automatic prerelease publication is paused. Alpha, beta and rc still receive
version increments, PR checks and downloadable CI artifacts. Merging them
creates neither a tag nor a GitHub Release.

The owner controls stable publication by merging the version PR. The separate
[publisher](../.github/workflows/release.yml) runs for merged, same-repository
PRs targeting `main` that change `VERSION`. It compares the version code with
the first parent of the actual merge. Only a higher version in the `release`
channel can publish. An unchanged version, a closed unmerged PR or a manual
build cannot publish. On the stable channel even a documentation-only patch
bump publishes when merged.

- The publisher matches the successful PR workflow by repository, head SHA,
  PR number and Git tree. The squash commit can have a different commit ID
  while containing exactly the tested files. No second build runs.
- All seven platform packages must exist and match the version. The publisher
  generates `SHA256SUMS`, uses GitHub-generated notes and creates `v<VERSION>`
  at the merge commit. The stable release is marked Latest. No manual tag
  push is needed.
- PR artifacts expire after 14 days. Refresh stale branches and rerun the PR
  build before merging if necessary. A mismatched tree or missing artifact
  stops publication. For a transient failure, rerun the failed publisher
  while the artifacts are available. It never moves a tag or overwrites an
  existing release. Inspect conflicting tags or incomplete drafts manually.

See the [branch and PR policy](task-workflow.md#git-completion-policy).

Windows produces separate `MinecraftC-<version>-windows-x86_64.zip` and
`MinecraftC-<version>-windows-arm64.zip` portable packages. The Windows matrix
builds and runs CTest on `windows-2025` (x64) and `windows-11-arm` (native ARM64),
using the pinned Vulkan SDK 1.4.350.0 installer and checksum for each architecture.
Each job checks the installed executable's PE machine type, GUI subsystem, version, assets and
dependencies before packaging. Both Windows jobs must pass before publication;
both ZIPs are included in the release assets and `SHA256SUMS`.

## Which version to compare

For a source value of `1.5.0-rc.1`, the menu and `--version` display
`1.5.0-RC.1` and the mobile build number is `105003001`. No automatic tag
is created for this RC. Plugin game-version checks use the source prerelease string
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
