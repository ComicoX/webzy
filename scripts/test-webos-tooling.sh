#!/usr/bin/env bash
# Host-side webOS conformance only; no TV, SDK or graphical desktop build.
set -euo pipefail
source "$(dirname "$0")/common.sh"
need cmake; need g++; need python3; need node
B="$ROOT/build/webos-host-tests"
configure_ccache
cmake -S "$ROOT" -B "$B" "${CMAKE_CACHE_ARGS[@]}" -DCMAKE_BUILD_TYPE=Debug \
  -DWEBZY_BUILD_TESTS=ON -DWEBZY_WEBOS_HOST_TESTS=ON -DWEBZY_STRICT_PARTY_TRACES=ON
cmake --build "$B" --parallel "$(build_jobs)" --target webzy_tests webzy_party_traces webzy_native_engine_tests
ctest --test-dir "$B" --output-on-failure
