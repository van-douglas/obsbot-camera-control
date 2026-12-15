#!/bin/bash
# Install the checked-out revision, including local changes.
set -e
cd -- "$(dirname -- "$0")"
exec ./build.sh install --confirm
