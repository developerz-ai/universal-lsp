#!/usr/bin/env bash
# Install ccache on a macOS or Windows runner: neither image has it.
#
#   scripts/ci/ccache-install.sh <dir>     <dir>: new, outside the checkout
#
# A pinned release from the project's own page, verified by checksum: Chocolatey took 21 s and
# Homebrew updates itself first. On Linux ccache is an Ubuntu package (apt-install.sh).
set -euo pipefail

dir="${1:?usage: ccache-install.sh <dir>}"
version=4.14.3
case "${RUNNER_OS:-}" in
  macOS)
    name="ccache-$version-darwin"
    archive="$name.tar.gz"
    sha256=764dd2a8100ff83e6bbd7b9a1e2016cc401be34bee8a70ea99698186622c34d5
    ;;
  Windows)
    name="ccache-$version-windows-x86_64"
    archive="$name.zip"
    sha256=c845c3d65be81954c75659145a522a793a27586bf940c5dcfe18af33fa1a67dd
    ;;
  *)
    echo "ccache-install.sh: RUNNER_OS is '${RUNNER_OS:-}': only macOS and Windows runners need it" >&2
    exit 2
    ;;
esac

mkdir -p "$dir"
cd "$dir"
curl -sSfL --retry 3 -o "$archive" \
  "https://github.com/ccache/ccache/releases/download/v$version/$archive"
# macOS has the Perl one, Git for Windows the GNU one.
if command -v sha256sum > /dev/null; then sum=(sha256sum); else sum=(shasum -a 256); fi
echo "$sha256  $archive" | "${sum[@]}" -c -
case "$archive" in
  # Windows's own tar reads a zip. Git's bash has a GNU tar that does not, and no unzip.
  *.zip) "$(cygpath -u "$SYSTEMROOT")/System32/tar.exe" -xf "$archive" ;;
  *) tar -xzf "$archive" ;;
esac
"./$name/ccache" --version | head -n 1

# As the system itself writes a path: the runner puts it on PATH for the steps that follow.
if [ "$RUNNER_OS" = Windows ]; then installed="$(cygpath -w "$PWD/$name")"; else installed="$PWD/$name"; fi
echo "$installed" >> "$GITHUB_PATH"
