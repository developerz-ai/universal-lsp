#!/bin/sh
# Install ulsp from a GitHub release into a directory you own. No sudo, ever.
#
#   curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh
#   sh install.sh [--version vX.Y.Z] [--prefix DIR] [--base-url URL]
#
# --version   a release tag (default: the latest release)
# --prefix    installs $prefix/bin/ulsp (default: $HOME/.local)
# --base-url  where releases live (default: the GitHub releases page; env
#             ULSP_INSTALL_BASE_URL does the same). Latest is
#             $base/latest/download/<asset>, a pinned tag $base/download/<tag>/<asset>.
#
# The contract, each step refusing on failure: the tarball's sha256 must match its
# line in SHA256SUMS; when `minisign` is on PATH, SHA256SUMS must also carry a
# valid signature by the release key below (packaging/minisign.pub, asserted equal
# by scripts/install/install.test.ts); the binary is copied beside the target and
# renamed over it, so an interrupted install never leaves half a file.
set -eu

MINISIGN_PUBKEY='RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB'

version=''
prefix="${HOME:?HOME is unset; pass --prefix DIR}/.local"
base_url="${ULSP_INSTALL_BASE_URL:-https://github.com/developerz-ai/universal-lsp/releases}"

die() {
  echo "install.sh: $*" >&2
  exit 1
}

need_value() {
  if [ $# -lt 2 ] || [ -z "$2" ]; then die "$1 needs a value"; fi
}

while [ $# -gt 0 ]; do
  case "$1" in
    --version) need_value "$@"; version="$2"; shift 2 ;;
    --prefix) need_value "$@"; prefix="$2"; shift 2 ;;
    --base-url) need_value "$@"; base_url="$2"; shift 2 ;;
    -h | --help) echo "usage: install.sh [--version vX.Y.Z] [--prefix DIR] [--base-url URL]"; exit 0 ;;
    *) die "unknown argument '$1' (expected --version, --prefix or --base-url)" ;;
  esac
done

case "$(uname -s)" in
  Linux) os=linux ;;
  Darwin) os=darwin ;;
  *) die "unsupported OS '$(uname -s)': releases exist for Linux and macOS here; on Windows use install.ps1" ;;
esac
case "$(uname -m)" in
  x86_64 | amd64) arch=x64 ;;
  aarch64 | arm64) arch=arm64 ;;
  *) die "unsupported CPU '$(uname -m)': releases exist for x86_64 and arm64" ;;
esac
# An x86_64 shell under Rosetta on Apple silicon: install the native binary.
if [ "$os" = darwin ] && [ "$arch" = x64 ] && [ "$(sysctl -n sysctl.proc_translated 2>/dev/null || echo 0)" = 1 ]; then
  arch=arm64
fi
target="$os-$arch"
asset="ulsp-$target.tar.gz"

base_url="${base_url%/}"
case "$version" in
  '') url="$base_url/latest/download" ;;
  v*) url="$base_url/download/$version" ;;
  *) version="v$version"; url="$base_url/download/$version" ;;
esac

if command -v curl >/dev/null 2>&1; then
  fetch() { curl -fsSL --retry 3 -o "$2" "$1"; }
elif command -v wget >/dev/null 2>&1; then
  fetch() { wget -q -O "$2" "$1"; }
else
  die "neither curl nor wget is installed; install one and re-run"
fi

if command -v sha256sum >/dev/null 2>&1; then
  sha256() { sha256sum "$1" | cut -d' ' -f1; }
elif command -v shasum >/dev/null 2>&1; then
  sha256() { shasum -a 256 "$1" | cut -d' ' -f1; }
else
  die "neither sha256sum nor shasum is installed; cannot verify the download"
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT INT TERM

echo "install.sh: downloading $asset (${version:-latest}) from $url"
fetch "$url/$asset" "$tmp/$asset" || die "download failed: $url/$asset"
fetch "$url/SHA256SUMS" "$tmp/SHA256SUMS" || die "download failed: $url/SHA256SUMS"

if command -v minisign >/dev/null 2>&1; then
  fetch "$url/SHA256SUMS.minisig" "$tmp/SHA256SUMS.minisig" ||
    die "download failed: $url/SHA256SUMS.minisig (minisign is installed, so the signature is required)"
  minisign -Vq -P "$MINISIGN_PUBKEY" -m "$tmp/SHA256SUMS" -x "$tmp/SHA256SUMS.minisig" ||
    die "SHA256SUMS is not signed by the ulsp release key; refusing to install"
fi

expected="$(awk -v f="$asset" '$2 == f || $2 == "*" f { print $1; exit }' "$tmp/SHA256SUMS")"
[ -n "$expected" ] || die "SHA256SUMS has no line for $asset; refusing to install"
actual="$(sha256 "$tmp/$asset")"
[ "$expected" = "$actual" ] ||
  die "checksum mismatch for $asset: SHA256SUMS says $expected, the download is $actual; refusing to install"

mkdir "$tmp/x"
tar -xzf "$tmp/$asset" -C "$tmp/x" --strip-components=1 || die "could not extract $asset"
[ -s "$tmp/x/bin/ulsp" ] || die "$asset holds no bin/ulsp; the release is malformed"

bindir="$prefix/bin"
mkdir -p "$bindir" || die "cannot create $bindir; pass --prefix to a directory you own"
cp "$tmp/x/bin/ulsp" "$bindir/.ulsp.new"
chmod 755 "$bindir/.ulsp.new"
mv -f "$bindir/.ulsp.new" "$bindir/ulsp"

echo "install.sh: installed $("$bindir/ulsp" --version) to $bindir/ulsp"
case ":${PATH:-}:" in
  *":$bindir:"*) ;;
  *) echo "install.sh: $bindir is not on PATH; add it: export PATH=\"$bindir:\$PATH\"" ;;
esac
