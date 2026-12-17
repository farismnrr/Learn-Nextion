#!/usr/bin/env bash
# Run every test and fail if coverage drops. ./coverage.sh [cpp|py|web ...]
set -euo pipefail
cd "$(dirname "$0")"
# the project's own environment, if there is one (CI installs system-wide)
[ -d .venv ] && PATH=$PWD/.venv/bin:$PATH
command -v gcovr >/dev/null && command -v coverage >/dev/null ||
  { echo "first: uv venv .venv && uv pip install --python .venv/bin/python -r requirements-dev.txt" >&2; exit 2; }
what=${*:-cpp py web}

for part in $what; do
  case $part in
    cpp)
      # PlatformIO may recompile shared code between suites, which drops the counters
      # collected so far. So each suite is measured on its own and the results merged.
      rm -rf .pio/build/native .pio/coverage
      mkdir -p .pio/coverage
      for suite in test/test_*/; do
        suite=$(basename "$suite")
        [ ! -d .pio/build/native ] || find .pio/build/native -name '*.gcda' -delete
        pio test -e native -f "$suite"
        gcovr --root . --json ".pio/coverage/$suite.json" \
          --fail-under-line 0 --fail-under-function 0 --fail-under-branch 0 .pio/build/native >/dev/null
      done
      gcovr --root . --add-tracefile '.pio/coverage/*.json'
      ;;
    py)
      coverage erase
      coverage run -m unittest discover -s test/python -v
      coverage combine -q
      coverage report
      ;;
    web)
      (cd web && npm test)
      ;;
    *) echo "unknown part: $part" >&2; exit 2 ;;
  esac
done
