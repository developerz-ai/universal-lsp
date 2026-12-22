#!/bin/sh
# ccache-size.sh <ccache> <where> <command…>: runs the command with ccache's cache at 20 GB
# where nobody chose a size. cmake/BuildSpeed.cmake puts this before ccache when the tree was
# configured without one, and names in <where> all that decided which configuration ccache read
# then. A build may be given a size, or be pointed at another configuration that holds one.
ccache="$1"
where="$2"
shift 2
if [ -z "$CCACHE_MAXSIZE" ]; then
  unset CCACHE_MAXSIZE
  # Asking ccache costs 24 ms of CPU a compile, so only when the configure's answer may not hold.
  if [ "$where" = "$CCACHE_DIR:$CCACHE_CONFIGPATH:$XDG_CONFIG_HOME:$HOME" ] ||
    "$ccache" --show-config | grep -q '^(default) max_size = '; then
    export CCACHE_MAXSIZE=20G
  fi
fi
exec "$@"
