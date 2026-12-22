#!/bin/sh
# Runs its arguments with ccache's cache at 20 GB, unless the environment names a size.
# cmake/BuildSpeed.cmake puts this before ccache when no configuration file names one either.
# A script, not a fixed variable on the launcher: that would overrule the size a build is given.
export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-20G}"
exec "$@"
