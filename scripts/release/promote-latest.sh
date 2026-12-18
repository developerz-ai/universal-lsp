#!/usr/bin/env bash
# Moves the image channel `latest` to the newest release release.yml published
# (scripts/release/latest-image.ts). Run at both ends of a release, under one lock
# (`promote-ulsp-latest`): images.yml once the image is pushed, release.yml once the release
# is published. Whichever finishes last finds both done and promotes; the other skips here.
# Nothing waits.
#
# Needs GH_TOKEN (contents: read, actions: read), GITHUB_REPOSITORY, GITHUB_REPOSITORY_OWNER,
# and a docker login to ghcr.io that may push.
set -euo pipefail

image="ghcr.io/${GITHUB_REPOSITORY_OWNER,,}/ulsp"
newest="$(bun run scripts/release/latest-image.ts)"
if [ -z "$newest" ]; then
  echo "::notice::no stable release is published by release.yml yet: latest stays."
  exit 0
fi
if ! docker buildx imagetools inspect "$image:$newest" > /dev/null; then
  echo "::notice::$newest has no image yet: its images.yml run moves latest when it pushes one."
  exit 0
fi
docker/smoke.sh "$image:$newest" "${newest#v}"
docker buildx imagetools create -t "$image:latest" "$image:$newest"
echo "::notice::latest -> $image:$newest"
