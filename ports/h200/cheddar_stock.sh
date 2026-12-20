#!/usr/bin/env bash
set -euo pipefail
cd cheddar
./build/unittest/boot_test --gtest_filter='Cheddar/Testbed32.Bootstrap/bootparam_35_json:Cheddar/Testbed32.Bootstrap/bootparam_35_stc_first_json:Cheddar/Testbed32.Bootstrap/bootparam_40_json' --gtest_repeat="${REPEATS:-1}"
