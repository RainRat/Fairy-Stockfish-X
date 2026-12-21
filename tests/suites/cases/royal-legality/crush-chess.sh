#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

init_test_env "${1:-}" "${2:-}" "Crush Chess"

load_inline_variants <<'INI'
[crush-fast:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[crush-simul-default:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k

[crush-9x8:chess]
king = -
commoner = k
maxRank = 9
maxFile = h
castling = false
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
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
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[crush-limited-two:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 2
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[crush-blast:chess]
king = -
commoner = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
blastOnCapture = true
castling = false

[blast-simul-draw:nocheckatomic]
extinctionSimulValue = draw

[blast-simul-win:nocheckatomic]
extinctionSimulValue = win

[blast-simul-win-any:nocheckatomic]
extinctionAllPieceTypes = false
extinctionSimulValue = win

[blast-same-multi:chess]
king = -
commoner = k
castling = false
extinctionValue = loss
extinctionPieceTypes = k q
extinctionSimulValue = win
blastOnSameTypeCapture = true

[blast-passive-multi:chess]
king = -
commoner = k
castling = false
extinctionValue = loss
extinctionPieceTypes = k q
extinctionSimulValue = win
blastPassiveTypes = r

[crush-pass-empty:chess]
king = -
castling = false
crushTurns = 1
pass = true
maxRank = 4
maxFile = 4
pieceToCharTable = -
startFen = 4/1r2/2R1/4 w - - 0 1

[crush-holes:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
holeRule = past
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[crush-commoner:chess]
king = -
commoner = k
castling = false
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
startFen = k7/8/8/8/8/8/4r3/7K b - - 0 1

[crush-any-ext:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = kq
extinctionAllPieceTypes = false
extinctionSimulValue = draw

[crush-no-chart:chess]
king = -
commoner = k
castlingKingPiece = k
pieceToCharTable = -
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[crush-drops:chess]
king = -
commoner = k
castling = false
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
pieceDrops = true
captureType = hand
pocketSize = 6
startFen = 8/8/4k3/8/4K3/4P3/8/4Q3[Q] w - - 0 1

[crush-push:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
pushingStrength = r:1

[crush-swap:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
adjacentSwapMoveTypes = r

[crush-pull:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
pullingStrength = r:1

[crush-flag:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
flagPieceTypes = p
flagRegion = d4 e4 d5 e5

[crush-flag-rim:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
flagPieceTypes = k
flagRegion = a1 h8

[crush-swap-king:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
adjacentSwapMoveTypes = k

[crush-double-pass:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
pass = true

[crush-clone:chess]
king = -
commoner = k
castling = false
crushTurns = 1
cloneMoveTypes = r
extinctionValue = loss
extinctionPieceTypesBlack = r
extinctionPieceTypesWhite = k

[crush-rifle-morph:chess]
king = -
commoner = k
castling = false
crushTurns = 1
rifleCapture = true
captureMorph = true
extinctionValue = loss
extinctionPieceTypes = k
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

# Rectangular (8x9) boards collapse around their own outer perimeter.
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
 expect "bestmove "
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate 1"
printf '%s\n' "$out" | grep -Eq '^bestmove (b2c2|b2b3|b2c3)' || { echo "expected mate-in-1 interior king move"; exit 1; }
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
printf '%s\n' "$out" | grep -Eq '^bestmove [a-h][1-8][a-h][1-8]' || { echo "expected concrete bestmove"; exit 1; }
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

# A flag square on the collapsed outer ring becomes walled and unreachable.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-flag-rim <<'UCI'
position fen 8/6k1/8/8/8/8/2K5/8 w - - 0 1 moves c2b2 g7f7
d
legal
UCI
)
assert_contains_literal "$out" "Fen: ********/*4k1*/*6*/*6*/*6*/*6*/*K5*/******** w - - 0 2"
assert_contains_literal "$out" "b2c2"
assert_not_contains_literal "$out" "b2a1"
assert_not_contains_literal "$out" "b2b1"
assert_not_contains_literal "$out" "b2c1"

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

# Multi-type any-extinction variants draw on simultaneous collapse extinction
# when extinctionSimulValue = draw, while default (none) preserves mover-first
# extinction precedence.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-any-ext <<'UCI'
setoption name Verbosity value 2
position startpos moves e2e4 e7e5
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result cp 0 side_to_move white"

out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value crush-simul-default\n"
 send "position startpos moves e2e4\n"
 send "go depth 1 searchmoves e7e5\n"
 expect "score mate -1"
 expect "bestmove e7e5"
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate -1"

# extinctionSimulValue also composes with blastOnCapture without altering
# default nocheckatomic mover-first behavior.
out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value nocheckatomic\n"
 send "position fen 8/8/8/8/3kK3/4r3/8/8 w - - 0 1\n"
 send "go depth 1 searchmoves e4e3\n"
 expect "score mate -1"
 expect "bestmove e4e3"
 send "setoption name UCI_Variant value blast-simul-draw\n"
 send "position fen 8/8/8/8/3kK3/4r3/8/8 w - - 0 1\n"
 send "go depth 1 searchmoves e4e3\n"
 expect "score cp 0"
 expect "bestmove e4e3"
 send "setoption name UCI_Variant value blast-simul-win\n"
 send "position fen 8/8/8/8/3kK3/4r3/8/8 w - - 0 1\n"
 send "go depth 1 searchmoves e4e3\n"
 expect "score mate 1"
 expect "bestmove e4e3"
 send "quit\n"
 expect eof
EOF
)
assert_contains_literal "$out" "score mate -1"
assert_contains_literal "$out" "score cp 0"
assert_contains_literal "$out" "score mate 1"

# Qsearch must not SEE-prune a simultaneous-extinction blast win under either
# extinctionAllPieceTypes = true (default) or false.
for blast_var in blast-simul-win blast-simul-win-any; do
  out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value ${blast_var}\n"
 send "position fen r6r/8/8/8/2k1K3/8/2N1N3/3r4 b - - 0 1\n"
 send "go depth 1 searchmoves d1d3\n"
 expect "score mate -1"
 expect "bestmove d1d3"
 send "quit\n"
 expect eof
EOF
)
  assert_contains_literal "$out" "score mate -1"
done

# Same-type and passive blasts with multi-type extinctionSimulValue must not be
# pruned in search at depth 1 or 2.
for depth in 1 2; do
  out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value blast-same-multi\n"
 send "position fen 8/pp6/8/3QRq2/3Kpk2/3P4/8/8 b - - 0 1\n"
 send "go depth ${depth} searchmoves a7a6\n"
 expect "score mate -1"
 expect "bestmove a7a6"
 send "quit\n"
 expect eof
EOF
)
  assert_contains_literal "$out" "score mate -1"

  out=$(run_expect "$ENGINE" "$FSX_TMP_INI" <<EOF
$(expect_engine_setup)
 set variant_path [lindex \$argv 1]
 send "uci\n"
 expect "uciok"
 send "setoption name VariantPath value \$variant_path\n"
 send "setoption name UCI_Variant value blast-passive-multi\n"
 send "position fen 4r3/pp6/8/3Q1q2/3Kpk2/8/4R3/8 b - - 0 1\n"
 send "go depth ${depth} searchmoves a7a6\n"
 expect "score mate -1"
 expect "bestmove a7a6"
 send "quit\n"
 expect eof
EOF
)
  assert_contains_literal "$out" "score mate -1"
done

# Pass generation after the final collapse walls off every square must not crash
# when no piece or playable anchor square remains; passing still works when a
# side has no pieces but playable squares remain.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-pass-empty <<'UCI'
position startpos moves c2b2 b3c3 b2c2 c3b3
d
legal
UCI
)
assert_contains_literal "$out" "Fen: ****/****/****/**** w - - 0 3"
assert_contains_literal "$out" "No legal moves."

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-pass-empty <<'UCI'
position fen 4/1r2/4/4 w - - 0 1
legal
UCI
)
assert_contains_literal "$out" "0000"

# pieceToCharTable=- used to disagree with the simpleSimulationBase debug check.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-no-chart <<'UCI'
position fen 8/8/8/4k3/4K3/8/1P6/8 w - - 0 1
isready
go depth 1
UCI
)
printf '%s\n' "$out" | grep -Eq '^bestmove [a-h][1-8][a-h][1-8]' || { echo "expected concrete bestmove"; exit 1; }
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

# Capturing the enemy commoner king in a crazyhouse-style drop variant ends the
# game by extinction and reloads with the same result.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-drops <<'UCI'
setoption name Verbosity value 2
position fen 8/8/4k3/4R3/8/4K3/8/8[] w - - 0 1 moves e5e6
d
isready
go depth 1
UCI
)
assert_contains_literal "$out" "Fen: 8/8/4R3/8/8/4K3/8/8[K] b - - 0 1"
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move black"
assert_contains_literal "$out" "bestmove (none)"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-drops <<'UCI'
setoption name Verbosity value 2
position fen 8/8/4R3/8/8/4K3/8/8[K] b - - 0 1
isready
go depth 1
UCI
)
assert_contains_literal "$out" "info string adjudication reason game_end result mate 0 side_to_move black"
assert_contains_literal "$out" "bestmove (none)"

# Crush variants must reject (pseudo/anti-)royal pieces and incompatible rules.
bad_ini=$(mktemp)
fsx_add_exit_cleanup 'rm -f "${bad_ini}"'
cat > "${bad_ini}" <<'INI'
[crush-royal:chess]
crushTurns = 2

[crush-royal-allow-checks:chess]
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-royal-nocheck:chess]
checking = false
crushTurns = 1

[crush-custom-royal:chess]
king = k:KN
crushTurns = 1
allowChecks = true
extinctionValue = loss
extinctionPieceTypes = k

[crush-negative:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = -1
extinctionValue = loss
extinctionPieceTypes = k

[crush-walling:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
wallingRule = static

[crush-gravity:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
gravity = south

[crush-toroidal:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
toroidal = true

[crush-hex:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
hexBoard = true

[crush-pseudo:chess]
king = -
castling = false
crushTurns = 1
pseudoRoyalTypes = q
startFen = 4q3/8/8/8/8/8/8/4Q3 w - - 0 1

[crush-anti:chess]
king = -
castling = false
crushTurns = 1
antiRoyalTypes = q
startFen = 4q3/8/8/8/8/8/8/4Q3 w - - 0 1

[crush-limit-no-turns:chess]
king = -
commoner = k
castlingKingPiece = k
crushLimit = 2

[crush-limit-negative:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = -1
extinctionValue = loss
extinctionPieceTypes = k

[crush-conflicts:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
surroundClaimRegion = e4
surroundClaimPiece = b
surroundClaimExtraTurn = true
forcedJumpContinuation = true
multimoves = 1 2
commitGates = true
potions = true
petrifyOnCaptureTypes = r
edgeInsertTypes = p
pieceDrops = true
laserGame = true

[crush-progressive:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
progressiveMultimove = true

[crush-automove:chess]
king = -
commoner = k
castling = false
crushTurns = 1
customPiece1 = s:K
pieceToCharTable = -
autoMoveTarget = s:k
autoMoveN = 3
extinctionValue = loss
extinctionPieceTypes = k
startFen = 4k2s/8/8/8/8/8/8/S3K3 w - - 0 1

[crush-simul-no-ext:chess]
king = -
commoner = k
castling = false
extinctionSimulValue = draw
INI
check_out=$("${ENGINE}" check "${bad_ini}" 2>&1 || true)
assert_contains_literal "$check_out" "crushTurns is incompatible with (pseudo/anti-)royal pieces."
assert_contains_literal "$check_out" "Variant 'crush-royal' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-royal-allow-checks' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-royal-nocheck' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-custom-royal' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns - Value must be in range"
assert_contains_literal "$check_out" "Variant 'crush-negative' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with wallingRule."
assert_contains_literal "$check_out" "Variant 'crush-walling' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with gravity."
assert_contains_literal "$check_out" "Variant 'crush-gravity' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is not supported on wrapped or hexagonal boards."
assert_contains_literal "$check_out" "Variant 'crush-toroidal' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-hex' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-pseudo' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "Variant 'crush-anti' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushLimit requires crushTurns > 0."
assert_contains_literal "$check_out" "Variant 'crush-limit-no-turns' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushLimit must be non-negative."
assert_contains_literal "$check_out" "Variant 'crush-limit-negative' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with surroundClaimExtraTurn."
assert_contains_literal "$check_out" "crushTurns is incompatible with forcedJumpContinuation."
assert_contains_literal "$check_out" "crushTurns is incompatible with multimove rules."
assert_contains_literal "$check_out" "Variant 'crush-progressive' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with autoMoveTarget."
assert_contains_literal "$check_out" "Variant 'crush-automove' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "extinctionSimulValue has no effect without extinctionValue."
assert_not_contains_literal "$check_out" "Variant 'crush-simul-no-ext' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with commitGates."
assert_contains_literal "$check_out" "Variant 'crush-conflicts' has invalid configuration. Skipping."
assert_contains_literal "$check_out" "crushTurns is incompatible with potions."
assert_contains_literal "$check_out" "crushTurns is incompatible with petrifyOnCaptureTypes and petrifyBlastPieces."
assert_contains_literal "$check_out" "crushTurns is incompatible with edgeInsertTypes."
assert_contains_literal "$check_out" "crushTurns is incompatible with laserGame."

# Undoing a clone or morphed rifle shot from a collapsing rim must keep perft
# divide identical to playing each sibling directly.
out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-clone <<'UCI'
position fen r7/8/8/8/4K3/8/8/8 b - - 0 1
go perft 2
UCI
)
assert_contains_literal "$out" "a8a1c: 0"
assert_contains_literal "$out" "a8a2c: 0"
assert_contains_literal "$out" "Nodes searched: 0"

out=$(run_uci "$ENGINE" "$FSX_TMP_INI" crush-rifle-morph <<'UCI'
position fen 8/8/5k2/8/r7/4K3/N7/8 b - - 0 1
go perft 3
UCI
)
assert_contains_literal "$out" "a4b4: 138"
assert_contains_literal "$out" "Nodes searched: 1586"

echo "Crush Chess regression tests passed"
