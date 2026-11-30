#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
bundle_root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
LD_LIBRARY_PATH="$bundle_root/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH
exec "$bundle_root/libexec/sixel-term" "$@"
