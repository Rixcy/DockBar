#!/bin/sh
# Run after ./build.sh. Usage: [RUNNER=wine] tests/badges.sh [--api|--messages] [capture folder]
exec "$(dirname "$0")/dock.sh" --badges "$@"
