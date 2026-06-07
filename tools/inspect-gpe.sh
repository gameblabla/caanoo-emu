#!/usr/bin/env sh
set -eu
readelf -h "$1"
echo '--- NEEDED'; readelf -d "$1" | grep NEEDED || true
echo '--- ARM attributes'; readelf -A "$1" || true
echo '--- undefined functions'; readelf -sW "$1" | awk '$4=="FUNC" && $7=="UND"{print $8}' | sed 's/@.*//' | sort -u
