#!/usr/bin/env bash
# Install CI's Ubuntu packages, from cached .debs when the job restored them.
#
#   CACHED=<cache-hit> scripts/ci/apt-install.sh <deb-dir> <package>...
#
# <deb-dir> is what the job caches, one per runner image: what a package still
# needs depends on what the image holds. Keep it outside the checkout — every .deb
# in it is installed as root, so no file a commit can add may land there.
#
# A runner image sometimes boots without its Ubuntu sources: `apt-get update` then
# exits 0 having read none of them, and the install fails as if the package did not
# exist (#192: two red Micro gates that had measured nothing). A cache hit needs no
# network at all; a miss says which of the two happened.
set -euo pipefail

debs="${1:?usage: apt-install.sh <deb-dir> <package>...}"
shift
[ $# -gt 0 ] || { echo "usage: apt-install.sh <deb-dir> <package>..." >&2; exit 2; }

if [ "${CACHED:-}" = 'true' ]; then
  # Saved before a package joined this job's list, the archive installs and still lacks it.
  if sudo dpkg --install "$debs"/*.deb && dpkg --status "$@" > /dev/null; then exit 0; fi
  # A cache miss must install, never pass or fail on a stale archive.
  echo "::warning::the cached .debs did not install every package; falling back to apt"
fi

mkdir -p "$debs"
sudo apt-get update
unknown=()
for package in "$@"; do
  apt-cache show "$package" > /dev/null 2>&1 || unknown+=("$package")
done
if [ ${#unknown[@]} -gt 0 ]; then
  echo "::error::apt-get update succeeded but the index has no ${unknown[*]}: this runner" \
    "(image ${ImageOS:-unknown} ${ImageVersion:-unknown}) has no Ubuntu archive among its apt" \
    "sources. A runner fault, not a verdict on the change."
  ls -la /etc/apt/sources.list.d /etc/apt/apt-mirrors.txt || true
  exit 100
fi
sudo apt-get install -y --fix-broken -o Dir::Cache::archives="$debs" \
  -o APT::Keep-Downloaded-Packages=true "$@"
sudo rm -rf "$debs/partial" "$debs/lock"
sudo chown -R "$(id -u)" "$debs"
