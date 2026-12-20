#!/usr/bin/env bash
set -eu
preset=${1:-35}
case "$preset" in 30|35|40|35_stc_first) ;; *) exit 2;; esac
./cheddar/build/cheddar5 --gtest_filter="Cheddar/Testbed32.ProkyonFHE/bootparam_${preset}_json"
