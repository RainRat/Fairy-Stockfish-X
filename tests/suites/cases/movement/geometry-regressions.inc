#!/bin/bash

set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/../../../.." && pwd)
export ROOT_DIR
source "${ROOT_DIR}/tests/lib/uci.sh"
setup_test_context "${1:-}" "${2:-}" "geometry regressions"

test_cylinder() {
  if ! variant_available "$ENGINE" cylinder "$VARIANTS"; then
    return 0
  fi

  local out
  out=$(run_perft cylinder "4k3/8/8/8/8/8/8/R3K3 w - - 0 1" 1)
  assert_contains "$out" "^a1h1: 1$"

  out=$(run_perft cylinder "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1" 1)
  assert_not_contains "$out" "^e1g1: 1$"
  assert_not_contains "$out" "^e1c1: 1$"

  if variant_available "$ENGINE" cylinder-castling "$VARIANTS"; then
    out=$(run_perft cylinder-castling "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1" 1)
    assert_contains "$out" "^e1g1: 1$"
    assert_contains "$out" "^e1c1: 1$"
  fi
}

test_toroidal_chess() {
  if ! variant_available "$ENGINE" toroidal-chess "$VARIANTS"; then
    return 0
  fi

  local out
  out=$(run_display toroidal-chess startpos)
  assert_contains "$out" "Fen: r1b2b1r/pp4pp/n1pqkp1n/3pp3/3PP3/N1PQKP1N/PP4PP/R1B2B1R w - - 0 1"

  out=$(run_perft toroidal-chess "1k6/8/8/8/8/8/4K3/R7 w - - 0 1" 1)
  assert_contains "$out" "^a1h1: 1$"
  assert_contains "$out" "^a1a8: 1$"

  out=$(run_perft toroidal-chess "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1" 1)
  assert_not_contains "$out" "^e1g1: 1$"
  assert_not_contains "$out" "^e1c1: 1$"
}

test_nightrider_evasion() {
  if ! variant_available "$ENGINE" nightrider "$VARIANTS"; then
    return 0
  fi

  local out
  out=$(run_uci "$ENGINE" "$VARIANTS" nightrider <<'EOF'
position fen k7/8/8/8/8/4K3/8/n1R5 w - - 0 1
go depth 1 searchmoves c1c2
EOF
)
  assert_contains "$out" "bestmove c1c2"

  out=$(run_uci "$ENGINE" "$VARIANTS" nightrider <<'EOF'
position fen k7/8/8/8/8/4K3/8/n1R5 w - - 0 1
go depth 1 searchmoves c1a1
EOF
)
  assert_contains "$out" "bestmove c1a1"

  out=$(run_uci "$ENGINE" "$VARIANTS" nightrider <<'EOF'
position fen k7/8/8/8/8/4K3/6n1/2R5 w - - 0 1
go depth 1 searchmoves c1c2
EOF
)
  assert_contains_literal "$out" "bestmove (none)"
}

test_move_morph() {
  if ! variant_available "$ENGINE" bishop-knight-morph-factor "$VARIANTS"; then
    return 0
  fi

  local out
  out=$(run_uci "$ENGINE" "$VARIANTS" bishop-knight-morph-factor <<'EOF'
position startpos moves g1f3
d
EOF
)
  assert_contains "$out" "Fen: rnbqkbnr/pppppppp/8/8/8/5B2/PPPPPPPP/RNBQKB1R b KQkq - 1 1"

  out=$(run_uci "$ENGINE" "$VARIANTS" bishop-knight-morph-factor <<'EOF'
position fen 4k3/8/8/8/8/8/8/2B1K3 w - - 0 1 moves c1g5
d
EOF
)
  assert_contains "$out" "Fen: 4k3/8/8/6N1/8/8/8/4K3 b - - 1 1"
}

test_edge_insert() {
  load_inline_variants <<'INI'
[edge-insert-demo:chess]
maxRank = 5
maxFile = e
pieceToCharTable = -
king = -
customPiece1 = a:mW
startFen = 5/5/5/5/5[AAAAAAAAAA] w - - 0 1
pieceDrops = true
mustDrop = true
checking = false
pushingStrength = a:5
pushFirstColor = either
pushingRemoves = shove
edgeInsertOnly = true
edgeInsertTypes = a
edgeInsertRegionWhite = a5 b5 c5 d5 e5 a1 a2 a3 a4 a5
edgeInsertFromWhite = top left
dropRegionWhite = a5 b5 c5 d5 e5 a1 a2 a3 a4 a5
INI

  local tmp_ini="${FSX_TMP_INI}"
  local out

  out=$(run_uci "$ENGINE" "$tmp_ini" edge-insert-demo <<'EOF'
position fen A4/5/5/5/5[AAAAAAAAA] w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^A@a4,b4: 1$"
  assert_contains "$out" "^A@b5,b4: 1$"

  out=$(run_uci "$ENGINE" "$tmp_ini" edge-insert-demo <<'EOF'
position fen A4/5/5/5/5[AAAAAAAAA] w - - 0 1 moves A@a4,b4
d
EOF
)
  assert_contains_literal "$out" "Fen: A4/A4/5/5/5[AAAAAAAA] b - - 0 1"

  out=$(run_uci "$ENGINE" "$tmp_ini" edge-insert-demo <<'EOF'
position fen A4/5/5/5/5[AAAAAAAAA] w - - 0 1 moves A@b5,b4
d
EOF
)
  assert_contains_literal "$out" "Fen: AA3/5/5/5/5[AAAAAAAA] b - - 0 1"

}

test_wrapped_push() {
  load_inline_variants <<'INI'
[wrapped-push-file:chess]
maxRank = 5
maxFile = e
pieceToCharTable = -
king = -
castling = false
checking = false
nMoveRule = 0
customPiece1 = a:mW
pushingStrength = a:6
pushFirstColor = either
pushingRemoves = shove
cylindrical = true
startFen = 5/5/a1Aaa/5/5 w - - 0 1

[wrapped-push-rank:chess]
maxRank = 5
maxFile = e
pieceToCharTable = -
king = -
castling = false
checking = false
nMoveRule = 0
customPiece1 = a:mW
pushingStrength = a:6
pushFirstColor = either
pushingRemoves = shove
toroidal = true
startFen = 2a2/2a2/2A2/5/2a2 w - - 0 1
INI

  local tmp_ini="${FSX_TMP_INI}"
  local out

  # The pushed chain ends on file A after wrapping from file E. The reverse
  # walk from the tail used raw file/rank subtraction and indexed a negative
  # file in do_move(), aborting debug builds during move generation.
  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-file <<'EOF'
position fen 5/5/a1Aaa/5/5 w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^c3d3: 1$" "push across the file seam is generated"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-file <<'EOF'
position fen 5/5/a1Aaa/5/5 w - - 0 1 moves c3d3
d
EOF
)
  assert_contains_literal "$out" "Fen: 5/5/aa1Aa/5/5 b - - 1 1" "file-seam push shifts the whole chain"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-file <<'EOF'
position fen 5/5/a1Aaa/5/5 w - - 0 1
go perft 3
d
EOF
)
  assert_contains "$out" "^Nodes searched: 192$" "file-seam push survives recursive do/undo"
  assert_contains_literal "$out" "Fen: 5/5/a1Aaa/5/5 w - - 0 1" "file-seam perft restores the root"

  # Same seam crossing on ranks: the tail lands on rank 1, so the reverse
  # rank step used to leave the board as well.
  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-rank <<'EOF'
position fen 2a2/2a2/2A2/5/2a2 w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^c3c4: 1$" "push across the rank seam is generated"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-rank <<'EOF'
position fen 2a2/2a2/2A2/5/2a2 w - - 0 1 moves c3c4
d
EOF
)
  assert_contains_literal "$out" "Fen: 2a2/2A2/5/2a2/2a2 b - - 1 1" "rank-seam push shifts the whole chain"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-rank <<'EOF'
position fen 2a2/2a2/2A2/5/2a2 w - - 0 1
go perft 3
d
EOF
)
  assert_contains "$out" "^Nodes searched: 192$" "rank-seam push survives recursive do/undo"
  assert_contains_literal "$out" "Fen: 2a2/2a2/2A2/5/2a2 w - - 0 1" "rank-seam perft restores the root"
}

test_wrapped_push_blocked_capture() {
  load_inline_variants <<'INI'
[wrapped-push-blocked:chess]
maxRank = 5
maxFile = e
pieceToCharTable = -
king = -
castling = false
checking = false
nMoveRule = 0
customPiece1 = a:W
pushingStrength = a:6
pushFirstColor = them
pushChainEnemyOnly = true
pushCaptureAgainstFriendlyBlocker = true
pushingRemoves = shove
cylindrical = true
startFen = 5/5/aaA1A/5/5 w - - 0 1
INI

  local tmp_ini="${FSX_TMP_INI}"
  local out

  # The chain starts on file A after wrapping from file E and ends in a
  # blocked capture against a friendly piece. undo_move() advances from the
  # destination to find the final source; raw file addition used to leave the
  # board on the file seam.
  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-blocked <<'EOF'
position fen 5/5/aaA1A/5/5 w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^e3a3: 1$" "blocked push across the file seam is generated"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-blocked <<'EOF'
position fen 5/5/aaA1A/5/5 w - - 0 1 moves e3a3
d
EOF
)
  assert_contains_literal "$out" "Fen: 5/5/AaA2/5/5 b - - 0 1" "blocked push captures across the seam"

  out=$(run_uci "$ENGINE" "$tmp_ini" wrapped-push-blocked <<'EOF'
position fen 5/5/aaA1A/5/5 w - - 0 1
go perft 4
d
EOF
)
  assert_contains "$out" "^Nodes searched: 2304$" "blocked push survives recursive do/undo"
  assert_contains_literal "$out" "Fen: 5/5/aaA1A/5/5 w - - 0 1" "blocked push perft restores the root"
}

test_dynamic_slider_simulation() {
  load_inline_variants <<'INI'
[loa-probe:chess]
customPiece1 = s:xQ
startFen = k7/6p1/6p1/6s1/8/8/8/4K2R w K - 0 1

[loa-control:loa-probe]
customPiece1 = s:Q

[loa-wrapped-friendly:chess]
pieceToCharTable = PNBRQK....D.....pnbrqk....d.....
cylindrical = true
customPiece1 = d:x{transparent_types: friendly}R
startFen = 7k/8/8/8/8/8/4K3/D1P4p w - - 0 1
INI

  local tmp_ini="${FSX_TMP_INI}"
  local out

  # The xQ slider travels exactly as many squares as there are pieces on its
  # line. Castling to g1 must use the post-move occupancy (four g-file pieces
  # after the king arrives) rather than the pre-move one (three).
  out=$(run_uci "$ENGINE" "$tmp_ini" loa-probe <<'EOF'
position startpos
go perft 1
EOF
)
  assert_not_contains "$out" "^e1g1: 1$" "castling through a simulated dynamic-slider attack"
  assert_contains "$out" "^Nodes searched: 14$" "dynamic-slider simulated occupancy node count"

  # A plain queen attacks g1 in both states, so castling stays illegal there.
  out=$(run_uci "$ENGINE" "$tmp_ini" loa-control <<'EOF'
position startpos
go perft 1
EOF
)
  assert_not_contains "$out" "^e1g1: 1$" "plain queen control still forbids castling"
  assert_contains "$out" "^Nodes searched: 13$" "plain queen control node count"

  # Friendly pieces are transparent to blockers but still count toward the
  # xR travel distance, matching non-wrapped dynamic-slider behavior.
  out=$(run_uci "$ENGINE" "$tmp_ini" loa-wrapped-friendly <<'EOF'
position startpos
go perft 1
EOF
)
  assert_contains "$out" "^a1d1: 1$" "wrapped dynamic slider counts transparent friendly pieces"
}

test_wrapped_nobi_drop() {
  load_inline_variants <<'INI'
[probe-tictactoe]
maxRank = 8
maxFile = 8
pieceToCharTable = -
king = -
immobile = p
startFen = 8/8/8/8/8/8/8/8[] w - - 0 1
pieceDrops = true
freeDrops = true
doubleStep = false
castling = false
stalemateValue = draw
immobilityIllegal = false
connectN = 3

[probe-kopano:probe-tictactoe]
mustDrop = true
openingSwapDrop = true
openingSwapMirrorMainDiagonal = true
freeDrops = true
connectN = 0
connectHorizontal = true
connectVertical = true
connectDiagonal = false
connectRegion1White = a*
connectRegion2White = h*
connectRegion1Black = *1
connectRegion2Black = *8
weakDiagonalConnect = true
reciprocalWeakConnectionDrop = true
weakCrosscutDropIllegal = true
nMoveRule = 0
passOnStalemate = true
startFen = 8/8/8/8/8/8/8/8[] w - - 0 1

[probe-konobi:probe-kopano]
weakConnectionNobiImpossible = true
cylindrical = true
INI

  local tmp_ini="${FSX_TMP_INI}"
  local out

  # The white stone on a4 is diagonally adjacent to g3 only after wrapping
  # over the file seam. Raw anchor+step arithmetic looked at off-board files
  # and concluded a strong follow-up existed, forbidding the drop.
  out=$(run_uci "$ENGINE" "$tmp_ini" probe-konobi <<'EOF'
position fen 8/8/8/8/P4p2/8/7P/1P3P1p[Pp] w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^P@g3: 1$" "wrapped-file strong follow-up is blocked by the stone on a4"
  assert_contains "$out" "^Nodes searched: 51$" "wrapped konobi drop set"

  # Control: without that wrapped neighbour the drop stays forbidden.
  out=$(run_uci "$ENGINE" "$tmp_ini" probe-konobi <<'EOF'
position fen 8/8/8/8/5p2/8/7P/1P3P1p[Pp] w - - 0 1
go perft 1
EOF
)
  assert_not_contains "$out" "^P@g3: 1$" "wrapped follow-up control without the a4 stone"
}

test_hole_squares() {
  load_inline_variants <<'INI'
[hole-squares:chess]
castling = false

[hole-hopper:chess]
customPiece1 = h:gR
castling = false
INI

  local out with_hole_key without_hole_key after_move
  out=$(run_uci "$ENGINE" "$FSX_TMP_INI" hole-squares <<'EOF'
position fen 7k/8/8/8/R2_1p2/8/8/4K3 w - - 0 1
d
go perft 1
EOF
)
  assert_contains_literal "$out" "Fen: 7k/8/8/8/R2_1p2/8/8/4K3 w - - 0 1" "hole square FEN round-trip"
  assert_contains "$out" "^a4e4: 1$" "rook slides through hole square"
  assert_contains "$out" "^a4f4: 1$" "rook captures beyond hole square"
  assert_not_contains "$out" "^a4d4: 1$" "piece cannot land on hole square"
  with_hole_key=$(sed -n 's/^Key: //p' <<<"$out" | head -n1)

  out=$(run_uci "$ENGINE" "$FSX_TMP_INI" hole-hopper <<'EOF'
position fen 7k/8/8/8/H2_1p2/8/8/4K3 w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^a4g4: 1$" "hopper crosses an empty hole square"
  assert_not_contains "$out" "^a4d4: 1$" "hopper cannot land on hole square"

  out=$(run_uci "$ENGINE" "$FSX_TMP_INI" hole-squares <<'EOF'
position fen 7k/8/8/8/R4p2/8/8/4K3 w - - 0 1
d
EOF
)
  without_hole_key=$(sed -n 's/^Key: //p' <<<"$out" | head -n1)
  [[ -n "$with_hole_key" && -n "$without_hole_key" && "$with_hole_key" != "$without_hole_key" ]] \
    || fsx_error "hole-square Zobrist key" "$LINENO"

  after_move=$(run_uci "$ENGINE" "$FSX_TMP_INI" hole-squares <<'EOF'
position fen 7k/8/8/8/R2_1p2/8/8/4K3 w - - 0 1 moves a4e4
d
EOF
)
  assert_contains_literal "$after_move" "Fen: 7k/8/8/8/3_Rp2/8/8/4K3 b - - 1 1" "hole persists after move"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position startpos
go perft 1
EOF
)
  assert_not_contains "$out" "^e1g1: 1$" "Cheshire disables castling"
  assert_not_contains "$out" "^e1c1: 1$" "Cheshire disables castling"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 7k/8/8/8/8/8/8/4K3 w E - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^e1h4: 1$" "Cheshire king has one queen-like first move"
  [[ $(grep -c '^e1f1: 1$' <<<"$out") -eq 1 ]] \
    || fsx_error "Cheshire does not duplicate the king's ordinary first-move targets" "$LINENO"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 7k/8/8/8/8/3_4/3P4/7K w - - 0 1
go perft 1
EOF
)
  assert_contains "$out" "^d2d4: 1$" "Cheshire pawn may pass over a hole"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 7k/8/8/8/3p4/4_3/4P3/7K w - - 0 1 moves e2e4
d
go perft 1
EOF
)
  assert_contains_literal "$out" "Fen: 7k/8/8/8/3pP3/4_3/4_3/7K b - - 0 1" "double-step across hole does not grant en passant onto hole"
  assert_not_contains "$out" "^d4e3: 1$" "en passant cannot land on a hole"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 7k/8/8/8/3pP3/4_3/8/7K b - e3 0 1
d
go perft 1
EOF
)
  assert_contains_literal "$out" "Fen: 7k/8/8/8/3pP3/4_3/8/7K b - - 0 1" "FEN en passant right on a hole is discarded"
  assert_not_contains "$out" "^d4e3: 1$" "parsed en passant cannot land on a hole"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 3k4/p7/8/8/8/3_4/8/3R3K b - - 0 1
go perft 1
EOF
)
  assert_not_contains "$out" "^a7a6: 1$" "Cheshire check passes through a hole"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position startpos moves e2e4 a7a6 e1e3
d
EOF
)
  assert_contains_literal "$out" "Fen: rnbqkbnr/_ppppppp/p7/8/4P3/4K3/PPPP_PPP/RNBQ_BNR b e - 1 2" "Cheshire marks every vacated square as a hole"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position fen 7k/8/8/8/8/8/8/4K3 w E - 0 1 moves e1e2 h8h7
go perft 1
EOF
)
  assert_not_contains "$out" "^e2h5: 1$" "Cheshire king cannot reuse its queen-like first move"

  out=$(run_uci "$ENGINE" "$VARIANTS" cheshire <<'EOF'
position startpos
go perft 3
d
EOF
)
  assert_contains "$out" "^Nodes searched: 8374$" "Cheshire recursive hole-state perft"
  assert_contains_literal "$out" "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w Ee - 0 1" "perft restores the Cheshire root position"
}

test_cylinder
test_toroidal_chess
test_nightrider_evasion
test_move_morph
test_edge_insert
test_wrapped_push
test_wrapped_push_blocked_capture
test_dynamic_slider_simulation
test_wrapped_nobi_drop
test_hole_squares
