#!/usr/bin/env bash
# Eval tables tuned on 8x8 have zero-initialized tails on wider/taller boards.
# Reads must clamp to the last tuned entry rather than falling into that tail.
# This case uses a 9x9 variant so BishopPawns sees an edge distance of 4 (the
# first untuned file) while keeping every other table index in range.

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

init_test_env "${1:-}" "${2:-}" "eval table tails"

tmp_ini=$(mktemp)
trap 'rm -f "${tmp_ini}"' EXIT

cat > "${tmp_ini}" <<'INI'
[wide-eval:chess]
maxFile = 9
maxRank = 9
castling = false
startFen = 8k/9/9/9/9/9/9/9/K8 w - - 0 1
INI

bishop_row() {
  printf 'uci\nsetoption name Use NNUE value false\nsetoption name VariantPath value %s\nsetoption name UCI_Variant value wide-eval\nposition fen %s\neval\nquit\n' \
    "${tmp_ini}" "$1" \
  | "${ENGINE}" | grep -i 'Bishops' | tail -n 1 | tr -s ' '
}

# Bishop on e5 (edge distance 4 on a 9-wide board). The two positions differ
# only in which pawns share the bishop's color squares, so the BishopPawns
# penalty must differ. Pre-fix both read the zero-filled tail and report 0.00.
fen_opposite='8k/9/9/9/4B4/9/9/1P1P1P1P1/K8 w - - 0 1'
fen_same='8k/9/9/9/4B4/9/9/P1P1P1P2/K8 w - - 0 1'

row_opposite=$(bishop_row "${fen_opposite}")
row_same=$(bishop_row "${fen_same}")

mg_opposite=$(awk '{print $4}' <<<"${row_opposite}")
mg_same=$(awk '{print $4}' <<<"${row_same}")
eg_opposite=$(awk '{print $5}' <<<"${row_opposite}")
eg_same=$(awk '{print $5}' <<<"${row_same}")

if [[ -z "${mg_opposite}" || -z "${mg_same}" ]]; then
  echo "eval table tails test produced no Bishops row" >&2
  exit 1
fi

awk -v a="${mg_opposite}" -v b="${mg_same}" 'BEGIN {
  if (b - a < 0.01) {
    printf "BishopPawns file tail is zero: mg %.2f vs %.2f\n", a, b > "/dev/stderr";
    exit 1;
  }
}'
awk -v a="${eg_opposite}" -v b="${eg_same}" 'BEGIN {
  if (b - a < 0.01) {
    printf "BishopPawns file tail is zero: eg %.2f vs %.2f\n", a, b > "/dev/stderr";
    exit 1;
  }
}'
