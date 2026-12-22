#!/bin/sh
# ccache-size.sh <ccache> <command…>: runs the command with ccache's cache at 20 GB where nobody
# chose a size. cmake/BuildSpeed.cmake puts this before ccache. It asks ccache at each compile,
# since any answer kept from an earlier one overrules the size somebody chose since. The size
# is in ccache's own words who set it: "(default)", "(environment)" or a configuration file.
ccache="$1"
shift
case "$("$ccache" --show-config)" in
  *"(default) max_size = "*) export CCACHE_MAXSIZE=20G ;;
esac
exec "$@"
