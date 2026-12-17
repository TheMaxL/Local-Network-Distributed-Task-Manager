#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

echo "=== Building tests ==="
make test_crc32 test_transport

echo
echo "=== Running test_crc32 ==="
./tests/test_crc32

echo
echo "=== Running test_transport ==="
./tests/test_transport

echo
echo "All tests passed."