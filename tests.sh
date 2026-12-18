#!/usr/bin/env bash
set -uo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
exec "$HERE/tests/run.sh" "$@"
