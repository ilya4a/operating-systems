#!/bin/sh
set -eu

project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir=$(mktemp -d "$project_dir/.cmake-build.XXXXXX")

trap 'rm -rf -- "$build_dir"' EXIT

cmake -S "$project_dir" -B "$build_dir"
cmake --build "$build_dir"
