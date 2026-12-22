#!/bin/sh
# ccache-size.sh <ccache> <command…>: runs the command with ccache's cache at 20 GB where nobody
# chose a size. cmake/BuildSpeed.cmake puts this before ccache when the tree was configured
# without one. It decides again for each compile, as a build may be given what the configure
# was not: a size, or another cache, whose own configuration may hold one.
ccache="$1"
shift
if [ -z "$CCACHE_MAXSIZE" ]; then
  unset CCACHE_MAXSIZE
  # Asking ccache takes a process, so only when it reads another configuration.
  if [ -z "$CCACHE_DIR$CCACHE_CONFIGPATH" ] ||
    "$ccache" --show-config | grep -q '^(default) max_size = '; then
    export CCACHE_MAXSIZE=20G
  fi
fi
exec "$@"
