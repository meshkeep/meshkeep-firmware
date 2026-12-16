#!/usr/bin/env bash
# Merge a meshcore-dev release tag (or any upstream ref) into a branch off main.
# Usage: meshkeep/scripts/upstream-merge.sh <tag> [--no-push]
# Env:   UPSTREAM_URL (default https://github.com/meshcore-dev/MeshCore), BASE_REF (default origin/main; only change for dry runs)
# The branch upstream-merge/<tag> is created in the current checkout; the script refuses to run if it already exists (delete it first).
# Exit:  0 merged cleanly (or nothing to merge), 1 conflicts (merge left in progress), 2 usage or setup error.
set -euo pipefail

UPSTREAM_URL="${UPSTREAM_URL:-https://github.com/meshcore-dev/MeshCore}"
REMOTE=meshcore
BASE_REF="${BASE_REF:-origin/main}"

tag="${1:-}"
push=1
if [ -z "$tag" ] || [ "$tag" = "-h" ] || [ "$tag" = "--help" ]; then
  echo "usage: $0 <tag> [--no-push]" >&2
  exit 2
fi
if [ "${2:-}" = "--no-push" ]; then push=0; elif [ -n "${2:-}" ]; then
  echo "usage: $0 <tag> [--no-push]" >&2
  exit 2
fi

cd "$(git rev-parse --show-toplevel)"

if [ -n "$(git status --porcelain)" ]; then
  echo "error: working tree not clean" >&2
  exit 2
fi

if ! git remote get-url "$REMOTE" >/dev/null 2>&1; then
  git remote add "$REMOTE" "$UPSTREAM_URL"
fi

echo "fetching origin and $REMOTE"
git fetch origin --quiet
git fetch "$REMOTE" --tags --quiet

if ! target=$(git rev-parse --verify --quiet "$tag^{commit}"); then
  echo "error: $tag not found in $REMOTE" >&2
  exit 2
fi
short=$(git rev-parse --short "$target")

if git merge-base --is-ancestor "$target" "$BASE_REF"; then
  echo "$tag ($short) is already in $BASE_REF; nothing to merge"
  exit 0
fi

branch="upstream-merge/$tag"
if git show-ref --verify --quiet "refs/heads/$branch"; then
  echo "error: branch $branch already exists; delete it first (git branch -D $branch)" >&2
  exit 2
fi

if [ "$push" = 1 ]; then
  # Keep the upstream mirror branch at meshcore-dev main (fast-forward only).
  if ! git push origin "refs/remotes/$REMOTE/main:refs/heads/upstream"; then
    echo "error: could not fast-forward origin/upstream to $REMOTE/main; upstream may have rewritten main, check by hand" >&2
    exit 2
  fi
fi

git checkout -B "$branch" "$BASE_REF" --quiet
echo "merging $tag ($short) into $branch"

msg="Merge upstream $tag into main"
if git merge --no-ff -q -m "$msg" "$target"; then
  echo "clean merge"
  git diff --stat "$BASE_REF"..HEAD | tail -1
  if [ "$push" = 1 ]; then
    git push -u origin "$branch"
    echo "pushed $branch; open a PR against main, run the compatibility test, then release"
  else
    echo "not pushed (--no-push)"
  fi
  exit 0
fi

echo
echo "conflicts:"
git diff --name-only --diff-filter=U | while read -r f; do
  case "$f" in
    meshkeep/*) echo "  ours      $f" ;;
    *)          echo "  upstream  $f" ;;
  esac
done
echo
echo "merge left in progress on $branch; resolve, git commit, then git push -u origin $branch"
echo "keep upstream behaviour; see meshkeep/UPSTREAM.md"
exit 1
