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
# by scripts/install/install.test.ts), for the tag asked for; the binary is copied beside the
# target, has to print its version there, and is renamed over it, so neither an interrupted
# install nor a machine too old for the release costs you the one that works.
set -eu

{ # One group, so a shell reads all of it before it runs any: a download cut short does nothing.

MINISIGN_PUBKEY='RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB'

version=''
prefix="${HOME:?HOME is unset; pass --prefix DIR}/.local"
base_url="${ULSP_INSTALL_BASE_URL:-https://github.com/developerz-ai/universal-lsp/releases}"

die() {
  echo "install.sh: $*" >&2
  exit 1
}

# The same for two names of one file: a link, a PATH entry spelt another way. Only the number is
# read, never the name after it.
# shellcheck disable=SC2012
file_id() { ls -Li "$1" | awk '{ print $1; exit }'; }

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
# The release binary's own minimum (CMakePresets.json, release-static).
macos_minimum=15
if [ "$os" = darwin ]; then
  macos="$(sw_vers -productVersion 2>/dev/null || echo unknown)"
  case "${macos%%.*}" in
    '' | *[!0-9]*) ;; # not to be known: let the binary say
    *) [ "${macos%%.*}" -ge "$macos_minimum" ] ||
      die "macOS $macos is too old: ulsp needs macOS $macos_minimum or later" ;;
  esac
fi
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
  case "$base_url" in
    https://*) protocols='=https' ;; # redirects included
    *) protocols='=http,https' ;;
  esac
  fetch() { curl -fsSL --proto "$protocols" --retry 3 -o "$2" "$1"; }
elif command -v wget >/dev/null 2>&1; then
  # GNU wget cannot be told to stay on https (--https-only is for recursive downloads), but with -S
  # it says where it went, BusyBox's too. wget2, which Fedora calls wget, can be told: it then skips
  # the redirect, writes no file and exits 0. With -q it says nothing at all, not even a 404.
  quiet='-q'
  https_only=''
  case "$(wget --version 2>&1)" in
    *Wget2*)
      quiet=''
      case "$base_url" in https://*) https_only='--https-only' ;; esac
      ;;
  esac
  fetch() {
    wget ${quiet:+-q} -S ${https_only:+--https-only} -O "$2" "$1" >"$tmp/headers" 2>&1 ||
      { cat "$tmp/headers" >&2; return 1; }
    case "$base_url" in
      https://*)
        if [ ! -e "$2" ] || grep -qi '^ *location: *http:' "$tmp/headers"; then
          echo "install.sh: $1 redirects from https to http" >&2
          return 1
        fi
        grep -q 'HTTP/' "$tmp/headers" ||
          { echo "install.sh: this wget does not say where a download came from; install curl" >&2; return 1; }
        ;;
    esac
  }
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
staged=''
trap 'rm -rf "$tmp" ${staged:+"$staged"}' EXIT INT TERM

echo "install.sh: downloading $asset (${version:-latest}) from $url"
fetch "$url/$asset" "$tmp/$asset" || die "download failed: $url/$asset"
fetch "$url/SHA256SUMS" "$tmp/SHA256SUMS" || die "download failed: $url/SHA256SUMS"

if command -v minisign >/dev/null 2>&1; then
  fetch "$url/SHA256SUMS.minisig" "$tmp/SHA256SUMS.minisig" ||
    die "download failed: $url/SHA256SUMS.minisig (minisign is installed, so the signature is required)"
  signed="$(minisign -VQ -P "$MINISIGN_PUBKEY" -m "$tmp/SHA256SUMS" -x "$tmp/SHA256SUMS.minisig")" ||
    die "SHA256SUMS is not signed by the ulsp release key; refusing to install"
  # One key signs every release: the signed comment says which one this is.
  [ -z "$version" ] || [ "$signed" = "ulsp $version SHA256SUMS" ] ||
    die "the signature of $version is for '$signed'; refusing to install"
  echo "install.sh: signature ok ($signed)"
else
  echo "install.sh: minisign is not installed, so the release signature was not checked (the sha256 and TLS are)"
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
# A name of its own: two installs at once must not write into one file. Not the `.ulsp.new-` of
# `ulsp update`, which clears away what it finds of that name.
staged="$(mktemp "$bindir/.ulsp.install-XXXXXX")" || die "cannot write to $bindir; pass --prefix to a directory you own"
cp "$tmp/x/bin/ulsp" "$staged"
chmod 755 "$staged"
# Before the rename: a binary this machine cannot run must not replace one that works.
code=0
installed="$("$staged" --version)" || code=$?
if [ "$code" -ne 0 ] || [ -z "$installed" ]; then
  case "$code" in
    0) why='exit 0 and printed no version' ;;
    132) why='exit 132: this CPU lacks x86-64-v2, or another instruction the release needs' ;;
    *) why="exit $code" ;;
  esac
  die "the downloaded ulsp does not run here ($why); nothing in $bindir was changed"
fi
mv -f "$staged" "$bindir/ulsp"

echo "install.sh: installed $installed to $bindir/ulsp"
ulsp="$bindir/ulsp" # what the next step is run as: by its name only if that is this one
case ":${PATH:-}:" in
  *":$bindir:"*)
    first="$(command -v ulsp || true)"
    if [ -n "$first" ] && [ "$(file_id "$first")" = "$(file_id "$ulsp")" ]; then
      ulsp=ulsp
    else
      echo "install.sh: warning: 'ulsp' runs $first, which is before $ulsp on PATH; remove it, or put $bindir first" >&2
    fi
    ;;
  *) echo "install.sh: $bindir is not on PATH; add it: export PATH=\"$bindir:\$PATH\"" ;;
esac
# Asked, not assumed: an older release does not, nor does one in a container or held at a version.
if "$bindir/ulsp" daemon status 2>/dev/null | grep -q '^updates: automatic'; then
  echo "install.sh: it keeps itself up to date; to stay on $installed instead: $ulsp update --auto off"
fi
echo "install.sh: next, tell your agent about it: $ulsp install --client claude ($ulsp install --help lists the others)"
echo "install.sh: then, in a repository: $ulsp init"
}
