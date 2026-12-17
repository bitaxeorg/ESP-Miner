# Releasing ESP-Miner

Releases are driven by pushing a `vX.Y.Z*` tag after committing the release notes under `doc/release-notes/`.

## 1. Prepare release notes

Create `doc/release-notes/vX.Y.Z.md` named after the **target stable version**, even for betas and release candidates (for example, `v2.16.0rc0`, `v2.16.0rc1`, and `v2.16.0` all use `doc/release-notes/v2.16.0.md`).

You can seed a draft from GitHub's auto-generated notes with `Co-authored-by:` credits (and any first-time co-authors) resolved automatically:

```bash
python3 tools/generate_release_notes.py v2.16.0 --previous v2.15.0 -o doc/release-notes/v2.16.0.md
```

Edit the file to:
- Add a pre-release `[!WARNING]` callout at the top for betas and RCs.
- Keep `### Notables` focused on changes that can negatively impact or surprise users (breaking changes, new defaults, hardware safety stops, etc.).
- Group the PR entries by category while keeping the original lines, authors, links, `New Contributors`, and `Full Changelog` intact.

Open a PR and merge it into `master`.

## 2. Tag and push

Pull the merged `master`, tag it, and push the tag:

```bash
git checkout master
git pull upstream master
git tag v2.16.0rc0
git push upstream v2.16.0rc0
```

Tag classification and builds are automatic in `.github/workflows/release.yml` (both stable and pre-release tags build `esp-miner.bin`, `esp-miner.bin.sha256`, and all per-board factory images and upload them to the draft release):
- Exact `vMAJOR.MINOR.PATCH` (e.g. `v2.16.0`) creates a **stable** draft release.
- Anything else starting with `vMAJOR.MINOR.PATCH` (e.g. `v2.16.0rc0`, `v2.16.0b1`, `v2.16.0-alpha.1`) creates a **pre-release** draft and strips the suffix to look up `doc/release-notes/vMAJOR.MINOR.PATCH.md`.
- If the expected release notes file is missing, the workflow fails before starting any builds.

## 3. Review and publish

Once the `Build & Draft Release` workflow finishes, review the draft release on GitHub (notes, `esp-miner.bin`, `esp-miner.bin.sha256`, and the factory images) and click **Publish release**.

- Publishing a **stable** release triggers `.github/workflows/release-r2.yml`, which downloads `esp-miner-factory-*.bin` from the release and uploads them to Cloudflare R2 (`r2:esp-miner/<tag>/`).
- Publishing a **pre-release** does not upload to Cloudflare R2.

## 4. Follow-up RCs and final release

Do not rename the notes file between RCs. Edit `doc/release-notes/vX.Y.Z.md` in place, remove the pre-release warning block before the final stable tag, merge the PR, and push the next tag.

## 5. Recovering from a bad draft

Because releases start as drafts, nothing is visible to users or uploaded to R2 until you publish:
- **Transient CI failure:** Re-run the failed job(s) in GitHub Actions.
- **Minor typo in notes:** Edit the draft body directly on GitHub before publishing, then update `doc/release-notes/vX.Y.Z.md` in a follow-up PR.
- **Code or build fix needed:** Delete the draft release on GitHub, delete the remote and local tag, merge the fix, and tag again:

```bash
git push upstream :refs/tags/v2.16.0rc0
git tag -d v2.16.0rc0
```
