#!/bin/sh
# Build the xxh3_model shared library and model.bin when they are missing.
# model.bin is ~38 MiB and is not committed, so deploy/runtime builds it.
set -e
DIR="$(CDPATH= cd -- "$(dirname -- "$0")/../native/xxh3_model" && pwd)"
if [ ! -f "$DIR/model.bin" ] || [ ! -f "$DIR/libxxh3_model.so" ]; then
  echo "Building xxh3_model (lib + model.bin) ..."
  make -C "$DIR" all model
fi
