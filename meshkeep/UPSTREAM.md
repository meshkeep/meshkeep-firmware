# Tracking upstream

Upstream is [meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore) only. Never use meshcore.co.uk or software derived from it. The policy is [ADR 0007](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/adr/0007-firmware-fork-policy.md): the fork never changes on-air formats, and Meshkeep code stays under `meshkeep/` so merges stay easy.

Branches: `upstream` mirrors meshcore-dev `main`. `main` is ours: upstream plus `meshkeep/` and the files below.

## Files outside `meshkeep/`

These are the only differences from upstream outside `meshkeep/`. Check with `git diff --stat $(git merge-base origin/upstream origin/main) origin/main -- . ':!meshkeep'`; anything else is a mistake to undo.

| File | Change |
|---|---|
| `README.md` | upstream's intro replaced by a Meshkeep section; the rest unchanged |
| `.gitmodules` | the `meshkeep/core` submodule |
| `.github/workflows/meshkeep.yml` | new: Meshkeep builds |
| `.github/workflows/meshkeep-release.yml` | new: Meshkeep releases ([RELEASE.md](RELEASE.md)) |
| `examples/simple_repeater/MyMesh.h` | `handleCommand` made `virtual`, so the depot takes `wifi on` and `wifi off` over remote admin |

Bench images need no upstream file change; the stock companion bench recipe keeps its source change as a patch under `meshkeep/bench/`, applied at build time.

The depot changes one word of upstream source (the table above): `meshkeep/depot/main.cpp` is a marked copy of the repeater's `main.cpp`, and the probe envs wrap `setup` at link time. The companion keeps upstream's companion files untouched too: `meshkeep/companion/main.cpp` is a marked copy of `examples/companion_radio/main.cpp`, whose changes are the mesh object (`MkCompanionMesh`), one `MkSerialTap` round each interface and the `mk_companion_begin` and `mk_companion_loop` calls. `meshkeep/scripts/check-companion-main.sh` fails unless every changed line is marked `Meshkeep:`.

## Taking a release

Upstream publishes tags `companion-vX.Y.Z`, `repeater-vX.Y.Z` and `room-server-vX.Y.Z` at the same commit. Merge the companion tag.

1. Run `meshkeep/scripts/upstream-merge.sh companion-vX.Y.Z` from a clean checkout. It adds a `meshcore` remote if missing, fetches tags, fast-forwards the `upstream` branch to upstream `main`, merges the tag into `upstream-merge/companion-vX.Y.Z` (cut from `main`) and pushes it. Use `--no-push` to try it locally. If the tag is already in `main` it says so and stops.
2. If it reports conflicts, resolve them in the checkout the script left on that branch, `git commit`, `git push -u origin upstream-merge/companion-vX.Y.Z`. Keep upstream behaviour: take upstream's side unless the change is a Meshkeep patch outside `meshkeep/`, and then re-apply the patch on top of upstream's new code. A conflict in `meshkeep/` is ours to resolve. Do not edit upstream files to make Meshkeep code fit; move the code instead.
3. Open a PR against `main` and let the `meshkeep` workflow build every env and run the unit tests (run it with `workflow_dispatch` on the branch).
4. Bring `meshkeep/depot/main.cpp` up to date: it is a copy of `examples/simple_repeater/main.cpp` with every Meshkeep change marked `Meshkeep:`. Diff upstream's file between the old and new tag (`git diff <old-tag> <tag> -- examples/simple_repeater/main.cpp`) and apply the same change to the copy, keeping upstream's formatting. Also check that `MyMesh` (`examples/simple_repeater/MyMesh.h`) still has the `logRxRaw`, `logTx` and `logTxFail` overrides that `DepotMesh` overrides in turn and a `virtual` `handleCommand` (the row above), and that `Dispatcher` still offers `obtainNewPacket`, `tryParsePacket`, `sendPacket` and the outbound queue calls `DepotMesh::feedDepot` uses. The ESP32 depot envs in `meshkeep/platformio.ini` copy the `lib_deps` of upstream's repeater envs without `${esp32_ota.lib_deps}`: diff those envs too, and copy any library upstream adds. Do the same for `meshkeep/companion/main.cpp`, the marked copy of `examples/companion_radio/main.cpp`: diff that file between the old and new tag, apply the same change keeping upstream's formatting, check that `MyMesh` (`examples/companion_radio/MyMesh.h`) still offers the `logRxRaw`, `logTx` and `logTxFail` overrides and the `begin` and interface registration calls `MkCompanionMesh` and the taps hook into, and run `meshkeep/scripts/check-companion-main.sh`. The companion envs in `meshkeep/platformio.ini` copy upstream's companion env flags; diff those too.
5. Run the compatibility test in `meshkeep/COMPAT.md` (added by meshkeep-spec#68; stock repeaters and companions, byte-compared packets). It gates the release.
6. Merge, then tag `meshkeep-vX.Y.Z-upstream-X.Y.Z` on `main`.
7. The tag triggers the release build: see [RELEASE.md](RELEASE.md).

Upstream's release, pages, stale-bot and pull-request workflows are disabled in this repo's settings (the files are untouched, so merges stay clean). Never push upstream tags to this fork and never re-enable those workflows: they would publish releases and a docs site from the fork. Only the `meshkeep` and `meshkeep-release` workflows run. A `meshkeep-vX.Y.Z-upstream-A.B.C` tag builds firmware labelled `vX.Y.Z-upstream-A.B.C`.

## Rechecking the firmware facts

The spec's [firmware facts](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/firmware-facts.md) are pinned to an upstream commit. After each merge:

1. Diff the pinned commit against the new tag for the files the facts page cites. The pinned commit and the file list come from the page itself:
   ```
   gh api repos/meshkeep/meshkeep-spec/contents/docs/firmware-facts.md -H 'Accept: application/vnd.github.raw' > /tmp/facts.md
   pin=$(grep -oE 'tree/[0-9a-f]{40}' /tmp/facts.md | head -1 | cut -d/ -f2)
   paths=$(grep -oE 'blob/[0-9a-f]{40}/[^)#" ]+' /tmp/facts.md | sed -E 's|blob/[0-9a-f]+/||; s|#.*||' | sort -u)
   git diff "$pin" <tag> -- $paths
   ```
2. For each fact whose cited lines changed, read the new code and confirm or correct the fact. Line numbers moving is not a change in behaviour; a changed condition is.
3. Check the numbers by grep: `MAX_PACKET_PAYLOAD` and `MAX_GROUP_DATA_LENGTH` in `src/MeshCore.h`, `MAX_FRAME_SIZE` in `src/helpers/BaseSerialInterface.h`, `MAX_PACKET_HASHES` in `src/helpers/SimpleMeshTables.h`, `MAX_GROUP_CHANNELS` and the offline queue size in `examples/companion_radio`, and the airtime budget in `Dispatcher.cpp`.
4. Open a PR in meshkeep-spec that moves the pin to the new commit and re-links every line. A fact that no longer holds gets a PR of its own, because designs may depend on it.
