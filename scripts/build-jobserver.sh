#!/usr/bin/env bash
# build-jobserver.sh [-jN] [-B <build-dir>] [<cmake --build args>...]
# The build under one token pool (ADR 0051 D8.0): logosc serves N tokens and runs
# `cmake --build` under them. logosc's threads draw from the pool; ninja's edges do too
# when ninja is >= 1.13 (configure prints which: "logos: jobserver (A)" or "(B)").
# No -j reaches ninja: a ninja >= 1.13 takes its width from the pool.
set -euo pipefail
N=$(nproc); B=build
while getopts "j:B:" o; do case $o in j) N=$OPTARG;; B) B=$OPTARG;; *) exit 2;; esac; done
shift $((OPTIND - 1))
cmake --build "$B" --target logosc
exec "$B/bin/logosc" --jobserver "-j$N" -- cmake --build "$B" "$@"
