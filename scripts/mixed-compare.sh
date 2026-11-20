#!/usr/bin/env bash
set -euo pipefail
# The old serialized/unserialized disk-read switch was removed with the old
# backend. Keep this entry point as a current-backend three-round mixed run.
exec "$(dirname "$0")/mixed-bench.sh" "$@"
