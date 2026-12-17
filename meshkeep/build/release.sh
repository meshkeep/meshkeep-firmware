#!/usr/bin/env bash
# Release packaging for the meshkeep-release workflow.
#
#   release.sh build <env> <esp32|nrf52> <version> <outdir>
#       Build one env from the repository root and copy its flashable images
#       to <outdir>, named <env>-<version>.<ext>.
#   release.sh bundle <artifacts-dir> <version> <outdir>
#       (<artifacts-dir>/rust-notices.txt is the cargo-about output.) Collect every image under <artifacts-dir> into <outdir>, add the
#       licence notices and SHA256SUMS.
set -euo pipefail

cmd=${1:-}
shift || true

case "$cmd" in
  build)
    env=$1 platform=$2 version=$3 out=$4
    commit=$(git rev-parse --short HEAD)
    label="${version}-${commit}"
    mkdir -p "$out"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS:-} -DMESHKEEP_RELEASE=1 -DFIRMWARE_BUILD_DATE='\"$(date '+%d-%b-%Y')\"' -DFIRMWARE_VERSION='\"${label}\"'"
    pio run -c meshkeep/platformio.ini -e "$env"
    b=.pio/build/$env
    name="${env}-${label}"
    case "$platform" in
      esp32) framework=arduinoespressif32 ;;
      nrf52) framework=arduinoadafruitnrf52 ;;
      *) echo "unknown platform: $platform" >&2; exit 2 ;;
    esac
    python3 -I meshkeep/build/notices.py collect "$env" "$out/licences-${env}.txt" "$framework"
    case "$platform" in
      esp32)
        pio run -c meshkeep/platformio.ini -t mergebin -e "$env"
        # Merged image: a fresh install at offset 0. Plain app image: an update.
        cp "$b/firmware-merged.bin" "$out/${name}-merged.bin"
        cp "$b/firmware.bin" "$out/${name}.bin"
        ;;
      nrf52)
        python3 bin/uf2conv/uf2conv.py "$b/firmware.hex" -c -o "$b/firmware.uf2" -f 0xADA52840
        cp "$b/firmware.uf2" "$out/${name}.uf2"
        cp "$b/firmware.zip" "$out/${name}.zip"
        ;;
      *)
        echo "unknown platform: $platform" >&2
        exit 2
        ;;
    esac
    ;;
  bundle)
    art=$1 version=$2 out=$3
    mkdir -p "$out"
    count=0
    while IFS= read -r f; do
      cp "$f" "$out/"
      count=$((count + 1))
    done < <(find "$art" -type f \( -name '*.uf2' -o -name '*.zip' -o -name '*.bin' \) | sort)
    python3 -I meshkeep/build/notices.py merge "$out/THIRD-PARTY-NOTICES.txt" $(find "$art" -type f -name 'licences-*.txt' | sort)
    if [ -f "$art/rust-notices.txt" ]; then
      { echo; cat "$art/rust-notices.txt"; } >> "$out/THIRD-PARTY-NOTICES.txt"
    else
      echo "rust-notices.txt missing" >&2
      exit 1
    fi
    if [ "$count" -eq 0 ]; then
      echo "no images found under $art" >&2
      exit 1
    fi
    here=$(dirname "$0")/../release
    cp "$here/NOTICE.txt" "$here/Apache-2.0.txt" "$here/LGPL-2.1.txt" "$out/"
    cp license.txt "$out/LICENSE-meshcore-MIT.txt"
    cp meshkeep/core/LICENSE "$out/LICENSE-meshkeep-core-MIT.txt"
    (cd "$out" && find . -maxdepth 1 -type f ! -name SHA256SUMS | sed 's|^\./||' | sort | xargs sha256sum > SHA256SUMS)
    echo "bundled $count images for $version"
    ;;
  *)
    echo "usage: release.sh build <env> <esp32|nrf52> <version> <outdir> | bundle <artifacts-dir> <version> <outdir>" >&2
    exit 2
    ;;
esac
