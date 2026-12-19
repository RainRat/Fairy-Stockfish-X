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

[crush-9x8:chess]
maxRank = 9
maxFile = h
castling = false
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
startFen = 8/8/8/4k3/8/4K3/8/8/8 w - - 0 1

[crush-kingless:chess]
king = -
castling = false
crushTurns = 1
maxRank = 4
maxFile = 4
pieceToCharTable = -
startFen = 4/r3/4/2R1 w - - 0 1

[crush-limited:chess]
crushTurns = 1
crushLimit = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-limited-two:chess]
crushTurns = 1
crushLimit = 2
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-blast:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
blastOnCapture = true
castling = false

[crush-holes:chess]
crushTurns = 1
holeRule = past
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-commoner:chess]
king = -
commoner = k
castling = false
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
startFen = k7/8/8/8/8/8/4r3/7K b - - 0 1

[crush-custom-royal:chess]
king = k:KN
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-any-ext:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = kq
extinctionAllPieceTypes = false

[crush-no-chart:chess]
pieceToCharTable = -
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-drops:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
pieceDrops = true
captureType = hand
pocketSize = 6
startFen = 8/8/4k3/8/4K3/4P3/8/4Q3[Q] w - - 0 1

[crush-drops-owner:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
pieceDrops = true
captureType = hand
pocketSize = 6
captureToHandSide = owner
startFen = 8/8/4k3/8/4K3/4P3/8/4Q3[Q] w - - 0 1

[crush-push:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
pushingStrength = r:1

[crush-swap:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
adjacentSwapMoveTypes = r

[crush-pull:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
pullingStrength = r:1

[crush-flag:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
flagPieceTypes = p
flagRegion = d4 e4 d5 e5

[crush-swap-king:chess]
crushTurns = 1
crushLimit = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
adjacentSwapMoveTypes = k

[crush-double-pass:chess]
crushTurns = 1
crushLimit = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
pass = true
doublePassEndsGame = true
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
assert_contains_literal "$out" "Fen: ********/*6*/*2k3*/*6*/*2K3*/*6*/*6*/******** w - - 0 11"

# Crushing removes pieces on the ring and clears castling rights there.
# Moving interior pawns leaves kings/rooks and rights intact until the collapse.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1 moves e2e4
d
UCI
)
assert_contains_literal "$out" "Fen: r3k2r/pppppppp/8/8/4P3/8/PPPP1PPP/R3K2R b KQkq - 0 1"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1 moves e2e4 e7e5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*ppp1pp*/*6*/*3p2*/*3P2*/*6*/*PPP1PP*/******** w - - 0 2"

# Subsequent collapses progress inward using the tracked wall ring.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*2k3*/*2K3*/*6*/*P5*/******** w - - 0 2"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5 d4e4 d5e5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/********/**4**/**2k1**/**2K1**/**4**/********/******** w - - 0 3"

# Kingless variants need no extinction setup and must not draw automatically.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-kingless <<'UCI'
setoption name Verbosity value 2
position startpos moves c1c2 a3a2
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: ****/*2*/*1R*/**** w - - 0 2"
assert_not_contains_literal "$out" "adjudication reason game_end"
assert_contains_literal "$out" "bestmove c2b2"

# Rectangular (9x8) boards collapse around their own outer perimeter.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-9x8 <<'UCI'
position startpos moves e4d4 e6d6
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*2k3*/*6*/*2K3*/*6*/*6*/******** w - - 0 2"

# Pre-walled outer rings are skipped when choosing the next collapse ring.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
position fen ********/*6*/*3k2*/*6*/*3K2*/*6*/*6*/******** w - - 0 1 moves e4d4 e6d6
d
UCI
)
assert_contains_literal "$out" "Fen: ********/********/**1k2**/**4**/**1K2**/**4**/********/******** w - - 0 2"

# Identical boards at different collapse phases must not share TT results.
out=$(run_expect "$ENGINE" "$VARIANTS" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-chess\n"
 send "position fen 8/8/4k3/8/8/8/8/4K3 w - - 0 10\n"
 send "go depth 2 searchmoves e1d1\n"
 expect "score mate -1"
 expect "bestmove e1d1"
 send "position fen 8/8/4k3/8/8/8/8/4K3 w - - 0 9\n"
 send "go depth 1 searchmoves e1d1\n"
 expect -re {score cp -?[0-9]+}
 expect "bestmove e1d1"
 send "quit\n"
 expect eof
EOF
)
assert_contains "$out" 'score mate -1'
assert_contains "$out" 'score cp'

# Imminent collapses skip reverse futility pruning and qsearch stand-pat.
out=$(run_expect "$ENGINE" "$VARIANTS" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-chess\n"
 send "position fen rnbqkbnr/pppppppp/8/8/8/8/1K6/8 w - - 0 10\n"
 send "go depth 3\n"
 expect "score mate 1"
 expect "bestmove b2c2"
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate 1"
assert_contains_literal "$out" "bestmove b2c2"
assert_not_contains_literal "$out" "score cp 0"

out=$(run_expect "$ENGINE" "$VARIANTS" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-chess\n"
 send "position fen 3rkr2/3ppp2/8/8/8/8/4K3/8 w - - 0 10\n"
 send "go depth 1\n"
 expect "score mate 1"
 expect "bestmove "
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate 1"

out=$(run_expect "$ENGINE" "$VARIANTS" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-chess\n"
 send "position fen 8/4k3/8/8/8/8/3PPP2/3RKR2 w - - 0 10\n"
 send "go depth 1\n"
 expect "score mate -1"
 expect "bestmove "
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate -1"

# Finite crushLimit distinguishes positions with different remaining
# collapse counts even when they share the same phase modulo the period.
out_a=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-limited-two <<'UCI'
position fen 8/8/4k3/8/8/8/1K6/8 w - - 0 1
d
UCI
)
out_b=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-limited-two <<'UCI'
position fen 8/8/4k3/8/8/8/1K6/8 w - - 0 2
d
UCI
)
key_a=$(echo "$out_a" | sed -n 's/^Key: //p' | tail -n1)
key_b=$(echo "$out_b" | sed -n 's/^Key: //p' | tail -n1)
if [[ -z "$key_a" || -z "$key_b" || "$key_a" == "$key_b" ]]; then
  echo "expected distinct crushLimit keys, got '${key_a}' and '${key_b}'" >&2
  exit 1
fi

# crushLimit caps the number of perimeter collapses per game.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-limited <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*2k3*/*2K3*/*6*/*P5*/******** w - - 0 2"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-limited <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5 d4e4 d5e5
d
isready
go depth 4
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*3k2*/*3K2*/*6*/*P5*/******** w - - 2 3"
assert_contains_literal "$out" "bestmove "
assert_not_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-limited-two <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1 moves e4d4 e5d5 d4e4 d5e5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/********/**4**/**2k1**/**2K1**/**4**/********/******** w - - 0 3"

# A terminal collapse move is not a check or checkmate, even if the surviving
# rook attacks the opponent king.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen k3r3/8/8/8/4K3/8/8/8 b - - 0 10
legal san
UCI
)
assert_contains_literal "$out" "Re5"
assert_not_contains_literal "$out" "Re5#"
assert_not_contains_literal "$out" "Re5+"

# A non-direct king kill (blast) on a collapse ply also ends the game before
# the collapse can remove the surviving king.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-blast <<'UCI'
setoption name Verbosity value 2
position fen k3r3/8/8/4P3/4K3/8/8/8 b - - 0 10 moves e8e5
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: k7/8/8/8/8/8/8/8 w - - 0 11"
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# holeRule=past composes with crush; holes on vacated squares stay holes.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-holes <<'UCI'
position fen 8/8/8/4k3/4K3/8/8/8 w - - 0 1 moves e4d4 e5d5
d
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*2k_2*/*2K_2*/*6*/*6*/******** w - - 0 2"

# Push, swap, and pull moves remain legal on a collapse ply when the mover's
# own king is crushed, matching ordinary moves.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-push <<'UCI'
position fen 4k3/8/8/8/3r4/3P4/8/4K3 b - - 0 1
legal san
UCI
)
assert_contains_literal "$out" "Legal moves (18):"
assert_contains_literal "$out" "Rd3"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-swap <<'UCI'
position fen 4k3/8/8/8/3rP3/8/8/4K3 b - - 0 1
legal san
UCI
)
assert_contains_literal "$out" "Legal moves (17):"
assert_contains_literal "$out" "Rxe4"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-pull <<'UCI'
position fen 4k3/8/8/8/3rP3/8/8/4K3 b - - 0 1
legal san
UCI
)
assert_contains_literal "$out" "Legal moves (26):"
assert_contains_literal "$out" "Rxe4"

# A king swap onto the collapsing ring is legal and is crushed by the
# collapse; the terminal result follows the post-collapse board.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-swap-king <<'UCI'
position fen 4R3/4k3/8/8/8/4K3/8/8 b - - 0 1
legal
position fen 4R3/4k3/8/8/8/4K3/8/8 b - - 0 2
legal
UCI
)
assert_contains_literal "$out" "e7e8s"
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-swap-king <<'UCI'
setoption name Verbosity value 2
position fen 4R3/4k3/8/8/8/4K3/8/8 b - - 0 1 moves e7e8s
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: ********/*3R2*/*6*/*6*/*6*/*3K2*/*6*/******** w - - 0 2"
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# A move reaching a non-royal immediate win is not overturned by the collapse.
out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-flag\n"
 send "setoption name MultiPV value 2\n"
 send "position fen 4k3/8/3p4/8/8/4K3/8/8 b - - 0 1\n"
 send "go depth 1\n"
 expect "score mate 1"
 expect "pv d6d5"
 expect "bestmove d6d5"
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate 1"
assert_contains_literal "$out" "pv d6d5"
assert_not_contains_literal "$out" "score mate -1"

# A second consecutive pass ends the game before a scheduled collapse.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-double-pass <<'UCI'
setoption name Verbosity value 2
position fen 4k3/8/8/8/8/4K3/8/8 w - - 0 1 moves 0000 0000
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: 4k3/8/8/8/8/4K3/8/8 w - - 2 2"
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# Kingless commoner extinction: a winning capture on a collapse ply is not
# lost to the collapse, and simultaneous commoner extinction is a draw.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-commoner <<'UCI'
setoption name Verbosity value 2
position fen k7/8/8/8/4K3/8/4r3/8 b - - 0 10 moves e2e4
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: k7/8/8/8/4r3/8/8/8 w - - 0 11"
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-commoner <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e3
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-commoner <<'UCI'
setoption name Verbosity value 2
position fen ********/*6*/*6*/*6*/*6*/*3r2*/*6*/******** w - - 0 2
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# Custom royal kings and multi-type any-extinction variants load and draw on
# simultaneous collapse extinction.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-custom-royal <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e4 e7e5
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-custom-royal <<'UCI'
setoption name Verbosity value 2
position fen ********/*ppp1pp*/*6*/*3p2*/*3P2*/*6*/*PPP1PP*/******** w - - 0 2
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-any-ext <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e4 e7e5
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"

# pieceToCharTable=- used to disagree with the simpleSimulationBase debug check.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-no-chart <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1
isready
go depth 1
UCI
)
assert_contains_literal "$out" "bestmove "
assert_not_contains_literal "$out" "bestmove (none)"

# Drop variants keep their hand across collapses; drops cannot target walls.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-drops <<'UCI'
position startpos moves e1e2 e6e5
d
go perft 1
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*6*/*3k2*/*3K2*/*3P2*/*3Q2*/********[Q] w - - 0 2"
assert_contains_literal "$out" "Q@d4: 1"
assert_not_contains_literal "$out" "Q@a1: 1"
assert_contains_literal "$out" "Nodes searched: 49"

# Both kings disappearing in the same collapse is a draw, also after FEN reload.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e4 e7e5
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
setoption name Verbosity value 2
position fen ********/*ppp1pp*/*6*/*3p2*/*3P2*/*6*/*PPP1PP*/******** w - - 0 2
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

# A collapse that removes the only en passant attacker clears the ep right and
# its key term; the control with a surviving attacker keeps the ep move.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen 8/1p6/4k3/P7/8/3PK3/8/8 b - - 0 10 moves b7b5
d
legal
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*3k2*/*p5*/*6*/*2PK2*/*6*/******** w - - 0 11"
played_key=$(echo "$out" | sed -n 's/^Key: //p' | tail -n1)
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen ********/*6*/*3k2*/*p5*/*6*/*2PK2*/*6*/******** w - - 0 11
d
UCI
)
reload_key=$(echo "$out" | sed -n 's/^Key: //p' | tail -n1)
[[ -n "$played_key" && "$played_key" == "$reload_key" ]]

out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
position fen 8/1p6/4k3/P1P5/8/3PK3/8/8 b - - 0 10 moves b7b5
d
legal
UCI
)
assert_contains_literal "$out" "Fen: ********/*6*/*3k2*/*pP4*/*6*/*2PK2*/*6*/******** w - b6 0 11"
assert_contains_literal "$out" "c5b6"

# A direct royal capture ends the game before the collapse, so the winning
# position keeps the surviving king and reloads with the same result.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-fast <<'UCI'
setoption name Verbosity value 2
position fen 4r2k/8/8/8/4K3/8/8/8 b - - 0 10 moves e8e4
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: 7k/8/8/8/4r3/8/8/8 w - - 0 11"
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# Terminal kingless crush-chess FENs with zero or one king reload with the same
# result.
out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
setoption name Verbosity value 2
position fen 7k/8/8/8/4r3/8/8/8 w - - 0 11
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$VARIANTS" crush-chess <<'UCI'
setoption name Verbosity value 2
position fen ********/*ppp1pp*/*6*/*3p2*/*3P2*/*6*/*PPP1PP*/******** w - - 0 2
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"
assert_contains_literal "$out" "bestmove (none)"

# Terminal captured royals are not moved into a hand under either capture
# recipient, so serialization validates and reloads as the same terminal loss.
for drop_variant in crush-drops crush-drops-owner; do
  out=$(run_uci "$ENGINE" "$FSX_TMP_INI" "$drop_variant" <<'UCI'
setoption name Verbosity value 2
position fen 8/8/4k3/4R3/8/4K3/8/8[] w - - 0 1 moves e5e6
d
isready
go depth 1
UCI
)
  assert_contains_literal "$out" "Fen: 8/8/4R3/8/8/4K3/8/8[] b - - 0 1"
  assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move black"
  assert_contains_literal "$out" "bestmove (none)"

  out=$(run_uci "$ENGINE" "$FSX_TMP_INI" "$drop_variant" <<'UCI'
setoption name Verbosity value 2
position fen 8/8/4R3/8/8/4K3/8/8[] b - - 0 1
isready
go depth 1
UCI
)
  assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move black"
  assert_contains_literal "$out" "bestmove (none)"
done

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

[crush-toroidal:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
toroidal = true

[crush-hex:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
hexBoard = true

[crush-pseudo:chess]
king = -
castling = false
crushTurns = 1
pseudoRoyalTypes = q
startFen = 4q3/8/8/8/8/8/8/4Q3 w - - 0 1

[crush-opp-count:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionOpponentPieceCount = 1

[crush-piece-count:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionPieceCount = 1

[crush-must-royal:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionMustAppear = k

[crush-must-all:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionMustAppear = *

[crush-claim:chess]
king = -
commoner = k
castling = false
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionClaim = true
startFen = k7/8/8/8/8/8/4r3/7K b - - 0 1

[crush-history:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = kq
extinctionAllPieceTypes = false
extinctionMustAppear = q

[crush-history-kingless:chess]
king = -
commoner = k
castling = false
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = q
extinctionMustAppear = q
startFen = k7/8/8/8/8/8/8/4Q3 w - - 0 1

[crush-limit-no-turns:chess]
crushLimit = 2

[crush-limit-negative:chess]
crushTurns = 1
crushLimit = -1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-conflicts:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k
commitGates = true
potions = true
petrifyOnCaptureTypes = r
edgeInsertTypes = p
pieceDrops = true
laserGame = true
INI
check_out=$("${ENGINE}" check "${bad_ini}" 2>&1 || true)
assert_contains_literal "$check_out" "crushTurns requires a king-extinction-only variant"
assert_contains_literal "$check_out" "Variant 'crush-missing' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns - Value must be in range"
assert_contains_literal "$check_out" "Variant 'crush-negative' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with wallingRule."
assert_contains_literal "$check_out" "Variant 'crush-walling' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with gravity."
assert_contains_literal "$check_out" "Variant 'crush-gravity' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is not supported on wrapped or hexagonal boards."
assert_contains_literal "$check_out" "Variant 'crush-toroidal' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-hex' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with pseudo-royal and anti-royal pieces."
assert_contains_literal "$check_out" "Variant 'crush-pseudo' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-opp-count' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-piece-count' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-must-royal' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-must-all' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with extinctionClaim."
assert_contains_literal "$check_out" "Variant 'crush-claim' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-history' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with extinctionMustAppear."
assert_contains_literal "$check_out" "Variant 'crush-history-kingless' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushLimit requires crushTurns > 0."
assert_contains_literal "$check_out" "Variant 'crush-limit-no-turns' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushLimit must be non-negative."
assert_contains_literal "$check_out" "Variant 'crush-limit-negative' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with commitGates."
assert_contains_literal "$check_out" "crushTurns is incompatible with potions."
assert_contains_literal "$check_out" "crushTurns is incompatible with petrifyOnCaptureTypes and petrifyBlastPieces."
assert_contains_literal "$check_out" "crushTurns is incompatible with edgeInsertTypes."
assert_contains_literal "$check_out" "crushTurns is incompatible with laserGame."
assert_contains_literal "$check_out" "Variant 'crush-conflicts' has invalid configuration. Skipping."

echo "Crush Chess regression tests passed"
