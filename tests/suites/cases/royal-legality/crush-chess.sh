#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

init_test_env "${1:-}" "${2:-}" "Crush Chess"

load_inline_variants <<'INI'
[crush-fast:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
INI

echo "Crush Chess regression tests started"

# Shipped Crush Chess: 10 full turns (20 plies) between collapses.
# At gamePly 18 (fullmove 10, White to move), White's move must not crush.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen 8/8/4k3/8/4K3/8/8/8 w - - 0 10 moves e4d4
d
UCI
)
assert_contains_literal "$out" "Fen: 8/8/4k3/8/3K4/8/8/8 b - - 1 10"

# After Black's reply (gamePly 20), the outer ring becomes walls.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen 8/8/4k3/8/4K3/8/8/8 w - - 0 10 moves e4d4 e6d6
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*2k3*/*6*/*2K3*/*6*/*6*/******** w - - 2 11"

# Crushing removes pieces on the ring and clears castling rights there.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1 moves e1d2 e8d7
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*2k3*/*6*/*6*/*6*/*6*/*2K3*/******** w - - 2 2"

# Subsequent collapses progress inward using the tracked wall ring.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*2k3*/*2K3*/*6*/*P5*/******** w - - 2 2"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5 d4e4 d5e5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/********/**4**/**2k1**/**2K1**/**4**/********/******** w - - 4 3"

# Both kings disappearing in the same collapse is a draw.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e4 e7e5
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# One king surviving the collapse wins immediately.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
setoption name Verbosity value 2
position fen 4k3/8/8/8/8/8/8/4K3 w - - 0 1 moves e1d2 e8d8
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# King capture remains a legal immediate win between collapses.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
setoption name Verbosity value 2
position fen 8/8/8/8/8/8/4k3/4K3 w - - 0 1 moves e1e2
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move black"
assert_contains_literal "$out" "bestmove (none)"

# Crush variants must be king-extinction-only and avoid incompatible rules.
bad_ini=$(mktemp)
fsx_add_exit_cleanup 'rm -f "${bad_ini}"'
cat > "${bad_ini}" <<'INI'
[crush-missing:chess]
crushTurns = 2

[crush-negative:chess]
crushTurns = -1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-walling:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
wallingRule = static

[crush-gravity:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
gravity = south
INI
check_out=$("${ENGINE}" check "${bad_ini}" 2>&1 || true)
assert_contains_literal "$check_out" "crushTurns requires a king-extinction-only variant"
assert_contains_literal "$check_out" "Variant 'crush-missing' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns - Value must be in range"
assert_contains_literal "$check_out" "Variant 'crush-negative' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with wallingRule and holeRule."
assert_contains_literal "$check_out" "Variant 'crush-walling' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with gravity."
assert_contains_literal "$check_out" "Variant 'crush-gravity' has invalid configuration. Skipping."

echo "Crush Chess regression tests passed"
