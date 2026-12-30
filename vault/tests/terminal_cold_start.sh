#!/usr/bin/env bash
# Use a private PID namespace so even a failed test removes the detached fixture.
set -euo pipefail
cd "$(dirname "$0")/.."
build=$(realpath "${1:-build/cpu}")
[[ $build == "$PWD"/* && -x $build/terminal_fixture ]]
bwrap --unshare-all --die-with-parent --clearenv --ro-bind /usr /usr --ro-bind /etc /etc \
    --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/lib /lib64 \
    --proc /proc --dev /dev --dev-bind /dev/fuse /dev/fuse --tmpfs /tmp \
    --ro-bind "$PWD" "$PWD" --chdir "$PWD" --setenv HOME /tmp --setenv PATH /usr/bin:/bin \
    --setenv LANG C.UTF-8 --setenv CUDA_VISIBLE_DEVICES '' --setenv LIBGL_ALWAYS_SOFTWARE 1 \
    -- dbus-run-session --config-file="$PWD/tests/session.conf" -- \
    /usr/bin/python3 -IB "$PWD/tests/terminal.py" "$build/prokyon-personal" \
    "$build/terminal_fixture" --cold-start
