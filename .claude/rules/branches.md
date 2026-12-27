# Rule: main is always ready to release

**Applies to:** every change in this repo.

`main` is the trunk. A release may be tagged from it at any moment, so a change that still has to
prove itself waits on a branch, and testers get it as a test build.

## Main or a branch?

Commit to `main` when nobody has to try it first:

- docs, texts, a tested TV added to the list
- a fix or feature that has run on a real TV of each kind it changes
- code that no TV has to prove (app screens, checks, build scripts), with its tests passing

Everything else goes on a branch until a tester confirms it, also when it is off by default. If
nobody can test it, the user decides whether it goes to `main` as an experimental switch.

## Branches

- `feature/<topic>` for something new, `fix/<topic>` for a fix. One topic per branch, from `main`.
- Work in a worktree, so the main checkout stays on `main` for other sessions:
  `git worktree add ../worktrees/<topic> -b feature/<topic> main`. Making a local branch and
  worktree needs no question. Pushing does.
- Docs, tests and the binary with its source go on the branch with the change.
- **No version number and no What's new entry on a branch.** They would clash with other branches.
- When `main` moves, merge it into the branch before the next test build.

## Test builds

- Only from a branch, never from `main`, as a GitHub pre-release: the `test-build` skill.
- Their version is `X.Y.9NN` (2.121.901, 2.121.902): `X.Y` from `main`, and the next free number over
  all branches. The app then doesn't offer the tester a release without the change they test.

## When a tester confirms it

1. Merge `main` into the branch, run the tests, then merge the branch into `main`.
2. On `main`: say in the docs who tested it and on which TV, and add the What's new entry.
3. Raise MINOR for that release (2.121.x to 2.122.0), also for a fix. Only then does the app offer
   it to the testers on `X.Y.9NN`.
4. Remove the worktree and the branch. Keep the test pre-release.

If the test fails, fix it on the same branch and publish the next number. If the idea is dropped,
tell the user before the branch goes.
