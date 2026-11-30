#!/bin/bash
set -e

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

find "$ROOT_DIR" -type f \( -name "*.c" -o -name "*.h" \) \
  -not -path "$ROOT_DIR/3th_party/*" \
  -not -path "$ROOT_DIR/build/*" \
  -print0 | xargs -0 -P4 clang-format -i --style=file:"$ROOT_DIR/.clang-format"

echo "Code formatted with clang-format"
