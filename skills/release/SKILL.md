---
name: release
description: Release a new version of irodori-cpu. Covers what must be true before it, choosing the version, raising it in CMakeLists.txt, the tag that builds and publishes the Linux x64 archive and SHA256SUMS, and checking the published release on a Linux machine as a new user meets it, `update` from the previous release included. Use when asked to release, publish, cut or tag a version, bump the version, or check that install.sh or `update` works (リリース、バージョンを上げる、タグを打つ、公開、インストールを確かめる、update を試す). Not for measuring or speeding up (speed-up) or for rewriting the README or docs (docs).
---

# Releasing irodori-cpu

A release is the archive CI builds from a tag `v<version>`. `install.sh` installs the latest one, and `irodori-cpu
update` runs the install.sh of the latest tag, so a published tag is what every user's next install or update gets.
**Never delete, move or re-push a published tag or release**: an installed irodori-cpu compares its version with the
latest tag, and a moved tag would install other code under the same version.

## 1. Before the release

- Everything the release carries is on main and main's CI is green (`gh run list --branch main --limit 1`).
- Read what changed: `git log --oneline v<previous>..main`.
- A change to the computation (a kernel, a stage, the sampler) has passed the checks against the official dumps and
  `kernels-check` on the development machine (speed-up skill).
- A number the README or docs give that the changes move has been measured again (speed-up skill) and replaced (docs
  skill).

## 2. The version

- It is written once, in CMakeLists.txt: `project(irodori-cpu VERSION X.Y.Z ...)`. `irodori-cpu --version` reports
  it, and CI's release job refuses a tag that names another version.
- Semantic Versioning. While it is 0.x, a change a user or a program must adapt to (a command's arguments, the
  worker's protocol or errors, the voice file, the model files it reads) raises the minor version; anything else raises
  the patch.
- Raise it in one commit on main, with nothing else in it: `Release X.Y.Z`, and a body listing what the release brings
  in a few lines. Push it and wait for its CI.

## 3. Tag and publish

```sh
git fetch origin && git tag vX.Y.Z origin/main && git push origin vX.Y.Z
gh run watch "$(gh run list --branch vX.Y.Z --limit 1 --json databaseId --jq '.[0].databaseId')" --exit-status
gh release view vX.Y.Z
```

The release lists `irodori-cpu-X.Y.Z-linux-x64.tar.gz` and `SHA256SUMS`. If the run fails, fix the cause on main and
release the next patch version; do not move the tag.

## 4. Check what was published

Run `scripts/install-check.sh` (beside this file) on a Linux x86-64 machine with AVX-512, VNNI and BF16, such as the
development machine AGENTS.md describes. Copy it there with a reference recording, and run it twice:

```sh
bash install-check.sh ref.wav --expect X.Y.Z                  # a new user: curl | sh, pull, voice, say, worker
bash install-check.sh ref.wav --expect X.Y.Z --from <previous> # an existing user: update moves the previous release
```

Each run installs into an empty, temporary home folder and prints a line per check; its exit status is the number of
checks that failed. Add `--fresh-models` once in a while to fetch the model as a new user does (1.65 GB). The first
release has no previous one, so the `--from` run waits for the second.

A cloud machine is stopped when the checks end, whatever they found.

## 5. After it

- If a check failed, say which and how, and fix it in the next patch release.
- Tell the user the release's URL, what it brings, and the checks' results.
