#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
python3 -m venv .venv
.venv/bin/python -m pip install -r collector/requirements.txt
npm --prefix web ci
npm --prefix web run build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCS_POSTGRES=ON
cmake --build build --parallel "${CS_BUILD_JOBS:-2}"
ctest --test-dir build --output-on-failure
.venv/bin/python -m unittest discover -s tests -p '*_test.py'
node tests/smoke.mjs
node tests/notes.mjs
node tests/v14.mjs build/compoundscale .venv/bin/python
node tests/v15.mjs build/compoundscale .venv/bin/python
