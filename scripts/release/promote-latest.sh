#!/usr/bin/env bash
# Gives the image of a published release its version, and the newest one the channel `latest`:
# `vX.Y.Z` never moves, so no image carries it as long as the release can fail. images.yml
# pushes the image under its commit (`sha-<commit>`); scripts/release/latest-image.ts says
# which release is published. Run at both ends of a release, under one lock
# (`promote-ulsp-latest`): images.yml once the image is pushed, release.yml once the release
# is published. Whichever finishes last finds both done and promotes; the other skips here.
# Nothing waits.
#
# Needs GH_TOKEN (contents: read, actions: read), GITHUB_REPOSITORY, GITHUB_REPOSITORY_OWNER,
# and a docker login to ghcr.io that may push.
set -euo pipefail

image="ghcr.io/${GITHUB_REPOSITORY_OWNER,,}/ulsp"

# Is there such an image? No only when the registry says so; any other failure (a 5xx, a
# timeout, a refused login) fails this job to be re-run: when this is the last of the two
# promotions, nothing else would ever place these tags.
present() {
  local said
  if said="$(docker buildx imagetools inspect "$1" 2>&1 > /dev/null)"; then return 0; fi
  if grep -qiE ': not found$|manifest unknown' <<< "$said"; then return 1; fi
  echo "::error::cannot ask the registry for $1, so its release got no tag: $said. Re-run this job."
  exit 1
}

# One line per release: its tag, its commit, and `latest` on the newest.
placements="$(bun run scripts/release/latest-image.ts)"
if [ -z "$placements" ]; then
  echo "::notice::no stable release is published by release.yml yet: no tag to place."
  exit 0
fi
mapfile -t releases <<< "$placements"
for release in "${releases[@]}"; do
  read -r tag commit latest <<< "$release"
  source="$image:$tag"
  names=()
  if ! present "$source"; then
    source="$image:sha-$commit"
    if ! present "$source"; then
      echo "::notice::$tag has no image yet: its images.yml run places its tags when it pushes one."
      continue
    fi
    names+=(-t "$image:$tag")
  fi
  if [ "$latest" = latest ]; then names+=(-t "$image:latest"); fi
  if [ "${#names[@]}" -eq 0 ]; then continue; fi
  docker/smoke.sh "$source" "${tag#v}"
  docker buildx imagetools create "${names[@]}" "$source"
  echo "::notice::${names[*]} -> $source"
done
