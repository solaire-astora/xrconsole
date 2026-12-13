#!/bin/sh
# Only needed to rebuild third_party/prebuilt (tools/build_deps.sh); the app itself builds without it.
# Fetches chiaki-ng at the pinned commit with the submodules libchiaki needs, and a local protoc
# (via grpcio-tools) for its nanopb step.
set -e
CHIAKI_NG_COMMIT=43728af2e639fecb8a7af1cd68c29820a40de973
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT/third_party"
if [ ! -d chiaki-ng ]; then
    git init -q chiaki-ng
    git -C chiaki-ng remote add origin https://github.com/streetpea/chiaki-ng.git
fi
cd chiaki-ng
if [ "$(git rev-parse HEAD 2>/dev/null)" != "$CHIAKI_NG_COMMIT" ]; then
    git fetch -q --depth 1 origin "$CHIAKI_NG_COMMIT"
    git checkout -q FETCH_HEAD
fi
git submodule update --init --depth 1 third-party/nanopb third-party/jerasure third-party/gf-complete third-party/curl
cd "$ROOT/tools"
[ -x venv/bin/python3 ] || python3 -m venv venv
venv/bin/pip install -q grpcio-tools
echo "setup done"
