#!/bin/sh
set -eu

case "${1-}" in
    '') testing=OFF ;;
    --test) testing=ON ;;
    *) printf 'Usage: %s [--test]\n' "$0" >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
    printf 'Usage: %s [--test]\n' "$0" >&2
    exit 2
fi

project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir=$(mktemp -d "$project_dir/.cmake-build.XXXXXX")

trap 'rm -rf -- "$build_dir"' EXIT

set -- "-DBUILD_TESTING=$testing"
if [ "$testing" = ON ] && [ -n "${PYTHON-}" ]; then
    python=$(command -v "$PYTHON")
    set -- "$@" "-DPython3_EXECUTABLE=$python"
fi
cmake -S "$project_dir" -B "$build_dir" "$@"
cmake --build "$build_dir"
if [ "$testing" = ON ]; then
    cd "$build_dir"
    ctest --output-on-failure
fi
