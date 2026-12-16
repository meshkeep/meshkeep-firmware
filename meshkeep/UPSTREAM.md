# Tracking upstream

Upstream is [meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore) only. Never use meshcore.co.uk or software derived from it. The policy is [ADR 0007](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/adr/0007-firmware-fork-policy.md): the fork never changes on-air formats, and Meshkeep code stays under `meshkeep/` so merges stay easy.

Branches: `upstream` mirrors meshcore-dev `main`. `main` is ours: upstream plus `meshkeep/`, the Meshkeep workflow and small patches.

## Taking a release

Upstream publishes tags `companion-vX.Y.Z`, `repeater-vX.Y.Z` and `room-server-vX.Y.Z` at the same commit. Merge the companion tag.

1. Run `meshkeep/scripts/upstream-merge.sh companion-vX.Y.Z` from a clean checkout. It adds a `meshcore` remote if missing, fetches tags, fast-forwards the `upstream` branch to upstream `main`, merges the tag into `upstream-merge/companion-vX.Y.Z` (cut from `main`) and pushes it. Use `--no-push` to try it locally. If the tag is already in `main` it says so and stops.
2. If it reports conflicts, resolve them in that worktree, `git commit`, `git push -u origin upstream-merge/companion-vX.Y.Z`. Keep upstream behaviour: take upstream's side unless the change is a Meshkeep patch outside `meshkeep/`, and then re-apply the patch on top of upstream's new code. A conflict in `meshkeep/` is ours to resolve. Do not edit upstream files to make Meshkeep code fit; move the code instead.
3. Open a PR against `main` and let the `meshkeep` workflow build every env (run it with `workflow_dispatch` on the branch).
4. Run the compatibility test in `meshkeep/COMPAT.md` (added by meshkeep-spec#68; stock repeaters and companions, byte-compared packets). It gates the release.
5. Merge, then tag `meshkeep-vX.Y.Z-upstream-X.Y.Z` on `main`.

Upstream release tags pushed to this fork also fire upstream's own release workflows. Those are untouched.

## Rechecking the firmware facts

The spec's [firmware facts](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/firmware-facts.md) are pinned to an upstream commit. After each merge:

1. Diff the pinned commit against the new tag for the files the facts cite: `git diff <pinned> <tag> -- src/Packet.h src/Packet.cpp src/Mesh.cpp src/Dispatcher.cpp src/Dispatcher.h src/Utils.cpp src/MeshCore.h src/helpers examples/companion_radio examples/simple_repeater`. The pinned commit is in the first paragraph of the facts page.
2. For each fact whose cited lines changed, read the new code and confirm or correct the fact. Line numbers moving is not a change in behaviour; a changed condition is.
3. Check the numbers by grep: `MAX_PACKET_PAYLOAD` and `MAX_GROUP_DATA_LENGTH` in `src/MeshCore.h`, `MAX_FRAME_SIZE` in `src/helpers/BaseSerialInterface.h`, `MAX_PACKET_HASHES` in `src/helpers/SimpleMeshTables.h`, `MAX_GROUP_CHANNELS` and the offline queue size in `examples/companion_radio`, and the airtime budget in `Dispatcher.cpp`.
4. Open a PR in meshkeep-spec that moves the pin to the new commit and re-links every line. A fact that no longer holds gets a PR of its own, because designs may depend on it.
