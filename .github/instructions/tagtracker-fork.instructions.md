---
applyTo: ".github/**,tools/**"
description: "When performing a code review on CI workflows, CI scripts or CI tests, account for TagTracker being a QGroundControl fork that runs only its own small set of workflows."
---

# TagTracker Fork CI

TagTracker is a fork of QGroundControl. Upstream changes arrive through periodic merge PRs from
`mavlink/qgroundcontrol` master.

The fork's CI is only these workflows in `.github/workflows/`:

- `android.yml`
- `macos.yml`
- `unit-tests.yml`
- `docs.yml`
- `stale.yml`

All other upstream workflows are deliberately deleted. Upstream's CI tooling (`.github/actions/`,
`.github/scripts/`, `tools/ci/`) and its CI contract tests (`tools/tests/ci/`) are still carried
along by the merges to keep them conflict-free, but no fork workflow runs those Python tests.

When reviewing:

- Do not flag CI contract tests or CI scripts that reference workflows, jobs or steps the fork does
  not have (for example `linux.yml`, `windows.yml`, `ios.yml`, or upstream-only steps in
  `android.yml`/`macos.yml`). These mismatches are expected.
- Do not suggest restoring deleted upstream workflows.
- Do flag changes that break the fork's own workflows listed above, such as a composite action input
  they pass that no longer exists, or a removed action they still use.
