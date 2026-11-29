#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Optional: rebuild a private newlib prefix. Not run by make build.
set -eu
xos_project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
exec python3 "$xos_project_root/scripts/build_newlib.py" "$@"
