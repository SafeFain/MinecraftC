# Recoverable Task Workflow

These rules complement AGENTS.md. Task state and evidence remain local under the
existing ignore rules. Follow the [branch and PR policy](#git-completion-policy) below.
Use English for all [project writing](development.md), including local task records.
Preserve the user's exact wording in checkpoint evidence.

## Start or resume

1. Read AGENTS.md, PLAN.md, PROGRESS.md and TASKS.md; inspect Git status/diff/history
   and the relevant implementation. Preserve unrelated changes.
2. If a completed task remains active, confirm its archive exists, index it, then
   rotate the activity files. Keep unfinished work active unless the user changes scope.
3. For a new task, initialize one plan with goals, non-goals, decisions, stages,
   files, risks, checks and completion criteria; record the matching objective,
   actual state and next actions in PROGRESS.md and TASKS.md.
4. Record the current user instruction and its authorized scope. Apply the Git
   completion policy before editing. Do not infer permission to delete documents.
5. Save a checkpoint before substantive code edits:

```bash
python3 tools/task_state.py checkpoint --task task-slug --stage initialized \
  --authorization 'The current user instruction, quoted exactly'
```

Task/stage slugs use lowercase letters, digits, hyphens or underscores. The tool
copies the five root context files, current/staged Git differences, HEAD/branch,
the caller-supplied instruction and a SHA-256 manifest into an immutable dated
directory under `docs/tasks/evidence/task-slug/`. It performs only Git reads.
The quote must be checked against the conversation; the tool does not authenticate it.
Use repeated `--file path/within/workspace` options to preserve task artifacts,
especially new untracked source/tool files that are absent from Git's diff.

## At meaningful milestones

After completing a stage, making a design/scope decision, finding a blocker,
obtaining key validation results, or preparing to switch/compact sessions:

1. Finish a small verifiable unit; inspect the implementation and differences.
2. Update PLAN.md when scope or design changed; update PROGRESS.md with actual
   completion, results, warnings, failures, limits and concrete next actions.
3. Keep failed attempts that explain a constraint or fix; do not conceal them or
   overwrite an unrun check with a claimed pass.
4. Capture a new checkpoint, attaching relevant existing test logs when useful:

```bash
python3 tools/task_state.py checkpoint --task task-slug --stage verified \
  --log /tmp/task-build.log --log /tmp/task-ctest.log --file path/to/new-source.cpp
python3 tools/task_state.py check
```

Snapshots preserve evidence outside the compact active files. Do not embed full
terminal outputs in PLAN.md / PROGRESS.md or load every historical snapshot on resume.
Snapshots reflect their actual capture time; never fabricate earlier checkpoints.

## Complete and rotate

Archive a PR task only after a confirmed merge or an explicit decision to close the work.
Keep an open PR awaiting the user's decision out of completed history. If a new
task starts meanwhile, checkpoint the pending task and preserve its branch, PR,
head and status in a deferred TASKS.md entry. Resume it when the outcome is known.
For local-only work, finish after the applicable local checks.

1. Verify the [local checks](development.md#validation-and-tools) for the final
   changes, including applicable Vulkan smoke tests and difference checks.
   Record how tests were selected, results, warnings, skips and coverage left to CI.
2. Check every completion criterion against the actual implementation and evidence.
   Mark PROGRESS.md completed and save a final-validation checkpoint.
3. Create one `docs/tasks/archive/YYYY-MM-DD-short-task-name.md` containing:
   - Status, start/completion dates, related commits, branch and any PR URL and outcome.
   - Goal, final implementation, meaningful changed files and lasting decisions.
   - Useful rejected approaches, actual check commands/results, warnings and limits.
4. Use `not recorded` for unknown historical values. A filename date,
   current branch or nearby commit is not evidence of a historical task date/branch/commit.
   Label retrospective metadata with its original source and preserve original outcomes.
5. Add exactly one row for the archive in TASKS.md; preserve diagnosis-only, local-only,
   historical or other validation boundaries in its status. Promote lasting rules to AGENTS.md.
6. Rotate PLAN.md and PROGRESS.md to idle entries with the line `No active task.`
   and set the Active Task entry in TASKS.md to `None`.
   Preserve CLAUDE.md and every state entry; do not delete them or force-add ignored
   local task records to a commit without an explicit request.
7. Run `python3 tools/task_state.py check` and `git diff --check`, then capture the
   archived checkpoint. Keep AGENTS.md / PLAN.md / PROGRESS.md within 300/250/150 lines.

The checker rejects missing/duplicate archive indexes, missing archive files/metadata,
inconsistent activity titles/status and overlong root state files. It does not prove
historical authorization, functional correctness or that claimed checks were actually run.
It is an explicit local-workspace tool, not a CI dependency on ignored context files.

## Git completion policy

Use one short-lived branch and one pull request per task. The user authorizes
the following steps for repository changes unless they give narrower instructions.
Read-only requests and changes confined to ignored local files need no branch,
commit or PR. Never publish private task records or credentials.

### Start a task branch

- Inspect local status, staged and unstaged changes, untracked files, remotes,
  recent history and open PRs. For GitHub reads use GitHub CLI (`gh`) first.
  If unavailable for that check, use the GitHub skill or fetch the relevant page.
- Fetch the target branch. Create a task branch from current `origin/main` or
  resume the branch for this task. Use a descriptive name such as `feat/terrain-lod`,
  `fix/world-save`, `refactor/streaming`, `perf/meshing`, `docs/controls`,
  `test/lighting`, `ci/builds`, `chore/dependencies` or `hotfix/startup`.
- Keep unrelated local commits and edits intact. If switching would mix or
  overwrite work, isolate the task in a separate worktree and keep the local
  task records available. Never move local `main` backwards to match the remote.

### Commit and publish

1. Make focused local commits at verified milestones, including requested CI fixes.
   Write commit subjects and bodies in English. A commit does not close a task.
   Review the branch, staged diff and
   `git diff --cached --check` each time. Stage only task-related changes,
   including relevant user edits. Preserve unrelated staged and unstaged work.
2. Before final validation, apply the [per-task version bump](releasing.md) once.
   State the version in the PR and whether merging it will publish a stable release.
   Before publishing the branch, run the applicable [local checks](development.md#validation-and-tools),
   `python3 tools/task_state.py check` and `git diff --check`. Inspect the full
   `git log origin/main..HEAD` and `git diff origin/main...HEAD` for scope.
3. Fetch `origin/main` before each push and when resuming development on an open PR.
   If the base advanced, follow the [concurrent PR rules](releasing.md#concurrent-prs).
   Merge `origin/main` into the task branch when safe, preserve unrelated edits
   and stop on ambiguous conflicts. A green run on an old base can be stale.
4. Push only the named task branch to the intended remote with a normal push.
   Open a PR targeting `main` with `gh pr create`, or update the existing PR
   for that branch. Write the title and description in English. Include the
   purpose, scope, checks run, skips, risks and any outstanding decisions.
   No additional permission is needed for these steps.

### Pause after creating or updating a PR

- Record the PR URL, branch, head SHA and local results in PROGRESS.md.
  Mark the task **awaiting user merge**, checkpoint it and share the link,
  results and remaining risks. Label unchecked remote CI as unverified.
  End the turn immediately. Do not wait for CI, poll CI or merge status,
  or schedule follow-ups. Leave the task open.
- The user reviews required checks on GitHub and decides whether and when to
  squash merge. Never merge automatically, enable auto-merge or bypass checks.
- Only inspect, watch or fix PR checks when the user requests that action.
  For diagnosis, use `gh pr view`, `gh pr checks` and
  `gh run view <run-id> --log-failed`. Report blockers with links. For requested
  fixes, preserve tests and protections, retest locally and push to the same
  branch. Pause again after the update unless the user requested continued monitoring.
- The [cross-platform workflow](../.github/workflows/cross-platform.yml) runs
  on PRs targeting `main` and manual dispatch. Neither branch nor tag pushes
  trigger builds. Only a merged `-release` increase publishes the tested packages.
  The [publisher](../.github/workflows/release.yml) skips alpha, beta and rc.
  Continue bumping and validating those versions without creating tags or releases.
  Expect `version`, `linux`, `Windows x86_64`, `Windows arm64`, `macos-universal`,
  `ios-arm64` and `android-arm64` to pass on PRs. The post-merge `release` job
  must stay outside required PR checks. See [release rules](releasing.md).
- When the user reports a merge, verify it and record the merge SHA. For stable version bumps,
  verify publication separately and report any failure. Perform the
  [local cleanup](#automatic-cleanup-after-merge) before archiving.
  A closed, unmerged PR must be recorded as such. Follow
  [completion and rotation](#complete-and-rotate) for the actual outcome.

Direct pushes to `main` are outside this workflow. Rebase, reset, force pushes,
branch deletion outside the cleanup below, manual tags or releases and repository
settings changes require separate explicit user authorization. A request to push or open a PR never
authorizes merging it. Respect explicit exclusions and local-only requests.

### Automatic cleanup after merge

After the user merges, automatically clean up only the verified local task
branch. GitHub handles remote branch deletion independently.

1. Verify the repository, merged state, base `main`, head branch, final head SHA
   and merge commit with `gh`. A closed PR or a missing remote branch alone
   is insufficient. Fetch `origin` and prune only stale remote-tracking branches.
2. Check `git status --short --branch`, untracked files and `git worktree list`.
   Stop and report if the worktree is dirty, another task is checked out, a
   required branch is in use elsewhere, local `main` has unique commits or any
   evidence is uncertain. Preserve work and branches. Never auto-stash or reset.
3. Confirm the merge commit is an ancestor of `origin/main`. Switch to `main`,
   run `git merge --ff-only origin/main` and verify the two tips match.
4. Recheck that the local task tip equals the merged PR head SHA. Prefer
   `git branch -d`. If squash merging prevents normal deletion, `git branch -D`
   is authorized only for that same branch when its tree also matches the merge
   commit. Never delete `main`, other branches, remote branches, tags or worktrees.
5. Verify a clean status and synchronized `main`. Record the result and any
   retained branches in task history. Preserve ignored files, caches and backups.

## Historical evidence gaps

See `docs/tasks/evidence-gaps.md`. Unrecoverable history remains explicitly unknown;
fresh verification establishes present behavior and cannot prove earlier execution order.
Record authorization from the instruction that applies to each task. Later
maintenance does not establish authorization for earlier Git actions.
