#!/bin/bash

set -euo pipefail

error() {
  echo "parser regression test failed on line $1"
  exit 1
}
trap 'error ${LINENO}' ERR

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

ENGINE=$(default_engine "${1:-}")

cd "${ROOT_DIR}"

tmp_ini=$(mktemp)
fsx_add_exit_cleanup 'rm -f "${tmp_ini}"'

spaces='   '
cat > "${tmp_ini}" <<INI
[ptbg-no-semicolon:chess]
pieceDrops = true
dropRegionWhite = P(a8)

[tuple-nonsquare:chess]
maxRank = 8
maxFile = 5
castling = false
doubleStep = false
customPiece1 = a:m(7,0)
startFen = 5/5/5/5/5/5/5/A4 w - - 0 1

[parse-error-empty-fields:chess]
piecePoints =
promotionLimit =
priorityDropTypes =
virtualDropLimit =

[parse-error-empty-piece-set:chess]
promotionPieceTypes =

[parse-error-empty-drop-map:chess]
dropPieceTypes =

[parse-error-empty-hostage:chess]
hostageExchange =

[parse-error-drop-map-missing-colon:chess]
dropPieceTypes = p q

[parse-error-hostage-missing-colon:chess]
hostageExchange = p

[named-custom-piece-hint:chess]
falcon = a:W

[nnue-alias:chess]
nnueAlias = nn-

[bad-type-diagnostics:chess]
pointsRuleCaptures = invalid
captureToHandSide = invalid
pushFirstColor = invalid
pushingRemoves = invalid
trapProtection = invalid
changingColorTrigger = invalid

[walling-seirawan:chess]
wallingRule = duck
seirawanGating = true

[walling-potions:chess]
wallingRule = duck
potions = true

[duck-petrify:chess]
wallingRule = duck
petrifyOnCaptureTypes = p

[walling-freedrops:chess]
wallingRule = duck
freeDrops = true

[wall-or-move-arrow:chess]
wallingRule = arrow
wallOrMove = true

[toroidal-connect:chess]
toroidal = true
connectN = 4

[toroidal-connect-nxn:chess]
toroidal = true
connectNxN = 2

[toroidal-pushing:chess]
toroidal = true
pushingStrength = q:1

[toroidal-maxrider:chess]
toroidal = true
customPiece1 = a:mzQ

[cylindrical-collinear:chess]
cylindrical = true
collinearN = 3

[adjacent-castling-warning:chess]
maxRank = 6
maxFile = f
castling = true
castlingKingFile = d
castlingKingsideFile = e
castlingQueensideFile = b
startFen = rbnkbr/pppppp/6/6/PPPPPP/RBNKBR w KQkq - 0 1

[promotion-by-result-piece:chess]
promotionPieceTypes = q r n
promotionRegionWhite = Q(a8);R(b8);*(*8)
startFen = 4k3/PP6/8/8/8/8/8/7K w - - 0 1

[promotion-by-result-piece-typed-only:chess]
promotionPieceTypes = q r
promotionRegionWhite = Q(a8)
startFen = 4k3/P7/8/8/8/8/8/7K w - - 0 1

[promotion-region-bare-bitboard:chess]
promotionPieceTypes = q r
promotionRegionWhite = *8
startFen = 4k3/1P6/8/8/8/8/8/7K w - - 0 1

[promotion-pawn-clear:chess]
promotionPawnTypes = -

[invalid-piece-token-garbage:chess]
rook = rxyz

[invalid-piece-removal-trailing:chess]
customPiece1 = - trailing

[invalid-king-removal-trailing:chess]
king = - trailing

[piecegroup-dash-parent:chess]
promotionRegion = a8
promotionPieceTypes = q
startFen = 8/P7/8/8/8/8/8/4k2K w - - 0 1

[piecegroup-dash-child:piecegroup-dash-parent]
promotionRegion = - garbage

[negative-promotion-limit:chess]
promotionLimit = p:-1

[invalid-multimoves:chess]
multimoves = 1 0

[overflow-multimoves:chess]
multimoves = 2147483647

[overflow-multimove-cycle:chess]
multimoves = 1073741824 1073741824

[negative-drop-no-doubled-count:chess]
dropNoDoubledCount = -1

[negative-potion-cooldown:chess]
freezeCooldown = -1

[overflow-potion-cooldown:chess]
jumpCooldown = 65536

[invalid-nfold-negative:chess]
nFoldRule = -1

[invalid-nfold-immediate-negative:chess]
nFoldRuleImmediate = -1

[invalid-remove-connect-n:chess]
removeConnectN = -1

[invalid-connect-group:chess]
connectGroup = -2

[invalid-nmove-immediate-negative:chess]
nMoveRuleImmediate = -1

[invalid-nmove-immediate-overflow:chess]
nMoveRuleImmediate = 1073741825

[invalid-nmove-negative:chess]
nMoveRule = -1

[invalid-nmove-overflow:chess]
nMoveRule = 1073741825

[invalid-promotion-rank-offboard:chess]
promotionRank = 9

[invalid-double-step-rank-offboard:chess]
doubleStepRank = 9

[invalid-double-step-rank-min-offboard:chess]
doubleStepRankMin = 9

[invalid-pawntypes-pieceless]
king = -
pawnTypes = *

[invalid-connect-n-too-large:chess]
connectN = 9

[invalid-connect-nxn-too-large:chess]
connectNxN = 9

[invalid-bool-retain:chess]
king = -
potions = true

[initial-capture-betza:chess]
customPiece1 = a:ciW

[invalid-bool-retain-child:invalid-bool-retain]
potions = maybe
wallingRule = duck

[castling-trailing-garbage:chess]
castling = - garbage

[two-boards-trailing-space-bool:chess]
twoBoards = true${spaces}

[capture-type-trailing-space-enum:chess]
captureType = hand${spaces}
startFen = r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1

[legacy-castling-rook-piece:chess]
castlingRookPiece = r

[invalid-maxrank:chess]
maxRank = z

[hostage-exchange-invalid:chess]
hostageExchange = p:p q:!

[capture-forbidden-invalid:chess]
captureForbidden = p:q q:r bad

[capture-forbidden-empty:chess]
captureForbidden =

[capture-allowed-empty:chess]
captureAllowed =

[remove-connect-conn:fairy]
maxRank = 3
maxFile = 3
connectN = 3
removeConnectN = 3
pieceToCharTable = -
king = -
immobile = p
startFen = 3/3/3[PPPPPpppp] w - - 0 1
pieceDrops = true

[remove-connect-pseudoroyal:fairy]
maxRank = 3
maxFile = 3
removeConnectN = 3
pieceToCharTable = -
king = -
pseudoRoyalTypes = p
startFen = 3/3/P2 w - - 0 1

[wrapped-connect-group:fairy]
maxRank = 1
maxFile = d
toroidal = true
pieceToCharTable = -
king = -
customPiece1 = s:m
connectPieceTypes = s
connectGroup = 3
connectHorizontal = true
connectVertical = false
connectDiagonal = false
nMoveRule = 0
startFen = S1SS w - - 0 1

[wrapped-connect-nxn:fairy]
maxRank = 3
maxFile = c
toroidal = true
pieceToCharTable = -
king = -
customPiece1 = s:m
connectNxN = 2
connectPieceTypes = s
connectHorizontal = true
connectVertical = true
connectDiagonal = true
nMoveRule = 0
startFen = S1S/3/S1S w - - 0 1

[wrapped-remove-connect:fairy]
maxRank = 1
maxFile = d
toroidal = true
pieceToCharTable = -
king = -
customPiece1 = s:m
pieceDrops = true
immobile = s
removeConnectN = 3
removeConnectNByType = true
startFen = S2S[S] w - - 0 1

[hex-weak-crosscut:fairy]
maxRank = 5
maxFile = 5
hexBoard = true
pieceToCharTable = -
king = -
pieceDrops = true
mustDrop = true
customPiece1 = s:m
weakCrosscutDropIllegal = true
startFen = ****1/***2/**3/*4/5[SSSSSSSSSSSSSSSsssssssssssssss] b - - 0 1

[bad-laser-piece:fairy]
laserGame = true
laser_notapiece = R/D/D/L

[bad-laser-faces:fairy]
laserGame = true
laser_p = R/D/D/L/S

[bad-portal-fallback:fairy]
laserGame = true
laserPortalFallback = I

[bad-static-manual-laser:fairy]
laserGame = true
laserAutoFire = false
laserEmitters = white@a1:0

[bad-selected-static-laser:fairy]
laserGame = true
laserFireSelectedEmitter = true
laserEmitters = white@a1:0

[bad-orientation-count-zero:fairy]
orientedPieceTypes = p
orientationCounts = p:0

[bad-orientation-count-malformed:fairy]
orientedPieceTypes = p
orientationCounts = p

[bad-stacking-piece:fairy]
stackedPieceType = p:?

[bad-laser-square:fairy]
laserGame = true
laserEmitters = white@a10x:0

[bad-laser-empty-emitter:fairy]
laserGame = true
laserEmitters = white@a1:0,   ,black@a8:2

[bad-laser-huge-rank:fairy]
laserGame = true
laserEmitters = white@a999999999999999999999999999999:0

[bad-laser-huge-direction:fairy]
laserGame = true
laserEmitters = white@a1:999999999999999999999999999999

[bad-huge-orientation-count:fairy]
customPiece1 = a:K
orientedPieceTypes = a
orientationCounts = a:999999999999999999999999999999

[laser-rank10:fairy]
laserGame = true
maxFile = a
maxRank = 10
pieceToCharTable = -
king = -
checking = false
castling = false
startFen = 1/1/1/1/1/1/1/1/1/1 w - - 0 1
laserEmitters = white@a10:0

[bad-laser-gating:fairy]
laserGame = true
gating = true

[bad-multiple-piece-emitters:fairy]
laserGame = true
customPiece1 = a:K
customPiece2 = b:K
orientedPieceTypes = a b
laserEmitters = piece:a, piece:b

[bad-non-oriented-piece-emitter:fairy]
laserGame = true
laserEmitters = piece:k

[bad-laser-topology:fairy]
laserGame = true
cylindrical = true

[flip-xiangqi-royal:xiangqi]
flipEnclosedPieces = quadwrangle

[flip-knightmate-royal:knightmate]
flipEnclosedPieces = quadwrangle

[royal-mobility-custom:chess]
king = g:R
startFen = g7/8/8/8/8/8/8/4G3 w - - 0 1
mobilityRegionWhiteKing = *1

[royal-mobility-custom-free:chess]
king = g:R
startFen = g7/8/8/8/8/8/8/4G3 w - - 0 1
INI

printf '%s
' '[trailing-rank-space:chess]' 'maxRank = 8 ' >> "${tmp_ini}"

echo "parser regression tests started"

bad_betza_ini=$(mktemp)
betza_parser_ini=$(mktemp)
bad_hopper_brace_ini=$(mktemp)
bad_rider_range_ini=$(mktemp)
bad_leading_range_ini=$(mktemp)
bad_rank_wildcard_ini=$(mktemp)
twochar_hint_ini=$(mktemp)
bad_hopper_type_ini=$(mktemp)
bad_hopper_numeric_ini=$(mktemp)
capture_allowed_only_ini=$(mktemp)
dropnomate_alias_ini=$(mktemp)
bad_rider_range_val_ini=$(mktemp)
bad_tuple_atom_ini=$(mktemp)
bad_hook_ini=$(mktemp)
unsupported_bent_rose_modifier_ini=$(mktemp)
bad_ini_syntax_option_ini=$(mktemp)
bad_check_counting_ini=$(mktemp)
bad_hopper_minmax_ini=$(mktemp)
bad_hopper_entry_ini=$(mktemp)
bad_piece_value_ini=$(mktemp)
unknown_option_ini=$(mktemp)
bad_royal_betza_ini=$(mktemp)
bad_unmatched_closer_ini=$(mktemp)
bad_none_result_ini=$(mktemp)
bad_extinction_overlap_ini=$(mktemp)
royal_blast_ini=$(mktemp)
nonking_ini=$(mktemp)
wrapped_support_ini=$(mktemp)
fsx_add_exit_cleanup 'rm -f "${tmp_ini}" "${bad_betza_ini}" "${betza_parser_ini}" "${bad_hopper_brace_ini}" "${bad_rider_range_ini}" "${bad_leading_range_ini}" "${bad_rank_wildcard_ini}" "${twochar_hint_ini}" "${bad_hopper_type_ini}" "${bad_hopper_numeric_ini}" "${capture_allowed_only_ini}" "${dropnomate_alias_ini}" "${bad_rider_range_val_ini}" "${bad_tuple_atom_ini}" "${bad_hook_ini}" "${unsupported_bent_rose_modifier_ini}" "${bad_ini_syntax_option_ini}" "${bad_check_counting_ini}" "${bad_hopper_minmax_ini}" "${bad_hopper_entry_ini}" "${bad_piece_value_ini}" "${unknown_option_ini}" "${bad_royal_betza_ini}" "${bad_unmatched_closer_ini}" "${bad_none_result_ini}" "${bad_extinction_overlap_ini}" "${royal_blast_ini}" "${nonking_ini}" "${wrapped_support_ini}"'

cat > "${bad_betza_ini}" <<'INI'
[custom-piece-missing-betza:chess]
customPiece1 = a:
INI

# Explicit initial captures are rejected (including bent sliders); implicit
# defaults stay usable as quiet-only moves. A stray tuple closer must not widen
# a leaper into an unlimited rider.
cat > "${betza_parser_ini}" <<'INI'
[initial-capture-default:chess]
customPiece1 = a:iW
pieceToCharTable = PNBRQ............A...Kpnbrq............a...k
startFen = 4k3/8/8/8/8/8/8/A3K3 w - - 0 1

[initial-capture-bent-o:chess]
customPiece1 = a:ciO

[initial-capture-bent-m:chess]
customPiece1 = a:ciM

[stray-tuple-closer:chess]
customPiece1 = a:(2,1))
INI

cat > "${bad_hopper_brace_ini}" <<'INI'
[hopper-missing-brace:chess]
customPiece1 = a:R{hurdles: 1,1
INI

cat > "${bad_rider_range_ini}" <<'INI'
[rider-missing-bracket:chess]
customPiece1 = a:R[3-
INI

cat > "${bad_leading_range_ini}" <<'INI'
[rider-leading-range:chess]
customPiece1 = a:2R
INI

cat > "${bad_rank_wildcard_ini}" <<'INI'
[piecegroup-rank-wildcard-reject:chess]
promotionRegion = P(a1*)
INI

cat > "${twochar_hint_ini}" <<'INI'
[named-custom-piece-hint-twochar:chess]
falcon = P':W
INI

cat > "${bad_hopper_type_ini}" <<'INI'
[bad-hopper-type:chess]
customPiece1 = d:{hurdles: 1,1; pre: 1,*; post: 1,1; hurdle_types: enemy,bogus}R
INI

cat > "${bad_hopper_numeric_ini}" <<'INI'
[bad-hopper-numeric:chess]
customPiece1 = d:{hurdles: abc,1; pre: 1,*}R
INI

cat > "${capture_allowed_only_ini}" <<'INI'
[capture-allowed-only:chess]
king = -
checking = false
captureAllowed = *:p
startFen = 8/3p4/8/8/3Q2n1/8/8/8 w - - 0 1

[capture-merge-parent:chess]
captureForbidden = p:q p:r

[capture-merge-child:capture-merge-parent]
captureAllowed = p:q

[capcolor-parent:chess]
captureForbiddenWhite = r:n

[capcolor-child:capcolor-parent]

[capallow-white-only:chess]
captureAllowedWhite = r:n

[capture-allowed-none:chess]
captureAllowed = p:-

[capcolor-merge-parent:chess]
captureForbiddenWhite = r:n

[capcolor-merge-child:capcolor-merge-parent]
captureForbidden = p:q
INI

cat > "${bad_rider_range_val_ini}" <<'INI'
[rider-range-val-1:chess]
customPiece1 = a:N[3-5]

[rider-range-val-2:chess]
customPiece2 = b:R[-3]

[rider-range-val-3:chess]
customPiece3 = c:R[5-3]

[rider-range-val-4:chess]
customPiece4 = d:R[300-]
INI

cat > "${bad_tuple_atom_ini}" <<'INI'
[tuple-atom-1:chess]
customPiece1 = a:(1)

[tuple-atom-2:chess]
customPiece2 = b:(x,2)

[tuple-atom-3:chess]
customPiece3 = c:(0,0)

[tuple-atom-4:chess]
customPiece4 = d:(999,1)
INI

cat > "${bad_hook_ini}" <<'INI'
[bad-hook-leg:chess]
customPiece1 = h:0
hookMoves = h:X

[bad-hook-geometry:chess]
customPiece1 = h:0
hookMoves = h:sB-R

[bad-hook-limit:chess]
customPiece1 = h:0
hookMoves = h:R-R:3

[bad-hook-no-turn:chess]
customPiece1 = h:0
hookMoves = h:fR-bR

[bad-twostep-empty-list:chess]
customPiece1 = l:0
twoStepMoves = l:,

[bad-twostep-repeated-comma:chess]
customPiece1 = l:0
twoStepMoves = l:N>N,,E>E

[hook-bounded-diagonal-legs:chess]
customPiece1 = h:0
hookMoves = h:B2-R
castling = false

[bad-two-leg-mandatory-demotion:chess]
customPiece1 = h:0
hookMoves = h:R-R
mandatoryPiecePromotion = true
pieceDemotion = true
promotedPieceType = p:h

[bad-hook-wrapped:chess]
king = -
customPiece1 = h:0
hookMoves = h:R-R
cylindrical = true
startFen = 8/8/8/8/4H3/8/8/8 w - - 0 1
immobile = -
castling = false
doubleStep = false

[bad-hook-toroidal:chess]
customPiece1 = h:0
hookMoves = h:R-R
toroidal = true

[bad-hook-suffix:chess]
customPiece1 = h:0
hookMoves = h:R-R:2

[hook-twoboards-single:chess]
customPiece1 = h:0
hookMoves = h:R-R
twoBoards = true

[bad-twostep-twoboards:chess]
customPiece1 = l:0
twoStepMoves = l:N>N
twoBoards = true

[hook-parent:chess]
customPiece1 = h:0
castling = false

[bad-inherited-hook-wrapped:hook-parent]
hookMoves = h:R-R
cylindrical = true

[bad-inherited-lion-twoboards:hook-parent]
twoStepMoves = h:N>N
twoBoards = true

[hook-clear-parent:chess]
customPiece1 = h:0
hookMoves = h:R-R

[inherited-hook-cleared:hook-clear-parent]
hookMoves = h:-
twoBoards = true
castling = false

[lion-clear-parent:chess]
customPiece1 = l:0
twoStepMoves = l:N>N

[inherited-lion-cleared:lion-clear-parent]
twoStepMoves = l:-
twoBoards = true
castling = false

[bad-bare-king-without-royals:chess]
bareKingRule = true

[bare-king-with-royals:chess]
bareKingRule = true
pseudoRoyalTypes = k

[bad-bare-king-cleared-royals:bare-king-with-royals]
pseudoRoyalTypes = -
INI

cat > "${unsupported_bent_rose_modifier_ini}" <<'INI'
[unsupported-bent-1:chess]
customPiece1 = a:jO

[unsupported-rose-1:chess]
customPiece2 = b:j@
INI

cat > "${bad_ini_syntax_option_ini}" <<'INI'
[bad-ini-syntax:chess]
badOptionWithoutEquals
INI

cat > "${bad_check_counting_ini}" <<'INI'
[bad-check-counting:chess]
checking = false
checkCounting = true
startFen = 4k3/8/8/8/8/8/8/4K3 w - - 0 1
INI

# Stalemate, checkmate and repetition results have no valid "none" meaning:
# VALUE_NONE would surface as a bogus near-maximum score in adjudication
# and search. Per-color forms are covered too.
cat > "${bad_none_result_ini}" <<'INI'
[bad-stalemate-none:chess]
stalemateValue = none

[bad-checkmate-none:chess]
checkmateValue = none

[bad-nfold-none:chess]
nFoldValue = none

[bad-stalemate-none-white:chess]
stalemateValueWhite = none

[bad-connect-none:chess]
connectValue = none

[bad-points-none:chess]
pointsGoalValue = none

[bad-points-simul-none:chess]
pointsGoalSimulValueByMostPoints = none

[bad-nmove-hard-limit-none:chess]
nMoveHardLimitRuleValue = none
INI

cat > "${bad_hopper_minmax_ini}" <<'INI'
[bad-hopper-minmax:chess]
customPiece1 = a:{hurdles:3,1}R
INI

cat > "${bad_hopper_entry_ini}" <<'INI'
[bad-hopper-empty:chess]
customPiece1 = a:R{}

[bad-hopper-separator:chess]
customPiece1 = b:R{hurdles:1,1;;post:1,1}
INI

cat > "${bad_piece_value_ini}" <<'INI'
[bad-piece-value:chess]
pieceValueMg = p:not_an_int
INI

cat > "${unknown_option_ini}" <<'INI'
[unknown-option:chess]
pieceDrop = true
laserFutureOption = true
INI

cat > "${bad_royal_betza_ini}" <<'INI'
[bad-royal-betza:chess]
king = k:R[
INI

cat > "${bad_unmatched_closer_ini}" <<'INI'
[bad-hopper-close:chess]
customPiece1 = a:}

[bad-rider-close:chess]
customPiece1 = a:]
INI

cat > "${bad_extinction_overlap_ini}" <<'INI'
[bad-extinction-pseudo-overlap:chess]
extinctionValue = loss
extinctionPieceTypes = p
pseudoRoyalTypes = p
pseudoRoyalValue = win

[extinction-pseudo-same:chess]
extinctionValue = loss
extinctionPieceTypes = p
pseudoRoyalTypes = p
pseudoRoyalValue = loss
INI

cat > "${dropnomate_alias_ini}" <<'INI'
[nc-alias-legacy:minishogi]
shogiPawnDropMateIllegal = true
startFen = 2k2/5/2K2/5/1R1R1[P] w - - 0 1

[nc-alias-newkey:minishogi]
dropNoCheckmate = p
startFen = 2k2/5/2K2/5/1R1R1[P] w - - 0 1

[nc-alias-optout:nc-alias-legacy]
shogiPawnDropMateIllegal = false

[nc-alias-newoptout:nc-alias-newkey]
shogiPawnDropMateIllegal = false
INI

cat > "${royal_blast_ini}" <<'INI'
[royal-blast-allowed:chess]
checking = true
blastOnCapture = true
castling = false
startFen = 4r2k/8/8/8/8/4p3/3Qp3/4K3 w - - 0 1
INI

check_output=$("${ENGINE}" check "${bad_betza_ini}" 2>&1 || true)
assert_contains "${check_output}" "customPiece1 - Missing Betza move notation"

initial_capture_output=$("${ENGINE}" check "${tmp_ini}" 2>&1 || true)
assert_contains "${initial_capture_output}" "Initial capture Betza moves are not supported in 'ciW'"

betza_output=$("${ENGINE}" check "${betza_parser_ini}" 2>&1 || true)
# Implicit defaults are narrowed to quiet-only, matching the engine's initial-move path;
# shipped [alterga] relies on that and is covered by check src/variants.ini and perft.
assert_not_contains_literal "${betza_output}" "Initial capture Betza moves are not supported in 'iW'"
assert_contains_literal "${betza_output}" "Initial capture Betza moves are not supported in 'ciO'"
assert_contains_literal "${betza_output}" "Initial capture Betza moves are not supported in 'ciM'"
assert_contains_literal "${betza_output}" "Invalid Betza notation in '(2,1))': unexpected ')'"

assert_contains_literal "${initial_capture_output}" "connectGroup must be -1, 0, or a positive group size."
assert_contains_literal "${initial_capture_output}" "multimoves - Derived cycle exceeds the supported int range."
assert_contains_literal "${initial_capture_output}" "dropNoDoubledCount - Invalid negative value."
assert_contains_literal "${initial_capture_output}" "Potion cooldown must be between 0 and 65535."
assert_contains_literal "${initial_capture_output}" "nFoldRule cannot be negative."
assert_contains_literal "${initial_capture_output}" "nFoldRuleImmediate cannot be negative."
assert_contains_literal "${initial_capture_output}" "removeConnectN - Value must be in range [0,"
assert_contains_literal "${initial_capture_output}" "nMoveRule must be between 0 and 107374182."
assert_contains_literal "${initial_capture_output}" "nMoveRuleImmediate must be between 0 and 107374182."
assert_contains_literal "${initial_capture_output}" "Inconsistent settings: promotionRank > maxRank."
assert_contains_literal "${initial_capture_output}" "Inconsistent settings: doubleStepRank > maxRank."
assert_contains_literal "${initial_capture_output}" "Inconsistent settings: doubleStepRankMin > maxRank."
assert_contains_literal "${initial_capture_output}" "pawnTypes - Invalid syntax."
assert_contains_literal "${initial_capture_output}" "connectN must be between 0 and the largest board dimension."
assert_contains_literal "${initial_capture_output}" "pointsRuleCaptures - Invalid value invalid for type PointsRule"
assert_contains_literal "${initial_capture_output}" "captureToHandSide - Invalid value invalid for type TransferSide"
assert_contains_literal "${initial_capture_output}" "pushFirstColor - Invalid value invalid for type PushFirstColor"
assert_contains_literal "${initial_capture_output}" "pushingRemoves - Invalid value invalid for type PushRemoval"
assert_contains_literal "${initial_capture_output}" "trapProtection - Invalid value invalid for type TrapProtection"
assert_contains_literal "${initial_capture_output}" "changingColorTrigger - Invalid value invalid for type ColorChangeTrigger"
assert_contains_literal "${initial_capture_output}" "connectNxN must be -1, 0, or no larger than the smallest board dimension."
assert_contains_literal "${initial_capture_output}" "laser_notapiece - Unknown piece symbol: notapiece"
assert_contains_literal "${initial_capture_output}" "laser_p - Too many laser outcome faces: expected 4."
assert_contains_literal "${initial_capture_output}" "laserPortalFallback must be a non-portal laser outcome."

# Royal detection: xiangqi (kingType = WAZIR) and knightmate (kingType = KNIGHT,
# knights removed) must be validated as royal-bearing like any other king.
assert_contains_literal "${initial_capture_output}" "Can not use kings with flipEnclosedPieces."
[[ $(grep -c "Can not use kings with flipEnclosedPieces." <<<"${initial_capture_output}") -ge 2 ]]

# mobilityRegion<Color>King follows the piece that is actually royal, so a
# custom royal honours it instead of writing the unused KING slot.
royal_free_nodes=$(run_uci "${ENGINE}" "${tmp_ini}" royal-mobility-custom-free <<'UCI' | sed -n 's/^Nodes searched: //p'
position startpos
go perft 1
UCI
)
royal_region_nodes=$(run_uci "${ENGINE}" "${tmp_ini}" royal-mobility-custom <<'UCI' | sed -n 's/^Nodes searched: //p'
position startpos
go perft 1
UCI
)
[[ "${royal_free_nodes}" == "12" && "${royal_region_nodes}" == "6" ]]
assert_contains_literal "${initial_capture_output}" "laserAutoFire = false requires a piece laser emitter."
assert_contains_literal "${initial_capture_output}" "laserFireSelectedEmitter is incompatible with static laser emitters."
assert_contains_literal "${initial_capture_output}" "orientationCounts - Invalid orientation count: 0"
assert_contains_literal "${initial_capture_output}" "orientationCounts - Malformed entry: p"
assert_contains_literal "${initial_capture_output}" "stackedPieceType - Invalid syntax."
assert_contains_literal "${initial_capture_output}" "laserEmitters - Invalid square coordinates: a10x"
assert_contains_literal "${initial_capture_output}" "laserEmitters - Malformed token: "
assert_contains_literal "${initial_capture_output}" "laserEmitters - Invalid square coordinates: a999999999999999999999999999999"
assert_contains_literal "${initial_capture_output}" "laserEmitters - Invalid direction: 999999999999999999999999999999"
assert_contains_literal "${initial_capture_output}" "orientationCounts - Invalid orientation count: 999999999999999999999999999999"
assert_contains_literal "${initial_capture_output}" "laserGame is incompatible with legacy gating"
assert_contains_literal "${initial_capture_output}" "laserEmitters - Multiple piece emitters are not supported."
assert_contains_literal "${initial_capture_output}" "laserEmitters - Piece emitter must be an oriented piece type: k"
assert_contains_literal "${initial_capture_output}" "laserGame is not supported on wrapped or hexagonal boards."
assert_contains_literal "${initial_capture_output}" "customPiece1 - Invalid syntax."
assert_contains_literal "${initial_capture_output}" "king - Invalid syntax."
assert_contains_literal "${initial_capture_output}" "dropPieceTypes - Invalid syntax."
assert_contains_literal "${initial_capture_output}" "hostageExchange - Invalid mapping token: p"
assert_not_contains_literal "${initial_capture_output}" "Unknown option ignored: nnueAlias"

laser_rank10_output=$(run_uci "$ENGINE" "$tmp_ini" "laser-rank10" </dev/null 2>&1 || true)
assert_contains "${laser_rank10_output}" "^info string variant laser-rank10 "

wrapped_support_output=$("${ENGINE}" check "${wrapped_support_ini}" 2>&1 || true)
assert_not_contains_literal "${wrapped_support_output}" "Wrapped boards do not support connect3D/connect4D win conditions."

check_output=$("${ENGINE}" check "${bad_hopper_brace_ini}" 2>&1 || true)
assert_contains "${check_output}" "customPiece1 - Invalid Betza hopper parameters in 'R{hurdles: 1,1': missing closing '}'."

check_output=$("${ENGINE}" check "${bad_rider_range_ini}" 2>&1 || true)
assert_contains "${check_output}" "customPiece1 - Invalid Betza rider range in 'R\[3-': missing closing '\]'."

check_output=$("${ENGINE}" check "${bad_leading_range_ini}" 2>&1 || true)
assert_contains_literal "${check_output}" "Invalid Betza range in '2R': range digits follow the atom (e.g. R2)."

leading_range_output=$(run_uci "$ENGINE" "$bad_leading_range_ini" "rider-leading-range" </dev/null 2>&1 || true)
assert_contains "${leading_range_output}" "unknown variant 'rider-leading-range'; keeping 'chess'"

check_output=$("${ENGINE}" check "${bad_rank_wildcard_ini}" 2>&1 || true)
assert_contains "${check_output}" "Illegal rank character: \*"

check_output=$("${ENGINE}" check "${twochar_hint_ini}" 2>&1 || true)
assert_contains "${check_output}" "falcon looks like a custom piece definition. Use customPieceN = P':W for new custom pieces."

bad_hopper_type_output=$(run_uci "$ENGINE" "$bad_hopper_type_ini" "bad-hopper-type" </dev/null 2>&1 || true)
assert_contains "${bad_hopper_type_output}" "unknown variant 'bad-hopper-type'; keeping 'chess'"

bad_hopper_numeric_output=$(run_uci "$ENGINE" "$bad_hopper_numeric_ini" "bad-hopper-numeric" </dev/null 2>&1 || true)
assert_contains "${bad_hopper_numeric_output}" "Invalid numeric value in Betza hopper parameters: 'abc,1'"
assert_contains "${bad_hopper_numeric_output}" "unknown variant 'bad-hopper-numeric'; keeping 'chess'"

bad_hopper_empty_output=$(run_uci "$ENGINE" "$bad_hopper_entry_ini" "bad-hopper-empty" </dev/null 2>&1 || true)
assert_contains "${bad_hopper_empty_output}" "unknown variant 'bad-hopper-empty'; keeping 'chess'"

bad_hopper_separator_output=$(run_uci "$ENGINE" "$bad_hopper_entry_ini" "bad-hopper-separator" </dev/null 2>&1 || true)
assert_contains "${bad_hopper_separator_output}" "unknown variant 'bad-hopper-separator'; keeping 'chess'"

wall_or_move_arrow_output=$(run_uci "$ENGINE" "$tmp_ini" "wall-or-move-arrow" </dev/null 2>&1 || true)
assert_contains "${wall_or_move_arrow_output}" "unknown variant 'wall-or-move-arrow'; keeping 'chess'"

toroidal_pushing_output=$(run_uci "$ENGINE" "$tmp_ini" "toroidal-pushing" </dev/null 2>&1 || true)
assert_contains "${toroidal_pushing_output}" "^info string variant toroidal-pushing "
assert_not_contains "${toroidal_pushing_output}" "invalid configuration"

toroidal_connect_nxn_output=$(run_uci "$ENGINE" "$tmp_ini" "toroidal-connect-nxn" </dev/null 2>&1 || true)
assert_contains "${toroidal_connect_nxn_output}" "^info string variant toroidal-connect-nxn "
assert_not_contains "${toroidal_connect_nxn_output}" "invalid configuration"

invalid_connect_group_output=$(run_uci "$ENGINE" "$tmp_ini" "invalid-connect-group" </dev/null 2>&1 || true)
assert_contains "${invalid_connect_group_output}" "unknown variant 'invalid-connect-group'; keeping 'chess'"

royal_blast_output=$(run_uci "${ENGINE}" "${royal_blast_ini}" "royal-blast-allowed" <<'EOF'
d
EOF
)
assert_contains "${royal_blast_output}" "^info string variant royal-blast-allowed "
assert_not_contains "${royal_blast_output}" "invalid configuration"

capture_allowed_only_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capture-allowed-only" <<EOF
position fen 8/3p4/8/8/3Q2n1/8/8/8 w - - 0 1
go perft 1
EOF
)
assert_contains "${capture_allowed_only_output}" "d4d7:"
assert_not_contains "${capture_allowed_only_output}" "d4g4:"

capture_allowed_none_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capture-allowed-none" <<'EOF'
d
EOF
)
assert_contains "${capture_allowed_none_output}" "^info string variant capture-allowed-none "
assert_not_contains "${capture_allowed_none_output}" "invalid configuration"

# A child specifying only captureAllowed narrows the parent's forbiddens
# instead of discarding them: e4d5 is re-allowed, e4f5 stays banned, and the
# unrelated c4b6 knight capture (banned under replace semantics) stays legal.
capture_merge_parent_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capture-merge-parent" <<EOF
position fen 4k3/8/1p6/3q1r2/2N1P3/8/8/4K3 w - - 0 1
go perft 1
EOF
)
assert_not_contains "${capture_merge_parent_output}" "e4d5:"
assert_not_contains "${capture_merge_parent_output}" "e4f5:"
assert_contains "${capture_merge_parent_output}" "c4b6:"

capture_merge_child_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capture-merge-child" <<EOF
position fen 4k3/8/1p6/3q1r2/2N1P3/8/8/4K3 w - - 0 1
go perft 1
EOF
)
assert_contains "${capture_merge_child_output}" "e4d5:"
assert_not_contains "${capture_merge_child_output}" "e4f5:"
assert_contains "${capture_merge_child_output}" "c4b6:"

# A lone captureAllowedWhite on an empty color map is an allowlist for white:
# rooks take knights but nothing else.
capallow_white_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capallow-white-only" <<EOF
position fen 4k3/8/8/8/8/8/b7/Rn2K3 w - - 0 1
go perft 1
EOF
)
assert_contains "${capallow_white_output}" "a1b1:"
assert_not_contains "${capallow_white_output}" "a1a2:"

# A keyless child inherits the parent's color-specific map: the white
# rook-knight ban holds in both parent and child.
for variant in capcolor-parent capcolor-child; do
  capcolor_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "$variant" <<EOF
position fen 4k3/8/8/8/8/8/8/Rn2K3 w - - 0 1
go perft 1
EOF
)
  assert_not_contains "${capcolor_output}" "a1b1:"
  assert_contains "${capcolor_output}" "a1a2:"
done

# A child global key composes onto the inherited color map instead of
# replacing it: the child bans pawn-takes-queen globally while keeping the
# inherited rook-takes-knight ban for white (which the parent lacks).
capcolor_merge_parent_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capcolor-merge-parent" <<EOF
position fen 4k3/8/8/3q4/4P3/8/8/Rn2K3 w - - 0 1
go perft 1
EOF
)
assert_not_contains "${capcolor_merge_parent_output}" "a1b1:"
assert_contains "${capcolor_merge_parent_output}" "e4d5:"
assert_contains "${capcolor_merge_parent_output}" "e4e5:"

capcolor_merge_child_output=$(run_uci "$ENGINE" "$capture_allowed_only_ini" "capcolor-merge-child" <<EOF
position fen 4k3/8/8/3q4/4P3/8/8/Rn2K3 w - - 0 1
go perft 1
EOF
)
assert_not_contains "${capcolor_merge_child_output}" "a1b1:"
assert_not_contains "${capcolor_merge_child_output}" "e4d5:"
assert_contains "${capcolor_merge_child_output}" "e4e5:"

# Legacy shogiPawnDropMateIllegal and dropNoCheckmate = p agree exactly:
# the mating pawn drop is banned in both.
for variant in nc-alias-legacy nc-alias-newkey; do
  nc_alias_output=$(run_uci "$ENGINE" "$dropnomate_alias_ini" "$variant" <<EOF
position startpos
go perft 1
EOF
)
  assert_not_contains "${nc_alias_output}" "P@c4:"
done

# Opt-outs clear the ban whether the parent used the legacy key or the new
# key: the mating pawn drop returns in both children.
for variant in nc-alias-optout nc-alias-newoptout; do
  nc_optout_output=$(run_uci "$ENGINE" "$dropnomate_alias_ini" "$variant" <<EOF
position startpos
go perft 1
EOF
)
  assert_contains "${nc_optout_output}" "P@c4:"
done

bad_rider_range_val_output1=$(run_uci "$ENGINE" "$bad_rider_range_val_ini" "rider-range-val-1" </dev/null 2>&1 || true)
assert_contains "${bad_rider_range_val_output1}" "unknown variant 'rider-range-val-1'; keeping 'chess'"

bad_rider_range_val_output2=$(run_uci "$ENGINE" "$bad_rider_range_val_ini" "rider-range-val-2" </dev/null 2>&1 || true)
assert_contains "${bad_rider_range_val_output2}" "unknown variant 'rider-range-val-2'; keeping 'chess'"

bad_rider_range_val_output3=$(run_uci "$ENGINE" "$bad_rider_range_val_ini" "rider-range-val-3" </dev/null 2>&1 || true)
assert_contains "${bad_rider_range_val_output3}" "unknown variant 'rider-range-val-3'; keeping 'chess'"

bad_rider_range_val_output4=$(run_uci "$ENGINE" "$bad_rider_range_val_ini" "rider-range-val-4" </dev/null 2>&1 || true)
assert_contains "${bad_rider_range_val_output4}" "unknown variant 'rider-range-val-4'; keeping 'chess'"

bad_tuple_atom_output1=$(run_uci "$ENGINE" "$bad_tuple_atom_ini" "tuple-atom-1" </dev/null 2>&1 || true)
assert_contains "${bad_tuple_atom_output1}" "unknown variant 'tuple-atom-1'; keeping 'chess'"

bad_tuple_atom_output2=$(run_uci "$ENGINE" "$bad_tuple_atom_ini" "tuple-atom-2" </dev/null 2>&1 || true)
assert_contains "${bad_tuple_atom_output2}" "unknown variant 'tuple-atom-2'; keeping 'chess'"

bad_tuple_atom_output3=$(run_uci "$ENGINE" "$bad_tuple_atom_ini" "tuple-atom-3" </dev/null 2>&1 || true)
assert_contains "${bad_tuple_atom_output3}" "unknown variant 'tuple-atom-3'; keeping 'chess'"

bad_tuple_atom_output4=$(run_uci "$ENGINE" "$bad_tuple_atom_ini" "tuple-atom-4" </dev/null 2>&1 || true)
assert_contains "${bad_tuple_atom_output4}" "unknown variant 'tuple-atom-4'; keeping 'chess'"

bad_hook_output1=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-leg" </dev/null 2>&1 || true)
assert_contains "${bad_hook_output1}" "unknown variant 'bad-hook-leg'; keeping 'chess'"

bad_hook_output2=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-geometry" </dev/null 2>&1 || true)
assert_contains "${bad_hook_output2}" "unknown variant 'bad-hook-geometry'; keeping 'chess'"

bad_hook_output3=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-limit" </dev/null 2>&1 || true)
assert_contains "${bad_hook_output3}" "unknown variant 'bad-hook-limit'; keeping 'chess'"

bad_hook_no_turn_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-no-turn" </dev/null 2>&1 || true)
assert_contains "${bad_hook_no_turn_output}" "unknown variant 'bad-hook-no-turn'; keeping 'chess'"

bad_hook_output4=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-wrapped" </dev/null 2>&1 || true)
assert_contains "${bad_hook_output4}" "unknown variant 'bad-hook-wrapped'; keeping 'chess'"

bad_hook_toroidal_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-toroidal" </dev/null 2>&1 || true)
assert_contains "${bad_hook_toroidal_output}" "unknown variant 'bad-hook-toroidal'; keeping 'chess'"

bad_hook_output5=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-hook-suffix" </dev/null 2>&1 || true)
assert_contains "${bad_hook_output5}" "unknown variant 'bad-hook-suffix'; keeping 'chess'"

bad_twostep_twoboards_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-twostep-twoboards" </dev/null 2>&1 || true)
assert_contains "${bad_twostep_twoboards_output}" "unknown variant 'bad-twostep-twoboards'; keeping 'chess'"

bad_inherited_hook_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-inherited-hook-wrapped" </dev/null 2>&1 || true)
assert_contains "${bad_inherited_hook_output}" "unknown variant 'bad-inherited-hook-wrapped'; keeping 'chess'"

bad_inherited_lion_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bad-inherited-lion-twoboards" </dev/null 2>&1 || true)
assert_contains "${bad_inherited_lion_output}" "unknown variant 'bad-inherited-lion-twoboards'; keeping 'chess'"

inherited_hook_cleared_output=$(run_uci "$ENGINE" "$bad_hook_ini" "inherited-hook-cleared" </dev/null 2>&1 || true)
assert_not_contains "${inherited_hook_cleared_output}" "unknown variant 'inherited-hook-cleared'"

inherited_lion_cleared_output=$(run_uci "$ENGINE" "$bad_hook_ini" "inherited-lion-cleared" </dev/null 2>&1 || true)
assert_not_contains "${inherited_lion_cleared_output}" "unknown variant 'inherited-lion-cleared'"

for variant in bad-bare-king-without-royals bad-bare-king-cleared-royals; do
  bare_king_output=$(run_uci "$ENGINE" "$bad_hook_ini" "$variant" </dev/null 2>&1 || true)
  assert_contains "$bare_king_output" "unknown variant '$variant'; keeping 'chess'"
done
bare_king_output=$(run_uci "$ENGINE" "$bad_hook_ini" "bare-king-with-royals" </dev/null 2>&1 || true)
assert_not_contains "$bare_king_output" "unknown variant 'bare-king-with-royals'"

bad_hook_check_output=$("${ENGINE}" check "${bad_hook_ini}" 2>&1 || true)
assert_contains "${bad_hook_check_output}" "hookMoves - Malformed hook legs"
assert_contains "${bad_hook_check_output}" "hookMoves - Invalid hook leg"
assert_contains "${bad_hook_check_output}" "hookMoves - Invalid hook capture limit"
assert_contains "${bad_hook_check_output}" "hookMoves - Hook legs have no valid direction pairs"
assert_contains "${bad_hook_check_output}" "twoStepMoves - Empty direction pair in list"
assert_contains "${bad_hook_check_output}" "hookMoves is not supported on wrapped boards."
assert_contains "${bad_hook_check_output}" "twoBoards is not supported with multi-capture twoStepMoves."
assert_contains "${bad_hook_check_output}" "mandatoryPiecePromotion with pieceDemotion is not supported with twoStepMoves or hookMoves."
assert_contains "${bad_hook_check_output}" "bareKingRule=true requires pseudoRoyalTypes."

run_uci "$ENGINE" "$bad_hook_ini" "hook-twoboards-single" </dev/null >/dev/null
run_uci "$ENGINE" "$bad_hook_ini" "hook-bounded-diagonal-legs" </dev/null >/dev/null

unsupported_bent_rose_output1=$(run_uci "$ENGINE" "$unsupported_bent_rose_modifier_ini" "unsupported-bent-1" </dev/null 2>&1 || true)
assert_contains "${unsupported_bent_rose_output1}" "unknown variant 'unsupported-bent-1'; keeping 'chess'"

unsupported_bent_rose_output2=$(run_uci "$ENGINE" "$unsupported_bent_rose_modifier_ini" "unsupported-rose-1" </dev/null 2>&1 || true)
assert_contains "${unsupported_bent_rose_output2}" "unknown variant 'unsupported-rose-1'; keeping 'chess'"

bad_ini_syntax_output=$("${ENGINE}" check "${bad_ini_syntax_option_ini}" 2>&1 || true)
assert_contains "${bad_ini_syntax_output}" "Invalid syntax: 'badOptionWithoutEquals'"
assert_contains_literal "${bad_ini_syntax_output}" "Variant 'bad-ini-syntax' has invalid configuration. Skipping."
bad_ini_syntax_uci_output=$(run_uci "$ENGINE" "$bad_ini_syntax_option_ini" "bad-ini-syntax" </dev/null 2>&1 || true)
assert_contains "${bad_ini_syntax_uci_output}" "unknown variant 'bad-ini-syntax'; keeping 'chess'"

bad_check_counting_output=$("${ENGINE}" check "${bad_check_counting_ini}" 2>&1 || true)
assert_contains_literal "${bad_check_counting_output}" "checkCounting=true requires checking=true."
assert_contains_literal "${bad_check_counting_output}" "Variant 'bad-check-counting' has invalid configuration. Skipping."

bad_none_result_output=$("${ENGINE}" check "${bad_none_result_ini}" 2>&1 || true)
assert_contains_literal "${bad_none_result_output}" "stalemateValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "checkmateValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "nFoldValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "connectValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "pointsGoalValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "pointsGoalSimulValueByMostPoints cannot be none."
assert_contains_literal "${bad_none_result_output}" "nMoveHardLimitRuleValue cannot be none."
assert_contains_literal "${bad_none_result_output}" "Variant 'bad-stalemate-none' has invalid configuration. Skipping."
assert_contains_literal "${bad_none_result_output}" "Variant 'bad-checkmate-none' has invalid configuration. Skipping."
assert_contains_literal "${bad_none_result_output}" "Variant 'bad-nfold-none' has invalid configuration. Skipping."
assert_contains_literal "${bad_none_result_output}" "Variant 'bad-stalemate-none-white' has invalid configuration. Skipping."

bad_extinction_overlap_output=$("${ENGINE}" check "${bad_extinction_overlap_ini}" 2>&1 || true)
assert_contains_literal "${bad_extinction_overlap_output}" "extinctionPieceTypes overlaps pseudoRoyalTypes with a different result."
assert_contains_literal "${bad_extinction_overlap_output}" "Variant 'bad-extinction-pseudo-overlap' has invalid configuration. Skipping."
assert_contains_literal "${bad_extinction_overlap_output}" "Parsing variant: extinction-pseudo-same"
assert_not_contains_literal "${bad_extinction_overlap_output}" "Variant 'extinction-pseudo-same' has invalid configuration. Skipping."

bad_hopper_minmax_output=$(run_uci "$ENGINE" "$bad_hopper_minmax_ini" "bad-hopper-minmax" </dev/null 2>&1 || true)
assert_contains_literal "${bad_hopper_minmax_output}" "Invalid hopper range (min > max)"
assert_contains "${bad_hopper_minmax_output}" "unknown variant 'bad-hopper-minmax'; keeping 'chess'"

bad_piece_value_check_output=$("${ENGINE}" check "${bad_piece_value_ini}" 2>&1 || true)
assert_contains "${bad_piece_value_check_output}" "pieceValueMg - Invalid syntax."
bad_piece_value_uci_output=$(run_uci "$ENGINE" "$bad_piece_value_ini" "bad-piece-value" </dev/null 2>&1 || true)
assert_contains "${bad_piece_value_uci_output}" "unknown variant 'bad-piece-value'; keeping 'chess'"

unknown_option_check_output=$("${ENGINE}" check "${unknown_option_ini}" 2>&1 || true)
assert_contains_literal "${unknown_option_check_output}" "Unknown option ignored: pieceDrop"
assert_contains_literal "${unknown_option_check_output}" "Unknown option ignored: laserFutureOption"
assert_not_contains_literal "${unknown_option_check_output}" "has invalid configuration. Skipping."
unknown_option_uci_output=$(run_uci "$ENGINE" "$unknown_option_ini" "unknown-option" </dev/null 2>&1 || true)
assert_contains_literal "${unknown_option_uci_output}" "Unknown option ignored: pieceDrop"
assert_contains_literal "${unknown_option_uci_output}" "Unknown option ignored: laserFutureOption"
assert_not_contains "${unknown_option_uci_output}" "unknown variant 'unknown-option'"

bad_royal_betza_output=$(run_uci "$ENGINE" "$bad_royal_betza_ini" "bad-royal-betza" </dev/null 2>&1 || true)
assert_contains "${bad_royal_betza_output}" "king - Invalid Betza rider range in 'R\\[': missing closing '\\]'."
assert_contains "${bad_royal_betza_output}" "unknown variant 'bad-royal-betza'; keeping 'chess'"

bad_unmatched_closer_output=$("${ENGINE}" check "${bad_unmatched_closer_ini}" 2>&1 || true)
assert_contains_literal "${bad_unmatched_closer_output}" "customPiece1 - Invalid Betza hopper parameters in '}': missing opening '{'."
assert_contains_literal "${bad_unmatched_closer_output}" "customPiece1 - Invalid Betza rider range in ']': missing opening '['."

load_inline_variants <<'INI'
[custom-removal-parent:fairy]
checking = false
castling = false
customPiece1 = a:W
pieceToCharTable = A:a
startFen = 8/8/8/8/8/8/8/A7 w - - 0 1

[custom-removal-child:custom-removal-parent]
customPiece1 = -
pieceToCharTable = -
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[royal-replace-parent:chess]
king = k:KN
startFen = rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1

[royal-replace-child:royal-replace-parent]
king = k

[royal-removal-child:royal-replace-parent]
king = -
checking = false
castling = false
pieceToCharTable = -
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[ep-redefinition-parent:chess]
promotionPawnTypes = n
enPassantTypes = n
doubleStepRegionWhite = N(*2)

[ep-redefinition-child:ep-redefinition-parent]
knight = n

[royal-mapping-parent:chess]
king = k:KN
castling = false
castlingKingPieceWhite = q
startFen = 4k3/8/8/8/8/8/8/4K3 w - - 0 1

[royal-mapping-child:royal-mapping-parent]
king = k
castling = true
startFen = 4k3/8/8/8/8/8/8/4Q2R w K - 0 1

[priority-clear-parent:chess]
pieceDrops = true
priorityDropTypes = p
startFen = 8/8/8/8/8/8/8/4K2k[PN] w - - 0 1

[priority-clear-child:priority-clear-parent]
priorityDropTypes = -
INI
priority_drop_clear_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" priority-clear-child <<'UCI'
position startpos
go perft 1
UCI
)
assert_contains_literal "${priority_drop_clear_output}" "N@d4: 1" "cleared priority drop allows a knight"

custom_removal_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" custom-removal-child </dev/null)
assert_contains "${custom_removal_output}" "^info string variant custom-removal-child "
assert_not_contains "${custom_removal_output}" "invalid configuration"

royal_replace_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" royal-replace-child </dev/null)
assert_contains "${royal_replace_output}" "^info string variant royal-replace-child "
assert_not_contains "${royal_replace_output}" "invalid configuration"

royal_removal_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" royal-removal-child </dev/null)
assert_contains "${royal_removal_output}" "^info string variant royal-removal-child "
assert_not_contains "${royal_removal_output}" "invalid configuration"

ep_redefinition_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" ep-redefinition-child <<'UCI'
position fen 4k3/8/8/8/8/8/3N4/6K1 w - - 0 1 moves d2d4
d
UCI
)
assert_contains_literal "${ep_redefinition_output}" " b - d3 " "same-symbol redefinition preserves en-passant membership"

royal_mapping_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" royal-mapping-child <<'UCI'
position startpos
go perft 1
UCI
)
assert_contains "${royal_mapping_output}" "^info string variant royal-mapping-child "
assert_not_contains "${royal_mapping_output}" "invalid configuration"
assert_contains "${royal_mapping_output}" "^e1g1: 1$" "preserved inherited castling piece mapping"

cat > "${nonking_ini}" <<'INI'
[nonking-inline-betza:chess]
rook = r:R3
INI

tuple_output=$(run_uci "$ENGINE" "$tmp_ini" "tuple-nonsquare" <<EOF
position startpos
go perft 1
EOF
)
assert_not_contains "${tuple_output}" "No piece char found for custom piece"

promotion_result_output=$(run_uci "$ENGINE" "$tmp_ini" "promotion-by-result-piece" <<EOF
position startpos
go perft 1
EOF
)
assert_contains "${promotion_result_output}" "a7a8q:"
assert_not_contains "${promotion_result_output}" "a7a8r:"
assert_contains "${promotion_result_output}" "a7a8n:"
assert_contains "${promotion_result_output}" "b7b8r:"
assert_not_contains "${promotion_result_output}" "b7b8q:"
assert_contains "${promotion_result_output}" "b7b8n:"

promotion_typed_only_output=$(run_uci "$ENGINE" "$tmp_ini" "promotion-by-result-piece-typed-only" <<EOF
position startpos
go perft 1
EOF
)
assert_contains "${promotion_typed_only_output}" "a7a8q:"
assert_not_contains "${promotion_typed_only_output}" "a7a8r:"

promotion_bare_output=$(run_uci "$ENGINE" "$tmp_ini" "promotion-region-bare-bitboard" <<EOF
position startpos
go perft 1
EOF
)
assert_contains "${promotion_bare_output}" "b7b8q:"
assert_contains "${promotion_bare_output}" "b7b8r:"

terminal_output=$(run_uci "$ENGINE" "" "" <<EOF
position fen 7k/5Q2/7K/8/8/8/8/8 b - - 0 1
go depth 1
EOF
)
assert_contains_literal "${terminal_output}" "bestmove (none)"

bench_output=$("${ENGINE}" bench 16 1 1 default nonsense 2>&1 || true)
assert_contains "${bench_output}" "Nodes searched  : "

help_output=$(run_uci "$ENGINE" "$(default_variants)" chess <<EOF
help
EOF
)
assert_contains_literal "${help_output}" "export_net [file]"

variants_lower=$(run_uci "$ENGINE" "$(default_variants)" chess <<EOF
variants sh
EOF
)
variants_upper=$(run_uci "$ENGINE" "$(default_variants)" chess <<EOF
variants SH
EOF
)

if [[ "${variants_lower}" != "${variants_upper}" ]]; then
    echo "expected variants filter to be case-insensitive" >&2
    echo "--- variants sh ---" >&2
    printf '%s\n' "${variants_lower}" >&2
    echo "--- variants SH ---" >&2
    printf '%s\n' "${variants_upper}" >&2
    exit 1
fi

# Verify rejection of lame universal leaper nU
cat > "$FSX_TMP_INI" <<'INI'
[test-lame-u:chess]
customPiece1 = u:nU
INI
lame_u_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-lame-u </dev/null 2>&1 || true)
assert_contains "${lame_u_output}" "Unsupported Betza tuple modifier combination"

# Verify priorityDropTypes overrides parent variant instead of accumulating
cat > "$FSX_TMP_INI" <<'INI'
[priority-override-parent:chess]
pieceDrops = true
priorityDropTypes = p
startFen = 8/8/8/8/8/8/8/4K2k[PN] w - - 0 1

[priority-override-child:priority-override-parent]
priorityDropTypes = n
INI
priority_override_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" priority-override-child <<'UCI'
position startpos
go perft 1
UCI
)
assert_contains_literal "${priority_override_output}" "N@d4: 1" "overridden priority drop allows N drop"
assert_not_contains "${priority_override_output}" "P@d4: 1"

# Verify non-negative bounds validation for counts and goals
for opt in pocketSize pointsGoal collinearN flagPieceCount samePlayerBoardRepetitionIllegalAtN antiRoyalCount pseudoRoyalCount nMoveHardLimitRule castlingForbiddenPlies swapForbiddenPlies nonRoyalDrawThreshold; do
    cat > "$FSX_TMP_INI" <<INI
[test-neg-${opt}:chess]
${opt} = -1
INI
    neg_count_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
    assert_contains "${neg_count_output}" "${opt} must be non-negative"
done

# Automatic movement (autoMoveTarget/autoMoveN, "immortal snail"): every
# (autoMoveN+1)th turn of the owner is the forced deterministic step instead
# of a normal move; the auto-mover is immune to capture but may self-capture.
cat > "$FSX_TMP_INI" <<'INI'
[test-automove-needs-n:chess]
customPiece1 = s:K
autoMoveTarget = s:k

[test-automove-needs-target:chess]
autoMoveN = 1
INI
automove_missing_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_missing_output}" "autoMoveTarget and a positive autoMoveN must be specified together."

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-royal:chess]
customPiece1 = s:K
autoMoveTarget = s:k
autoMoveN = 1
INI
automove_royal_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_royal_output}" "autoMove with royal kings requires allowChecks=true"

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-jump:chess]
customPiece1 = s:K
allowChecks = true
captureForbidden = *:s
selfCaptureTypes = s
autoMoveTarget = s:k
autoMoveN = 1
forcedJumpContinuation = true
INI
automove_jump_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_jump_output}" "autoMove cannot be combined with forcedJumpContinuation"

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-multimove:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1
multimoves = 2 2
INI
automove_multimove_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_multimove_output}" "autoMove requires alternating turns without extra-turn rules."

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-big-n:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 512
INI
automove_bign_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_bign_output}" "autoMoveN must not exceed 511"

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-negative-n:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = -1
INI
automove_negative_n_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${automove_negative_n_output}" "autoMoveTarget and a positive autoMoveN must be specified together."

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-inherited:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1

[test-automove-cleared:test-automove-inherited]
autoMoveTarget = s:-
autoMoveN = 0
INI
automove_clear_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_not_contains "${automove_clear_output}" "autoMoveTarget and a positive autoMoveN must be specified together."

for unsupported in cloneMoveTypes freeDrops twoBoards; do
    cat > "$FSX_TMP_INI" <<INI
[test-automove-unsupported:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1
${unsupported} = $( [[ "$unsupported" == cloneMoveTypes ]] && echo s || echo true )
INI
    automove_unsupported_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
    assert_contains "${automove_unsupported_output}" "autoMove is incompatible with piece creation, cloning, freeDrops, or twoBoards rules."
done

cat > "$FSX_TMP_INI" <<'INI'
[test-automove-rook:chess]
customPiece1 = s:R
pieceToCharTable = -
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1

[test-automove-two:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = 4k3/8/8/8/8/8/SS6/4K3 w - - 0 1
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1

[test-automove-two-types:chess]
customPiece1 = s:K
customPiece2 = a:K
pieceToCharTable = -
startFen = 4k3/8/8/8/8/8/SA6/4K3 w - - 0 1
allowChecks = true
autoMoveTarget = s:k a:k
autoMoveN = 1

[test-automove-promotion:chess]
customPiece1 = s:K
pieceToCharTable = -
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1
promotionPieceTypes = s
INI
automove_invalid_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains_literal "${automove_invalid_output}" "autoMoveTarget requires king movement (K)"
assert_contains "${automove_invalid_output}" "At most one auto-moving piece per side is supported."
assert_contains "${automove_invalid_output}" "autoMoveTarget supports one auto-moving piece type per variant."
assert_contains "${automove_invalid_output}" "autoMove is incompatible with piece creation, cloning, freeDrops, or twoBoards rules."

cat > "$FSX_TMP_INI" <<'INI'
[test-automove:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = rnbqkbnr/sppppppp/8/8/8/8/SPPPPPPP/RNBQKBNR w KQkq - 0 1
allowChecks = true
captureForbidden = *:s
selfCaptureTypes = s
autoMoveN = 1
autoMoveTarget = s:k

[test-automove-pass:chess]
king = -
customPiece1 = s:K
pieceToCharTable = -
startFen = q6s/8/8/8/8/8/8/S6Q w - - 0 1
pass = true
doublePassEndsGame = false
autoMoveN = 1
autoMoveTarget = s:q

[test-automove-self:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = rnbqkbnr/sppppppp/8/8/8/P7/SPPPPPPP/RNBQKBNR w KQkq - 0 1
allowChecks = true
captureForbidden = *:s
selfCaptureTypes = s
autoMoveN = 1
autoMoveTarget = s:k
[test-automove-trapped:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = 4k3/s6p/8/8/8/8/PP5P/SN2K3 w - - 0 1
allowChecks = true
captureForbidden = *:s
autoMoveN = 1
autoMoveTarget = s:k
[test-automove-strict:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = 4k3/7p/8/8/8/s7/1S5P/4K3 w - - 0 1
allowChecks = true
captureForbidden = *:s
autoMoveN = 1
autoMoveTarget = s:k
autoMoveSidestep = false
[test-automove-sidestep:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = 4k3/7p/8/8/8/s7/1S5P/4K3 w - - 0 1
allowChecks = true
captureForbidden = *:s
autoMoveN = 1
autoMoveTarget = s:k
[test-automove-cycle:chess]
customPiece1 = s:K
pieceToCharTable = -
startFen = rnbqkbnr/sppppppp/8/8/8/8/SPPPPPPP/RNBQKBNR w KQkq - 0 1
allowChecks = true
captureForbidden = *:s
selfCaptureTypes = s
autoMoveN = 3
autoMoveTarget = s:k
INI

automove_valid_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI'
position startpos
go perft 1
UCI
)
assert_contains "${automove_valid_output}" "e2e4: 1"

automove_fen_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI' || true
position fen 4k3/8/8/8/8/8/SS6/4K3 w - - 0 1
UCI
)
assert_contains_literal "${automove_fen_output}" "Invalid position FEN (validation error -18)"

# Normal turns are unrestricted and need no passes.
automove_normal_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI'
position startpos moves e2e4
go perft 1
UCI
)
assert_contains "${automove_normal_output}" "e7e5: 1"
assert_not_contains "${automove_normal_output}" "^0000: 1"

# With autoMoveN=1 every 2nd turn is forced: white snail steps on ply 3.
automove_step_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI'
position startpos moves e2e4 e7e5
go perft 1
UCI
)
assert_contains "${automove_step_output}" "a2a3: 1"
assert_not_contains "${automove_step_output}" "g1f3"

# Black snail steps on ply 4.
automove_black_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI'
position startpos moves e2e4 e7e5 a2a3
go perft 1
UCI
)
assert_contains "${automove_black_output}" "a7a6: 1"
assert_not_contains "${automove_black_output}" "b8c6"

automove_immune_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove <<'UCI'
position fen 4k3/8/8/8/8/s7/8/Q3K3 w - - 0 1
go perft 1
UCI
)
assert_not_contains "${automove_immune_output}" "a1a3"

# The forced step may capture a friendly piece blocking the way.
automove_self_capture_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-self <<'UCI'
position startpos moves e2e4 e7e5
go perft 1
UCI
)
assert_contains "${automove_self_capture_output}" "a2a3: 1"

# Without sidestepping only the geometrically best step resolves: the enemy
# snail on a3 blocks the snail, so it passes. With sidestepping it plays b3.
automove_strict_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-strict <<'UCI'
position startpos moves h2h3 h7h6
go perft 1
UCI
)
assert_contains "${automove_strict_output}" "^0000: 1"
assert_nodes "${automove_strict_output}" 1

automove_sidestep_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-sidestep <<'UCI'
position startpos moves h2h3 h7h6
go perft 1
UCI
)
assert_contains "${automove_sidestep_output}" "b2b3: 1"
assert_nodes "${automove_sidestep_output}" 1

# A fully walled-in snail with no playable square passes on its turn.
automove_trapped3_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-trapped <<'UCI'
position startpos moves h2h3 h7h6
go perft 1
UCI
)
assert_contains "${automove_trapped3_output}" "^0000: 1"
assert_nodes "${automove_trapped3_output}" 1

automove_trapped4_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-trapped <<'UCI'
position startpos moves h2h3 h7h6 0000
go perft 1
UCI
)
assert_contains "${automove_trapped4_output}" "a7a6: 1"

# The safety pass consumes the scheduled turn: the owner gets normal turns
# again before the snail retries.
automove_trapped5_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-trapped <<'UCI'
position startpos moves h2h3 h7h6 0000 a7a6
go perft 1
UCI
)
assert_contains "${automove_trapped5_output}" "h3h4: 1"

automove_trapped_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-trapped <<'UCI'
position startpos moves h2h3 h7h6 0000 a7a6 h3h4 h6h5
go perft 1
UCI
)
assert_contains "${automove_trapped_output}" "^0000: 1"
assert_nodes "${automove_trapped_output}" 1

# With autoMoveN=3 plies 1-6 are normal, plies 7-8 are the forced snail
# steps, and the cycle repeats on plies 15-16.
automove_cycle7_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6
go perft 1
UCI
)
assert_contains "${automove_cycle7_output}" "a2a3: 1"
assert_not_contains "${automove_cycle7_output}" "d2d3"

automove_cycle8_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 a2a3
go perft 1
UCI
)
assert_contains "${automove_cycle8_output}" "a7a6: 1"
assert_not_contains "${automove_cycle8_output}" "^0000: 1"

automove_cycle15_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 a2a3 a7a6 d2d3 d7d6 b1c3 c6b8 f3g5 f6g8
go perft 1
UCI
)
assert_contains "${automove_cycle15_output}" "a3a4: 1"

automove_cycle16_output=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 a2a3 a7a6 d2d3 d7d6 b1c3 c6b8 f3g5 f6g8 a3a4
go perft 1
UCI
)
assert_contains "${automove_cycle16_output}" "a6a5: 1"

# A fresh FEN load restores the same phase and key from the move number.
automove_key_played=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6
d
UCI
)
automove_key_fen=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position fen r1bqkb1r/sppp1ppp/2n2n2/4p3/2B1P3/5N2/SPPP1PPP/RNBQK2R w KQkq - 4 4
d
UCI
)
automove_key_played=$(grep -oE '^Key: [0-9A-F]+' <<<"${automove_key_played}")
automove_key_fen=$(grep -oE '^Key: [0-9A-F]+' <<<"${automove_key_fen}")
[[ -n "${automove_key_played}" && -n "${automove_key_fen}" ]]
[[ "${automove_key_played}" == "${automove_key_fen}" ]]

automove_fen_step=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-cycle <<'UCI'
position fen r1bqkb1r/sppp1ppp/2n2n2/4p3/2B1P3/5N2/SPPP1PPP/RNBQK2R w KQkq - 4 4
go perft 1
UCI
)
assert_contains "${automove_fen_step}" "a2a3: 1"
assert_nodes "${automove_fen_step}" 1

# Ordinary passes consume turns too, including when the cycle is loaded from FEN.
automove_pass_played=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-pass <<'UCI'
position startpos moves 0000 0000
go perft 1
UCI
)
assert_contains "${automove_pass_played}" "a1a2: 1"
assert_nodes "${automove_pass_played}" 1
automove_pass_loaded=$(run_uci "$ENGINE" "$FSX_TMP_INI" test-automove-pass <<'UCI'
position fen q6s/8/8/8/8/8/8/S6Q w - - 2 2
go perft 1
UCI
)
assert_contains "${automove_pass_loaded}" "a1a2: 1"
assert_nodes "${automove_pass_loaded}" 1

cat > "$FSX_TMP_INI" <<'INI'
[inline-betza-comment:chess]
customPiece1 = a:FsfW # DE
pieceToCharTable = PNBRQ............A...Kpnbrq............a...k
startFen = 4k3/8/8/8/4A3/8/8/4K3 w - - 0 1

[betza-parameter-no-en-passant:chess]
customPiece1 = x:{hurdles: 1,1; pre: 1,1; post: 1,1; hurdle_types: enemy}W

[wildcard-must-drop:chess]
mustDropType = *

[wildcard-priority-drop:chess]
priorityDropTypes = *

[wildcard-pawn-types:chess]
pawnTypes = *

[wildcard-promotion-pawn-types:chess]
promotionPawnTypes = *

[full-multimove-buffer:chess]
multimoves = 32 33

[multi-character-royal-symbol:chess]
customPiece1 = K':K
startFen = 4k3/8/8/8/8/8/8/K2K'4 w - - 0 1

[invalid-scalar-trailing:chess]
mustDropType = q p

[invalid-castling-king-trailing:chess]
castlingKingPiece = k -

[invalid-empty-piece:chess]
rook =

[invalid-empty-piece-betza:chess]
rook = r:

[invalid-vector-overflow:chess]
multimoves = 1 2147483648

[duplicate-option:chess]
promotionRegionWhite = *8
promotionRegionWhite = *7

[tuple-universal-hopper:chess]
customPiece1 = x:{hurdles: 1,1; pre: 1,1; post: 1,1}(1,7)
INI

inline_comment_moves=$(run_uci "$ENGINE" "$FSX_TMP_INI" inline-betza-comment <<'UCI'
position startpos
go perft 1
UCI
)
assert_contains "${inline_comment_moves}" "e4e5: 1"
assert_not_contains "${inline_comment_moves}" "e4e6: 1"
assert_not_contains "${inline_comment_moves}" "e4e2: 1"
assert_contains "${inline_comment_moves}" "info string variant inline-betza-comment"

parameter_en_passant=$(run_uci "$ENGINE" "$FSX_TMP_INI" betza-parameter-no-en-passant <<'UCI'
vinfo
UCI
)
assert_contains "${parameter_en_passant}" '"enPassantTypes":{"white":\["pawn"\],"black":\["pawn"\]}'

section4_config_output=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_not_contains "${section4_config_output}" "mustDropType - Invalid piece type: *"
assert_not_contains "${section4_config_output}" "priorityDropTypes - Invalid piece set"
assert_not_contains "${section4_config_output}" "full-multimove-buffer' has invalid configuration"
assert_not_contains "${section4_config_output}" "multi-character-royal-symbol' has invalid configuration"
assert_not_contains "${section4_config_output}" "wildcard-pawn-types' has invalid configuration"
assert_not_contains "${section4_config_output}" "wildcard-promotion-pawn-types' has invalid configuration"
assert_contains "${section4_config_output}" "mustDropType - Invalid trailing characters."
assert_contains "${section4_config_output}" "castlingKingPiece - Invalid trailing characters."
assert_contains "${section4_config_output}" "rook - Invalid syntax."
assert_contains "${section4_config_output}" "Duplicate option 'promotionRegionWhite' in variant 'duplicate-option'."
assert_contains "${section4_config_output}" "invalid-vector-overflow' has invalid configuration"
assert_contains "${section4_config_output}" "duplicate-option' has invalid configuration"
assert_contains "${section4_config_output}" "Invalid Betza universal hopper direction"
assert_contains "${section4_config_output}" "tuple-universal-hopper' has invalid configuration"

hindustani_promotion=$(run_uci "$ENGINE" "${ROOT_DIR}/src/variants.ini" hindustani <<'UCI'
position fen 4k3/1P6/8/8/8/8/8/7K w - - 0 1
go perft 1
UCI
)
assert_contains "${hindustani_promotion}" "b7b8n: 1"
assert_not_contains "${hindustani_promotion}" "b7b8q: 1"

shipped_variants_check=$("${ENGINE}" check "${ROOT_DIR}/src/variants.ini" 2>&1)
assert_not_contains "${shipped_variants_check}" "Variant 'rookmate' has invalid configuration"
assert_not_contains "${shipped_variants_check}" "Invalid castling specification: '7'"

rookmate_output=$(run_uci "$ENGINE" "${ROOT_DIR}/src/variants.ini" rookmate <<'UCI'
position startpos
d
go perft 1
UCI
)
assert_contains "${rookmate_output}" "^info string variant rookmate "
assert_contains "${rookmate_output}" "^Fen: rnbqcbnk/pppppppp/8/8/8/8/PPPPPPPP/RNBQCBNK w - - 7\+7 0 1$"
assert_nodes "${rookmate_output}" 20

cat > "$FSX_TMP_INI" <<'INI'
[self-inherit:self-inherit]

[hopper-mixed-friendly-hurdle:chess]
customPiece1 = d:{transparent_types: friendly; hurdle_types: enemy}R

[hopper-friendly-wall:chess]
customPiece1 = d:{transparent_types: friendly, wall}R

[hopper-bent-slider:chess]
customPiece1 = d:{hurdle_types: enemy}O

[hopper-trailing-block:chess]
customPiece1 = d:R{hurdle_types: enemy}

[cannon-prefix-filter:chess]
pieceToCharTable = PNBRQK....D.....pnbrqk....d.....
customPiece1 = d:p{hurdle_types: enemy}R

[cannon-suffix-filter:chess]
pieceToCharTable = PNBRQK....D.....pnbrqk....d.....
customPiece1 = d:{hurdle_types: enemy}pR

[grasshopper-filter:chess]
pieceToCharTable = PNBRQK....D.....pnbrqk....d.....
customPiece1 = d:g{hurdle_types: enemy}R
INI

batch5_followup_check=$("${ENGINE}" check "$FSX_TMP_INI" 2>&1 || true)
assert_contains "${batch5_followup_check}" "Variant template 'self-inherit' does not exist."
assert_contains "${batch5_followup_check}" "Variant 'hopper-mixed-friendly-hurdle' has invalid configuration"
assert_contains "${batch5_followup_check}" "Variant 'hopper-friendly-wall' has invalid configuration"
assert_contains "${batch5_followup_check}" "Modifiers are not yet implemented for bent slider"
assert_contains "${batch5_followup_check}" "Variant 'hopper-bent-slider' has invalid configuration"
assert_contains "${batch5_followup_check}" "trailing \{\.\.\.\} block has no movement atom"
assert_contains "${batch5_followup_check}" "Variant 'hopper-trailing-block' has invalid configuration"
assert_not_contains "${batch5_followup_check}" "Variant 'cannon-prefix-filter' has invalid configuration"
assert_not_contains "${batch5_followup_check}" "Variant 'cannon-suffix-filter' has invalid configuration"
assert_not_contains "${batch5_followup_check}" "Variant 'grasshopper-filter' has invalid configuration"

cannon_prefix_moves=$(run_uci "$ENGINE" "$FSX_TMP_INI" cannon-prefix-filter <<'UCI'
position fen 7k/8/8/8/8/3p4/3D4/K7 w - - 0 1
go perft 1
UCI
)
assert_contains "${cannon_prefix_moves}" "d2d5: 1"
assert_nodes "${cannon_prefix_moves}" 8

cannon_suffix_moves=$(run_uci "$ENGINE" "$FSX_TMP_INI" cannon-suffix-filter <<'UCI'
position fen 7k/8/8/8/8/3p4/3D4/K7 w - - 0 1
go perft 1
UCI
)
assert_contains "${cannon_suffix_moves}" "d2d5: 1"
assert_nodes "${cannon_suffix_moves}" 8

grasshopper_filter_moves=$(run_uci "$ENGINE" "$FSX_TMP_INI" grasshopper-filter <<'UCI'
position fen 7k/8/8/8/8/3p4/3D4/K7 w - - 0 1
go perft 1
UCI
)
assert_contains "${grasshopper_filter_moves}" "d2d4: 1"
assert_not_contains "${grasshopper_filter_moves}" "d2d5: 1"
assert_nodes "${grasshopper_filter_moves}" 4

echo "parser regression tests passed"
