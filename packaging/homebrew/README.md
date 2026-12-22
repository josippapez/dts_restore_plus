# Publishing to the webOS Homebrew Channel

The Homebrew Channel (HBC) uses a **two-file model**:

1. A **manifest JSON** hosted on our GitHub release
   (`io.github.josippapez.dtsenabler.manifest.json`) — carries the version, `ipkUrl`
   (bare filename, resolved against the manifest URL), and the ipk `sha256`. This
   is **generated and uploaded automatically by the release workflow**
   (`.github/workflows/release.yml`) on every tag.
2. A **registry YAML** (`io.github.josippapez.dtsenabler.yml`, this folder) submitted to
   the official [`webosbrew/apps-repo`](https://github.com/webosbrew/apps-repo) —
   points at the manifest of our latest release
   (`…/releases/latest/download/io.github.josippapez.dtsenabler.manifest.json`), so the listing
   itself does not change with a release.

## Option A: official listing (not merged yet)

The request to list the app is open:
[webosbrew/apps-repo #206](https://github.com/webosbrew/apps-repo/pull/206). Once it is merged,
"DTS Enabler" shows up in the Homebrew Channel for everyone. If you change the listing in this
folder, that request does not follow by itself.

## Option B: self-hosted repository (live)

A ready-to-use repository is published via GitHub Pages from this fork's
`gh-pages` branch:

> **Repository URL:** `https://josippapez.github.io/dts_restore_plus/api/apps.json`

In the Homebrew Channel: **Settings → Add repository →** paste that URL. "DTS
Enabler" then appears in the list and installs (the `.ipk` is pulled from the
GitHub release and sha256-verified).

## Updating

Cut a new release (see [`RELEASING.md`](../../RELEASING.md#cut-a-release)). The workflow builds the
`.ipk`, writes the manifest with the new version and hash, and uploads both to the release. Its
`publish-repo` job then regenerates the self-hosted repository on `gh-pages` from the listing in
this folder.

HBC reads the version from the copy of the manifest inside `apps.json`. If `publish-repo` fails,
HBC keeps offering the previous version: re-run that job from the Actions tab.
