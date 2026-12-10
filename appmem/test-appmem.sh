#!/bin/sh
# test-appmem.sh GP_APPMEM: the figures gp-appmem prints for this shell, a key that is no process and an absent app
set -eu
out=$("$1" $$ 999999999 nonsense waydroid.no.such.app)
echo "$out"
echo "$out" | grep -Eq "^\{\"$$\":[1-9][0-9]*\}$"
