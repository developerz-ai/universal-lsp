#!/bin/sh
# ccache.sh <ccache> <compiler> <arguments…>: one compile through ccache, with what ccache cannot
# be told by a setting. cmake/BuildSpeed.cmake makes it the compiler launcher.
#
# 1. The cache is 20 GB where nobody chose a size. It asks ccache at each compile, since any
#    answer kept from an earlier one overrules the size somebody chose since. The size is in
#    ccache's own words who set it: "(default)", "(environment)" or a configuration file.
#
# 2. What was compiled with a precompiled header is filed under what the header was made of, and
#    not under its bytes: GCC writes its own memory into it, never the same twice. ccache reads
#    <header>.sum in its place (CCACHE_PCH_EXTSUM), written here: the compiler, the flags, and
#    each file that went into it. Two trees of one text share every object. `diff` of two sums
#    says why two trees do not.
set -u
ccache="$1"
shift
case "$("$ccache" --show-config)" in
  *"(default) max_size = "*) export CCACHE_MAXSIZE=20G ;;
esac
export CCACHE_PCH_EXTSUM=true

out='' deps='' last=''
for arg; do
  case "$last" in
    -o) out="$arg" ;;
    -MF) deps="$arg" ;;
  esac
  last="$arg"
done
case "$out" in
  *.gch | *.pch) ;;
  *) exec "$ccache" "$@" ;;
esac

base="${CCACHE_BASEDIR:?the checkout, which cmake/BuildSpeed.cmake names}"
# As old as the compile: a header changed since may not be the text the compiler read.
began="$out.sum.new"
rm -f "$out.sum"
: >"$began"

# The header itself is this checkout's alone, so its key has the absolute paths: errors name the
# files in it, and one from another worktree sends its reader there. Made again over an old one
# it is not stored: 40 MB for each edit of a header would push out the objects.
[ ! -e "$out" ] || export CCACHE_DISABLE=1
CCACHE_BASEDIR='' "$ccache" "$@" || {
  status=$?
  rm -f "$began"
  exit "$status"
}

# The files the compiler says it read, one a line: make's escapes undone.
files="$(awk '
  { sub(/\\$/, ""); text = text $0 " " }
  END {
    sub(/^[^:]*:[ ]*/, "", text)
    gsub(/\\ /, "\001", text)
    count = split(text, names, / +/)
    for (i = 1; i <= count; i++) {
      gsub("\001", " ", names[i]); gsub(/\\#/, "#", names[i]); gsub(/[$][$]/, "$", names[i])
      if (names[i] != "") print names[i]
    }
  }' "$deps")"
each() { printf '%s\n' "$files" | tr '\n' '\0' | xargs -0 "$@" 2>/dev/null; }

# A path of the checkout, relative to it. Only where it says where a file is: one in a macro
# (-DFIXTURES="…") is text the header may hold.
flags() {
  for arg; do
    case "$arg" in
      "$base" | "$base"/*) arg=".${arg#"$base"}" ;;
      -I"$base" | -I"$base"/*) arg="-I.${arg#"-I$base"}" ;;
      -ffile-prefix-map="$base"=*) arg="-ffile-prefix-map=.${arg#"-ffile-prefix-map=$base"}" ;;
    esac
    printf '%s\n' "$arg"
  done
}

# No sum where one cannot be vouched for: ccache then reads the header's bytes, which are
# nobody else's. The text is read first and its age asked after, so a save is in one of them.
# shellcheck disable=SC2016 # the inner sh expands its own arguments
if [ -n "$files" ] &&
  texts="$(each sha256sum || each shasum -a 256)" && # macOS has the second
  changed="$(each sh -c 'find -L "$@" -cnewer "$0"' "$began")" && [ -z "$changed" ]; then
  {
    "$1" --version
    flags "$@"
    printf '%s\n' "$texts" | BASE="  $base/" awk '
      { at = index($0, ENVIRON["BASE"]) }
      at { $0 = substr($0, 1, at - 1) "  ./" substr($0, at + length(ENVIRON["BASE"])) }
      { print }'
  } >"$began"
  mv "$began" "$out.sum"
else
  rm -f "$began"
fi
