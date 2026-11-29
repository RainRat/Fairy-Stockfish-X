#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)/tests
source "${SCRIPT_DIR}/lib/uci.sh"

ENGINE="${1:-${SCRIPT_DIR}/../src/stockfish}"

# `bench <variant> ... current` must interpret the current FEN in the variant
# it was produced in, not in the variant requested for the bench command.
output="$(run_engine_stdin "$ENGINE" $'uci\nsetoption name UCI_Variant value shogi\nposition startpos\nbench chess 16 1 1 current depth\nquit\n')"

if grep -Fq 'Invalid position FEN' <<<"$output" || grep -Fq 'Invalid piece character' <<<"$output"; then
    printf '%s\n' "$output"
    echo "bench current-FEN regression parsed a shogi FEN as chess"
    exit 1
fi

grep -Fq 'lnsgkgsnl' <<<"$output" || {
    printf '%s\n' "$output"
    echo "bench current-FEN regression did not use the shogi start position"
    exit 1
}

grep -Fq 'Nodes searched' <<<"$output" || {
    printf '%s\n' "$output"
    echo "bench current-FEN regression produced no search nodes"
    exit 1
}

echo "bench current-FEN variant regression passed"
