---
name: test-build
description: Make and publish a test build of DTS Enabler for a tester, from a feature or fix branch, as a GitHub pre-release that stays apart from the releases on main. Also covers starting that branch and merging it once the tester confirms. Use when a change needs somebody's TV before it can be released. Triggers - "test build", "test version", "build it for the tester", "publish the test build", "pre-release", "they confirmed it works, merge it". For a real release use release-webos25.
---

# Publish a test build

What goes on a branch, how branches are named and what happens after the test:
[`.claude/rules/branches.md`](../../rules/branches.md).

Pushing, publishing and posting each need the user's yes. Ask once, with the tag and the text.

## 1. Get the branch ready

In the branch's worktree:

- `git merge main`
- Run what a release runs: the app tests, the `check-*` scripts in `webos25/restore/`, and
  `src/test/run-tests.sh` when C code or a binary changed.
- `git status` is clean.

## 2. Pick the number

```sh
gh release list --limit 100 | grep -oE '[0-9]+\.[0-9]+\.9[0-9]{2}' | sort -V | tail -1
```

The next one after that, with `X.Y` from `main`. Nothing there yet: `X.Y.901`.

## 3. Make the test commit, beside the branch

The version and the What's new entry belong to the test build only, so they go in a commit that
the branch doesn't have:

```sh
git switch --detach
# set X.Y.9NN in webos25/app/appinfo.json and webos25/app/service/package.json,
# and add its entry at the top of webos25/app/js/whats-new.js
sh webos25/restore/check-app-version.sh webos25-X.Y.9NN
git commit -m "Test build X.Y.9NN: <what it tests>" -- webos25/app/appinfo.json \
  webos25/app/service/package.json webos25/app/js/whats-new.js
git tag test-<topic>-<N>
```

Package it here: "Package the `.ipk` locally" in [`RELEASING.md`](../../../RELEASING.md). Check that
the `.ipk` holds the files the change needs. Then `git switch` back to the branch.

## 4. Publish it, after the yes

```sh
git push origin <branch> test-<topic>-<N>
gh release create test-<topic>-<N> <the .ipk> --prerelease --latest=false --verify-tag \
  --title "Test: DTS Enabler X.Y.9NN, <what it tests>" --notes-file <notes>
```

- `--latest=false` and `--prerelease` matter: the app's update check reads the latest release.
- The tag must not start with `webos25-` or `v`, which start the release workflow.
- Notes: "Test only, not an app release", which TVs it's for, what to try, "start with a low volume"
  when sound can go wrong, the install command and how to go back.

  ```sh
  luna-send -i luna://org.webosbrew.hbchannel.service/install '{"ipkUrl":"https://github.com/josippapez/dts_restore_plus/releases/download/<tag>/<file>.ipk","ipkHash":"<sha256>"}'
  ```

  To go back: press **Turn off**, remove the app and install the current version from Homebrew Channel. That also resets the app's settings.
- End the notes with `<!-- tvs: w25 -->`, which puts the build in the app's **Test versions** list on
  those TVs. The names are what `kind` in `webos25/app/js/view.js` returns: `w25` (webOS 25 and 26),
  `c1`, `c2`, `cx`, `native` (LG's own DTS works, like the C9), `none` (no profile yet). Several go with spaces:
  `<!-- tvs: c1 cx -->`. The app shows the part of the title after the number, and the first
  paragraph of the notes without its "Test only" sentence, so that paragraph has to make sense alone:
  which TVs, and which problem it's for.
- Does it replace an earlier test build? Take that line out of the earlier one's notes
  (`gh release edit <tag> --notes-file <notes>`), so the app lists one build per change.
- Download the published `.ipk` once and compare its SHA-256 with the one in the notes.

## 5. Tell the tester

One short message where they asked: the link, what to press, what to play, and what to report.
Say that no TV of theirs has run it yet, if that's so.

## 6. After the result

Works: follow "When a tester confirms it" in the rule. Doesn't: fix it on the branch and start again
at step 1 with the next number.
