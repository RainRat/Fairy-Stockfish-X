#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

init_test_env "${1:-}" "${2:-}" "StateInfo regression test"

CXX=${CXX:-g++}
JOBS=${JOBS:-2}
source "${SCRIPT_DIR}/../../../../tests/lib/harness-build.sh"
fsx_harness_init "${ENGINE}" "${ROOT_DIR}"
fsx_harness_prepare_objects "${JOBS}"

BUILD_DIR="${ROOT_DIR}/.local/build/stateinfo-regressions"
mkdir -p "${BUILD_DIR}"

HARNESS_CPP="${BUILD_DIR}/stateinfo-regressions.cpp"
HARNESS_BIN="${BUILD_DIR}/stateinfo-regressions.bin"

cat > "${HARNESS_CPP}" <<'EOF'
#include <cassert>
#include <algorithm>
#include <cstring>
#include <sstream>
#include <vector>

#include "bitboard.h"
#define private public
#include "endgame.h"
#include "piece.h"
#include "position.h"
#undef private
#include "movegen.h"
#include "psqt.h"
#include "tt.h"
#include "types.h"
#include "uci.h"
#include "variant.h"
#include "nnue/features/half_ka_v2_variants.h"
#include "test_engine_init.hpp"

using namespace Stockfish;

static void load_variants() {
    std::istringstream ss(R"ini(
[blast-center-pawn-promotion:chess]
promotedPieceType = p:q
blastOnMove = true
blastPromotion = true

[royal-blast-see:chess]
blastOnCapture = true
castling = false

[null-multimove:chess]
progressiveMultimove = true
castling = false

[stack-transform:chess]
laserGame = true
customPiece1 = a:K
stackedPieceType = r:a
laserEmitters = white@a1:0, black@h8:2
laser_r = D/D/D/D
laser_a = D/D/D/D
laser_k = D/D/D/D
castling = false

[castling-piece-state:chess]
laserGame = true
orientedPieceTypes = r
promotedPieceType = p:r
laserEmitters = white@a1:0, black@h8:2
laser_r = D/D/D/D
laser_k = D/D/D/D
castling = true

[castling-geometry-drop:crazyhouse]
castlingDroppedPiece = true

[check-cache-ignore:chess]
allowChecks = true

[castling-geometry-promotion:chess]
castlingPromotedPiece = true
castlingRank = 8
promotionPieceTypes = r
startFen = 4K2R/P7/8/8/8/8/8/4k3 w K - 0 1

[test-lion-state:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
castling = true
promotedPieceType = l:q
promotionLimit = q:1

[test-lion-promo-only:test-lion-state]
customPiece1 = l:-

[test-mandatory-lion:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
promotedPieceType = l:q
mandatoryPromotionRegionWhite = *8
mandatoryPromotionRegionBlack = *1
promotionLimit = q:1

[test-must-drop-lion:chess]
customPiece1 = h:0
hookMoves = h:R-B
captureType = hand
pieceDrops = true
pocketSize = 4
mustDrop = true
blastOnMove = true
castling = false

[test-morph-lion:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
captureMorph = true
promotedPieceType = l:q
castling = true

[test-death-lion:test-lion-state]
deathOnCaptureTypes = l

[test-color-lion:test-lion-state]
changingColorTrigger = capture
changingColorPieceTypes = l

[test-petrify-transfer-lion:test-lion-state]
captureType = hand
pieceDrops = true
pocketSize = 6
petrifyOnCaptureTypes = l
petrifyOnCaptureSuppressTransfer = true

[test-piece-zone-lion:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
promotedPieceType = l:q p:r
promotionRegionWhite = Q(*7);R(*8)
promotionRegionBlack = Q(*2);R(*1)
castling = false

[test-forbidden-lion:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
mutuallyImmuneTypes = l
castling = true

[test-narrow-lion:chess]
customPiece1 = h:0
twoStepMoves = h:*
cylindrical = true
maxFile = b
castling = false
startFen = 1k/2/2/2/2/2/K1/H1 w - - 0 1

[test-blast-lion:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:*
blastOnCapture = true
castling = false

[test-hook-state:chess]
customPiece1 = h:0
hookMoves = h:R-R
castling = false

[test-hook-nonking-state:chess]
king = q:Q
pieceToCharTable = -
startFen = 8/8/6q1/8/4H3/8/8/4Q3 w - - 0 1
customPiece1 = h:0
hookMoves = h:R-R
castling = false

[test-hook-blast-state:test-hook-state]
blastOnCapture = true

[test-hook-two-boards:chess]
customPiece1 = h:0
hookMoves = h:R-R
twoBoards = true
castling = false

[test-hook-promo-state:chess]
customPiece1 = h:0
hookMoves = h:R-R
promotedPieceType = h:q
castling = false

[test-hook-path-promo:chess]
customPiece1 = h:0
hookMoves = h:R-R
promotedPieceType = h:q
promotionRegionWhite = e5
castling = false

[test-horned-falcon:chess]
customPiece1 = h:BsRbRfDfW
twoStepMoves = h:N>N,N>S
castling = false

[test-clone-lion:chess]
customPiece1 = l:R
twoStepMoves = l:*
cloneMoveTypes = l
castling = false

[test-opening-lion:chess]
customPiece1 = l:0
twoStepMoves = l:*
openingSelfRemoval = true
castling = false

[test-crush:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-color:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
changingColorTrigger = non-capture
changingColorPieceTypes = r

[test-crush-limit:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-limit-two:chess]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
crushLimit = 2
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-drops:chess]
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

[test-blast-simul-default:nocheckatomic]
extinctionAllPieceTypes = false

[test-blast-simul-draw:nocheckatomic]
extinctionAllPieceTypes = false
extinctionSimulValue = draw

[test-blast-simul-win:nocheckatomic]
extinctionAllPieceTypes = false
extinctionSimulValue = win

[test-blast-simul-win-default-all:nocheckatomic]
extinctionSimulValue = win

[test-blast-same-multi:chess]
king = -
commoner = k
castling = false
extinctionValue = loss
extinctionPieceTypes = k q
extinctionSimulValue = win
blastOnSameTypeCapture = true

[test-blast-nocenter-simul:chess]
king = -
commoner = k
castling = false
extinctionValue = loss
extinctionPieceTypesWhite = k
extinctionPieceTypesBlack = k p
extinctionSimulValue = win
blastOnCapture = true
blastCenter = false

[test-blast-promote-simul:chess]
king = -
commoner = k
castling = false
blastOnCapture = true
blastPromotion = true
promotedPieceType = k:r
extinctionValue = loss
extinctionPieceTypes = k r
extinctionSimulValue = win

[test-blast-rifle-mover-simul:chess]
king = -
commoner = k
castling = false
rifleCapture = true
blastOnCapture = true
blastOnCaptureMoverCenter = true
blastCenter = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-blast-rifle-adj-simul:chess]
king = -
commoner = k
castling = false
rifleCapture = true
blastOnCapture = true
blastCenter = true
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-blast-center-rifle-simul:chess]
king = -
commoner = k
castling = false
rifleCapture = true
blastOnCapture = true
blastCenter = true
blastOrthogonals = false
blastDiagonals = false
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-blast-capture-morph-simul:chess]
king = -
commoner = k
castling = false
captureMorph = true
blastOnCapture = true
blastCenter = false
extinctionValue = loss
extinctionPieceTypes = q
extinctionSimulValue = draw

[test-blast-pawn-promo-simul:chess]
king = -
commoner = k
castling = false
blastOnCapture = true
blastCenter = false
extinctionValue = loss
extinctionPieceTypes = q
extinctionSimulValue = draw

[test-blast-selfdestruct-simul:chess]
king = -
commoner = k
castling = false
selfDestructTypes = q
blastOnSelfDestruct = true
blastCenter = false
extinctionValue = loss
extinctionPieceTypes = q
extinctionSimulValue = draw

[test-blast-surround-simul:chess]
king = -
commoner = k
castling = false
blastOnCapture = true
blastCenter = true
surroundCaptureOpposite = true
extinctionValue = loss
extinctionPieceTypes = p
extinctionSimulValue = draw

[test-surround-ep:chess]
surroundCaptureOpposite = true

[test-crush-makruk:chess]
king = -
commoner = k
castling = false
crushTurns = 1
countingRule = makruk
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-cambodian:chess]
king = -
commoner = k
castling = false
crushTurns = 1
countingRule = cambodian
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-asean:chess]
king = -
commoner = k
castling = false
crushTurns = 1
countingRule = asean
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-push:chess]
king = -
commoner = k
castling = false
crushTurns = 1
pushingStrength = r:1
pushingRemoves = shove
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-pull:chess]
king = -
commoner = k
castling = false
crushTurns = 1
pullingStrength = r:1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-swap:chess]
king = -
commoner = k
castling = false
crushTurns = 1
adjacentSwapMoveTypes = r
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-gate:seirawan]
king = -
commoner = k
castlingKingPiece = k
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-crush-hole:chess]
king = -
commoner = k
castling = false
crushTurns = 1
holeRule = past
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw

[test-ext-simul-claim:chess]
king = -
commoner = k
castling = false
crushTurns = 1
extinctionValue = loss
extinctionPieceTypes = k
extinctionClaim = true
extinctionSimulValue = draw

[test-ext-simul-hand:chess]
king = -
commoner = k
castling = false
extinctionValue = loss
extinctionPieceTypes = k
extinctionSimulValue = draw
blastOnCapture = true
pieceDrops = true
captureType = hand
pocketSize = 6

[test-crush-clone:chess]
king = -
commoner = k
castling = false
crushTurns = 1
cloneMoveTypes = r
extinctionValue = loss
extinctionPieceTypesBlack = r
extinctionPieceTypesWhite = k

[test-crush-rifle-morph:chess]
king = -
commoner = k
castling = false
crushTurns = 1
rifleCapture = true
captureMorph = true
extinctionValue = loss
extinctionPieceTypes = k

[test-crush-piece-rifle-morph:chess]
king = -
commoner = k
castling = false
crushTurns = 1
customPiece1 = a:mRc^R
captureMorph = true
extinctionValue = loss
extinctionPieceTypes = k

[test-crush-orient:chess]
king = -
commoner = k
castling = false
crushTurns = 1
orientedPieceTypes = r
extinctionValue = loss
extinctionPieceTypes = k

[test-crush-decline:chess]
king = -
commoner = k
castling = false
crushTurns = 1
promotionRegionWhite = *7 *8
promotionPieceTypes = q
promotedPieceType = p:q
mandatoryPawnPromotion = false
promotionDeclineRule = true
extinctionValue = loss
extinctionPieceTypes = k
)ini");
    variants.parse_istream<false>(ss);
}

static void test_blast_center_pawn_promotion_updates_pawn_key() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("blast-center-pawn-promotion"),
            "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1", false, &st, nullptr);

    const Key beforePawnKey = pos.pawn_key();
    const Move m = make<NORMAL>(SQ_E2, SQ_E3);
    assert(pos.legal(m));

    StateInfo next{};
    pos.do_move(m, next);
    assert(pos.piece_on(SQ_E3) == W_QUEEN);
    assert(pos.pawn_key() != beforePawnKey);
}

static void test_blast_see_values_enemy_royal_removal_as_win() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("royal-blast-see"),
            "8/8/8/8/4k3/4p3/3Q4/K7 w - - 0 1", false, &st, nullptr);

    const Move m = make<NORMAL>(SQ_D2, SQ_E3);
    assert(pos.legal(m));
    assert(pos.see_ge(m, VALUE_ZERO + 1));
}

static void test_null_move_clears_undo_payload() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("chess"), "startpos", false, &st, nullptr);

    const Key beforeKey = pos.state()->key;
    const Key beforePawnKey = pos.state()->pawnKey;
    const Key beforeMaterialKey = pos.state()->materialKey;
    StateInfo next{};
    pos.do_null_move(next);

    // Null moves have no dirty entries; stale piece slots must not trigger a
    // king refresh (the slots can also be uninitialized on the search stack).
    assert(next.dirtyPiece.dirty_num == 0);
    for (Color c : {WHITE, BLACK})
    {
        next.dirtyPiece.piece[0] = make_piece(c, pos.nnue_king());
        assert(!Eval::NNUE::Features::HalfKAv2Variants::requires_refresh(&next, c, pos));
        next.dirtyPiece.dirty_num = 1;
        assert(Eval::NNUE::Features::HalfKAv2Variants::requires_refresh(&next, c, pos));
        next.dirtyPiece.dirty_num = 0;
    }

    assert(pos.pos_is_ok());

    pos.undo_null_move();
    assert(pos.pos_is_ok());
    assert(pos.state()->key == beforeKey);
    assert(pos.state()->pawnKey == beforePawnKey);
    assert(pos.state()->materialKey == beforeMaterialKey);
}

static void test_null_move_advances_multimove_ply() {
    const Variant* v = variants.get("null-multimove");
    assert(v != nullptr);
    UCI::init_variant(v);
    StateInfo st{};
    Position pos;
    pos.set(v, "4k3/8/8/8/8/8/8/R3K3 b - - 0 1", false, &st, nullptr);
    assert(pos.game_ply() == 1);
    assert(!pos.pass(WHITE));

    const Key beforeKey = pos.state()->key;
    StateInfo next{};
    pos.do_null_move(next);
    assert(pos.game_ply() == 2);
    assert(pos.pass(WHITE)); // the child is White's mandatory pass ply

    pos.undo_null_move();
    assert(pos.game_ply() == 1);
    assert(!pos.pass(BLACK));
    assert(pos.state()->key == beforeKey);

    // Ordinary chess must not advance the turn schedule on a null move.
    UCI::init_variant(variants.get("chess"));
    StateInfo chessSt{};
    Position chess;
    chess.set(variants.get("chess"), "startpos", false, &chessSt, nullptr);
    const int chessPly = chess.game_ply();
    StateInfo chessNext{};
    chess.do_null_move(chessNext);
    assert(chess.game_ply() == chessPly);
    chess.undo_null_move();
    assert(chess.game_ply() == chessPly);
}

static void test_null_move_preserves_extinction_history() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("chess"), "startpos", false, &st, nullptr);

    pos.state()->extinctionSeen[WHITE] = piece_set(PAWN);
    pos.state()->extinctionSeen[BLACK] = piece_set(KNIGHT);

    StateInfo next{};
    pos.do_null_move(next);

    assert(pos.state()->extinctionSeen[WHITE] == piece_set(PAWN));
    assert(pos.state()->extinctionSeen[BLACK] == piece_set(KNIGHT));

    pos.undo_null_move();
    assert(pos.state()->extinctionSeen[WHITE] == piece_set(PAWN));
    assert(pos.state()->extinctionSeen[BLACK] == piece_set(KNIGHT));
}

static void test_spell_chess_null_move_decays() {
    const Variant* spellChess = variants.get("spell-chess");
    if (!spellChess)
        return;

    StateInfo st{};
    Position pos;
    pos.set(spellChess, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 f:e4 <3 1 2 0>", false, &st, nullptr);

    assert(pos.state()->potionZones[BLACK][Variant::POTION_FREEZE] != Bitboard(0));
    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_FREEZE] == 3);
    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_JUMP] == 1);
    assert(pos.state()->potionCooldown[BLACK][Variant::POTION_FREEZE] == 2);
    assert(pos.state()->potionCooldown[BLACK][Variant::POTION_JUMP] == 0);

    StateInfo next{};
    pos.do_null_move(next);

    assert(pos.state()->potionZones[WHITE][Variant::POTION_FREEZE] == Bitboard(0));
    assert(pos.state()->potionZones[WHITE][Variant::POTION_JUMP] == Bitboard(0));
    assert(pos.state()->potionZones[BLACK][Variant::POTION_FREEZE] == Bitboard(0));
    assert(pos.state()->potionZones[BLACK][Variant::POTION_JUMP] == Bitboard(0));

    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_FREEZE] == 2);
    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_JUMP] == 0);
    assert(pos.state()->potionCooldown[BLACK][Variant::POTION_FREEZE] == 2);
    assert(pos.state()->potionCooldown[BLACK][Variant::POTION_JUMP] == 0);

    Position expectedPos;
    StateInfo expectedSt{};
    expectedPos.set(spellChess, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 1 1 - <2 0 2 0>", false, &expectedSt, nullptr);

    assert(pos.state()->key == expectedPos.state()->key);

    pos.undo_null_move();
    assert(pos.state()->potionZones[BLACK][Variant::POTION_FREEZE] != Bitboard(0));
    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_FREEZE] == 3);
    assert(pos.state()->potionCooldown[WHITE][Variant::POTION_JUMP] == 1);
}

static void test_stack_piece_transforms_and_undo() {
    const Variant* stackTransform = variants.get("stack-transform");
    PSQT::init(stackTransform);
    StateInfo st{};
    Position pos;
    pos.set(stackTransform, "7k/8/8/8/8/8/1RR5/7K w - - 0 1", false, &st, nullptr);

    Piece result = make_piece(WHITE, CUSTOM_PIECE_1);
    assert(PieceValue[MG][result] == 2 * PieceValue[MG][W_ROOK]);
    assert(PieceValue[EG][result] == 2 * PieceValue[EG][W_ROOK]);
    const Value beforeNpm = pos.non_pawn_material(WHITE);
    const Key beforeKey = pos.key();
    const Key beforeMaterialKey = pos.state()->materialKey;
    std::string stackText = "b2c2+";
    Move stack = UCI::to_move(pos, stackText);
    assert(stack != MOVE_NONE && pos.legal(stack));

    StateInfo stackedState{};
    pos.do_move(stack, stackedState);
    assert(pos.pos_is_ok());
    assert(pos.piece_on(SQ_C2) == result);
    assert(pos.count<ROOK>(WHITE) == 0);
    assert(pos.count(WHITE, CUSTOM_PIECE_1) == 1);
    assert(pos.non_pawn_material(WHITE) == beforeNpm);

    pos.undo_move(stack);
    assert(pos.pos_is_ok());
    assert(pos.piece_on(SQ_B2) == W_ROOK && pos.piece_on(SQ_C2) == W_ROOK);
    assert(pos.non_pawn_material(WHITE) == beforeNpm);
    assert(pos.key() == beforeKey);
    assert(pos.state()->materialKey == beforeMaterialKey);

    StateInfo laserSt{};
    pos.set(stackTransform, "7k/8/8/8/8/A7/8/7K w - - 0 1", false, &laserSt, nullptr);
    assert(pos.piece_on(SQ_A3) == result);
    const Value stackedNpm = pos.non_pawn_material(WHITE);
    const Key stackedKey = pos.key();
    const Key stackedMaterialKey = pos.state()->materialKey;
    std::string triggerText = "h1g1";
    Move trigger = UCI::to_move(pos, triggerText);
    assert(trigger != MOVE_NONE && pos.legal(trigger));

    StateInfo firedState{};
    pos.do_move(trigger, firedState);
    assert(pos.pos_is_ok());
    assert(pos.piece_on(SQ_A3) == W_ROOK);
    assert(pos.non_pawn_material(WHITE) == stackedNpm - PieceValue[MG][W_ROOK]);

    pos.undo_move(trigger);
    assert(pos.pos_is_ok());
    assert(pos.piece_on(SQ_A3) == result);
    assert(pos.non_pawn_material(WHITE) == stackedNpm);
    assert(pos.key() == stackedKey);
    assert(pos.state()->materialKey == stackedMaterialKey);
}

static void test_castling_preserves_piece_state() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("castling-piece-state"),
            "4k3/8/8/8/8/8/8/4K2+P(2) w K - 0 1", false, &st, nullptr);

    const Move castle = make<CASTLING>(SQ_E1, SQ_H1);
    assert(pos.legal(castle));
    assert(pos.is_promoted(SQ_H1));
    assert(pos.unpromoted_piece_on(SQ_H1) == W_PAWN);
    assert(pos.orientation_on(SQ_H1) == 2);

    StateInfo next{};
    pos.do_move(castle, next);
    assert(pos.is_promoted(SQ_F1));
    assert(pos.unpromoted_piece_on(SQ_F1) == W_PAWN);
    assert(pos.orientation_on(SQ_F1) == 2);

    pos.undo_move(castle);
    assert(pos.is_promoted(SQ_H1));
    assert(pos.unpromoted_piece_on(SQ_H1) == W_PAWN);
    assert(pos.orientation_on(SQ_H1) == 2);
}

static void test_gating_special_collision() {
    for (int gate = 0; gate <= int(SQ_MAX); ++gate) {
        for (PieceType pt = PieceType(1); pt < PIECE_TYPE_NB; ++pt) {
            Move m = make_gating<SPECIAL>(SQ_E2, SQ_E4, pt, Square(gate));
            assert(!is_two_step(m));
            assert(is_gating(m));
            assert(two_leg_subtype(m) == TWO_LEG_SUBTYPE_NONE);
        }
    }
    for (int via = 0; via <= int(SQ_MAX); ++via) {
        Move m = make_two_step(SQ_E2, Square(via), SQ_E4);
        assert(is_two_step(m));
        assert(!is_gating(m));
        assert(via_sq(m) == Square(via));
    }
}

static void test_castling_geometry_mutation_undo() {
    for (bool drop : {false, true})
    {
        StateInfo root{}, granted{}, reply{}, child{};
        Position pos;
        pos.set(variants.get(drop ? "castling-geometry-drop" : "castling-geometry-promotion"),
                drop ? "4k3/8/8/8/8/8/8/4K2R[R] w K - 0 1"
                     : "4K2R/P7/8/8/8/8/8/4k3 w K - 0 1", false, &root, nullptr);
        const std::string fen = pos.fen();
        const Key key = pos.key();
        int masks[SQUARE_NB];
        Square rooks[CASTLING_RIGHT_NB];
        Bitboard paths[CASTLING_RIGHT_NB];
        std::copy(std::begin(pos.castlingRightsMask), std::end(pos.castlingRightsMask), masks);
        std::copy(std::begin(pos.castlingRookSquare), std::end(pos.castlingRookSquare), rooks);
        std::copy(std::begin(pos.castlingPath), std::end(pos.castlingPath), paths);

        std::string grantText = drop ? "R@a1" : "a7a8r";
        const Move grant = UCI::to_move(pos, grantText);
        assert(grant != MOVE_NONE && pos.legal(grant));
        pos.do_move(grant, granted);
        assert(granted.castlingGeometryChanged);
        assert(pos.state()->castlingRights == (WHITE_OO | WHITE_OOO));

        const Move kingReply = make<NORMAL>(drop ? SQ_E8 : SQ_E1, drop ? SQ_D8 : SQ_D1);
        assert(pos.legal(kingReply));
        pos.do_move(kingReply, reply);
        assert(!reply.castlingGeometryChanged);
        assert(MoveList<LEGAL>(pos).contains(make<CASTLING>(drop ? SQ_E1 : SQ_E8,
                                                        drop ? SQ_A1 : SQ_A8)));
        const Move rookMove = make<NORMAL>(drop ? SQ_A1 : SQ_A8, drop ? SQ_B1 : SQ_B8);
        assert(pos.legal(rookMove));
        pos.do_move(rookMove, child);
        assert(!child.castlingGeometryChanged);
        pos.undo_move(rookMove);
        pos.undo_move(kingReply);
        pos.undo_move(grant);

        assert(pos.fen() == fen && pos.key() == key);
        assert(std::equal(std::begin(pos.castlingRightsMask), std::end(pos.castlingRightsMask), masks));
        assert(std::equal(std::begin(pos.castlingRookSquare), std::end(pos.castlingRookSquare), rooks));
        assert(std::equal(std::begin(pos.castlingPath), std::end(pos.castlingPath), paths));
        pos.do_null_move(granted);
        assert(!granted.castlingGeometryChanged);
        pos.undo_null_move();
    }
}

static void test_cached_check_detection() {
    const char* fens[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 10",
        "4k3/8/8/8/8/8/4B3/K3R3 w - - 0 1",
        "7k/8/8/8/3R3p/8/8/K7 w - - 0 1",
        "8/8/8/R3Pp1k/8/8/8/K7 w - f6 0 1",
        "k7/6P1/8/8/8/8/8/K7 w - - 0 1",
        "5k2/8/8/8/8/8/8/1K5R w H - 0 1"
    };
    for (const char* name : {"chess", "check-cache-ignore"})
        for (const char* fen : fens)
        {
            StateInfo root{};
            Position pos;
            pos.set(variants.get(name), fen, true, &root, nullptr);
            const std::string before = pos.fen();
            for (Move m : MoveList<LEGAL>(pos))
            {
                const bool predicted = pos.gives_check(m);
                StateInfo child{};
                pos.do_move(m, child);
                const bool actual = bool(pos.attackers_to_king(pos.square<KING>(pos.side_to_move()),
                                                               ~pos.side_to_move()));
                assert(predicted == actual);
                pos.undo_move(m);
                assert(pos.fen() == before);
            }
        }

    // A loaded position can already attack the opponent king. Sliding away
    // along the same line must keep that attack even beyond the cached ray.
    StateInfo root{};
    Position pos;
    pos.set(variants.get("check-cache-ignore"), "4k3/8/8/8/4R3/8/8/K7 w - - 0 1",
            false, &root, nullptr);
    assert(pos.gives_check(make<NORMAL>(SQ_E4, SQ_E2)));

    // When checks are allowed, an unchanged checker can satisfy the generic
    // discovered-check probe even if the moving blocker stays on its line.
    pos.set(variants.get("check-cache-ignore"), "4k2R/8/8/8/8/8/4K3/4R3 w - - 0 1",
            false, &root, nullptr);
    assert(pos.legal(make<NORMAL>(SQ_E2, SQ_E3)));
    assert(pos.gives_check(make<NORMAL>(SQ_E2, SQ_E3)));
}

static void test_two_leg_tt_move_roundtrip() {
#if defined(LARGEBOARDS)
    Move move = make_two_step(SQ_E4, SQ_E5, SQ_E6);
    assert(move_bits(move) & TwoLegFlag);
    TTEntry entry{};
    entry.save(0, VALUE_ZERO, false, BOUND_EXACT, DEPTH_OFFSET + 1, move, VALUE_ZERO);
    assert(entry.move() == move);
#endif
}

static void test_must_drop_evasion_to_two_leg_check() {
    StateInfo st{};
    Position pos;
    // The hook on d4 checks the king on g6 along a bent ray. A blast drop
    // near the hook removes it and must make every non-drop move illegal.
    pos.set(variants.get("test-must-drop-lion"),
            "k7/8/6K1/8/3h4/8/8/8[P] w - - 0 1", false, &st, nullptr);

    Move drop = make_drop(SQ_E5, PAWN, PAWN);
    assert(pos.evasion_checkers());
    assert(pos.legal(drop));
    assert(!pos.legal(make<NORMAL>(SQ_G6, SQ_G5)));
}

static void test_two_step_state_transitions() {
    StateInfo st{};
    Position pos;
    // Lion on e4, black rooks on d5 and c6 with black castling rights
    pos.set(variants.get("test-lion-state"),
            "r3k2r/8/2r5/3r4/4L3/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);

    const Key origKey = pos.key();
    const Key origMatKey = pos.state()->materialKey;

    // 1. First-leg-only capture (igui): e4 -> d5 (captures r) -> e4
    Move m_igui = make_two_step(SQ_E4, SQ_D5, SQ_E4);
    assert(pos.legal(m_igui));
    StateInfo next1{};
    pos.do_move(m_igui, next1);
    assert(pos.piece_on(SQ_D5) == NO_PIECE);
    assert(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.count<ROOK>(BLACK) == 3);
    pos.undo_move(m_igui);
    assert(pos.key() == origKey);
    assert(pos.state()->materialKey == origMatKey);
    assert(pos.piece_on(SQ_D5) == B_ROOK);
    assert(pos.count<ROOK>(BLACK) == 4);

    // 2. Double capture: e4 -> d5 (captures r) -> c6 (captures r)
    Move m_double = make_two_step(SQ_E4, SQ_D5, SQ_C6);
    assert(pos.legal(m_double));
    StateInfo next2{};
    pos.do_move(m_double, next2);
    assert(pos.piece_on(SQ_D5) == NO_PIECE);
    assert(pos.piece_on(SQ_C6) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.count<ROOK>(BLACK) == 2);
    pos.undo_move(m_double);
    assert(pos.key() == origKey);
    assert(pos.state()->materialKey == origMatKey);
    assert(pos.piece_on(SQ_D5) == B_ROOK);
    assert(pos.piece_on(SQ_C6) == B_ROOK);
    assert(pos.count<ROOK>(BLACK) == 4);

    // 3. First-leg capture of a piece with castling rights revokes those rights
    pos.set(variants.get("test-lion-state"),
            "r3k2r/6L1/8/8/8/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);
    const Key rookOrigKey = pos.key();
    const Key rookOrigMatKey = pos.state()->materialKey;
    const int rookOrigCastling = pos.state()->castlingRights;
    assert(rookOrigCastling & (1 << (BLACK * 2))); // Black has kingside castling rights

    Move m_cap_rook = make_two_step(SQ_G7, SQ_H8, SQ_G7);
    assert(pos.legal(m_cap_rook));
    StateInfo next3{};
    pos.do_move(m_cap_rook, next3);
    assert(!(pos.state()->castlingRights & (1 << (BLACK * 2)))); // Black kingside castling revoked!
    pos.undo_move(m_cap_rook);
    assert(pos.state()->castlingRights == rookOrigCastling);
    assert(pos.key() == rookOrigKey);
    assert(pos.state()->materialKey == rookOrigMatKey);
}

static void test_via_only_capture_effects() {
    StateInfo st{};
    Position pos;
    const char* fen = "7k/8/8/3r4/4L3/8/8/K7 w - - 0 1";
    Move m = make_two_step(SQ_E4, SQ_D5, SQ_E4);

    pos.set(variants.get("test-death-lion"), fen, false, &st, nullptr);
    assert(pos.legal(m));
    const Key deathKey = pos.key();
    const Key deathMaterialKey = pos.material_key();
    StateInfo death{};
    pos.do_move(m, death);
    assert(pos.piece_on(SQ_E4) == NO_PIECE);
    pos.undo_move(m);
    assert(pos.key() == deathKey);
    assert(pos.material_key() == deathMaterialKey);
    assert(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.piece_on(SQ_D5) == B_ROOK);

    pos.set(variants.get("test-color-lion"), fen, false, &st, nullptr);
    assert(pos.legal(m));
    const Key colorKey = pos.key();
    const Key colorMaterialKey = pos.material_key();
    StateInfo color{};
    pos.do_move(m, color);
    assert(pos.piece_on(SQ_E4) == make_piece(BLACK, CUSTOM_PIECE_1));
    pos.undo_move(m);
    assert(pos.key() == colorKey);
    assert(pos.material_key() == colorMaterialKey);
    assert(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1));

    pos.set(variants.get("test-petrify-transfer-lion"),
            "7k/8/8/3r4/4L3/8/8/K7[] w - - 0 1", false, &st, nullptr);
    assert(pos.legal(m));
    const Key petrifyKey = pos.key();
    const Key petrifyMaterialKey = pos.material_key();
    StateInfo petrify{};
    pos.do_move(m, petrify);
    assert(pos.count_in_hand(WHITE, ROOK) == 0);
    pos.undo_move(m);
    assert(pos.key() == petrifyKey);
    assert(pos.material_key() == petrifyMaterialKey);
    assert(pos.count_in_hand(WHITE, ROOK) == 0);
    assert(pos.piece_on(SQ_D5) == B_ROOK);
}

static void test_two_step_promotions() {
    StateInfo st{};
    Position pos;
    // In test-lion-state (chess baseline, rank 8 promoZone, promotionLimit q:1)
    // Board has no queen yet:
    pos.set(variants.get("test-lion-state"),
            "8/6L1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);

    Move m_promo = make_two_step(SQ_G7, SQ_F8, SQ_G8, true);
    Move m_nonpromo = make_two_step(SQ_G7, SQ_F8, SQ_G8, false);
    assert(pos.legal(m_promo));
    assert(pos.legal(m_nonpromo));

    const Key origKey = pos.key();
    const Key origMatKey = pos.state()->materialKey;
    StateInfo next{};
    pos.do_move(m_promo, next);
    assert(pos.piece_on(SQ_G8) == W_QUEEN);
    pos.undo_move(m_promo);
    assert(pos.piece_on(SQ_G7) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.key() == origKey);
    assert(pos.state()->materialKey == origMatKey);

    // Promotion limit test: if White already has a Queen, promoting to Queen is disallowed by promotionLimit = q:1
    pos.set(variants.get("test-lion-state"),
            "8/6L1/8/8/8/8/8/Q3K2k w - - 0 1", false, &st, nullptr);
    assert(!pos.legal(m_promo)); // Disallowed by promotionLimit!
    assert(pos.legal(m_nonpromo));

    // Mandatory promotion test
    pos.set(variants.get("test-mandatory-lion"),
            "8/6L1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);
    assert(pos.legal(m_promo));
    assert(!pos.legal(m_nonpromo)); // Disallowed because entering rank 8 without promoting

    // Promotion is mandatory even when the promotion limit makes it unavailable.
    pos.set(variants.get("test-mandatory-lion"),
            "8/6L1/8/8/8/8/8/Q3K2k w - - 0 1", false, &st, nullptr);
    assert(!pos.legal(m_promo));
    assert(!MoveList<QUIETS>(pos).contains(m_nonpromo));
}

static void test_capture_ordering_squares_and_recapture() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("test-lion-state"),
            "r3k2r/8/2r5/3r4/4L3/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);

    Move m_double = make_two_step(SQ_E4, SQ_D5, SQ_C6);
    Bitboard caps = pos.capture_squares(m_double);
    assert(caps & square_bb(SQ_D5));
    assert(caps & square_bb(SQ_C6));
    assert(!(caps & square_bb(SQ_E4)));
    assert(pos.capture_squares_unchecked(m_double) == caps);
}

static void test_two_step_promotion_ignores_morph() {
    StateInfo st{};
    Position pos;
    // captureMorph must not apply on top of a two-step promotion: a promoting
    // capture ends as the promoted piece, like ordinary PIECE_PROMOTION.
    pos.set(variants.get("test-morph-lion"),
            "6r1/6L1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);

    Move m_promo = make_two_step(SQ_G7, SQ_F8, SQ_G8, true);
    assert(pos.legal(m_promo));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_promo, next);
    assert(pos.piece_on(SQ_G8) == W_QUEEN);
    pos.undo_move(m_promo);
    assert(pos.key() == origKey);

    // A non-promoting single capture still morphs into the victim type.
    Move m_plain = make_two_step(SQ_G7, SQ_F8, SQ_G8, false);
    assert(pos.legal(m_plain));
    StateInfo next2{};
    pos.do_move(m_plain, next2);
    assert(pos.piece_on(SQ_G8) == W_ROOK);
    pos.undo_move(m_plain);
    assert(pos.key() == origKey);

    pos.set(variants.get("test-morph-lion"),
            "5r2/6L1/8/8/8/8/8/K3k3 w - - 0 1", false, &st, nullptr);
    Move m_check = make_two_step(SQ_G7, SQ_F8, SQ_E7);
    assert(pos.legal(m_check));
    SimulatedMoveInfo simulated = pos.simulated_move_info(m_check);
    assert(simulated.placedPiece == W_ROOK);
    assert(simulated.colorOccupancy[WHITE] & square_bb(SQ_E7));
    assert(simulated.type_pieces(WHITE, ROOK) & square_bb(SQ_E7));
    assert(!(simulated.occupiedAfterEffects & square_bb(SQ_F8)));
    assert(pos.gives_check(m_check));
    StateInfo checkNext{};
    pos.do_move(m_check, checkNext);
    assert(pos.piece_on(SQ_E7) == W_ROOK);
    assert(pos.checkers() & square_bb(SQ_E7));
    pos.undo_move(m_check);
}

static void test_two_step_double_capture_rejects_ambiguous_effects() {
    StateInfo st{};
    Position pos;
    // With captureMorph active, a double capture has two victims but morph is
    // defined for one: reject instead of morphing into an arbitrary victim.
    // Single-leg captures remain well-defined and legal.
    pos.set(variants.get("test-morph-lion"),
            "r3k2r/8/2r5/3r4/4L3/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);

    Move m_double = make_two_step(SQ_E4, SQ_D5, SQ_C6);
    assert(!pos.legal(m_double));

    Move m_igui = make_two_step(SQ_E4, SQ_D5, SQ_E4);
    assert(pos.legal(m_igui));
    const Key morphOrigKey = pos.key();
    const Key morphOrigMaterialKey = pos.material_key();
    StateInfo morphNext{};
    pos.do_move(m_igui, morphNext);
    assert(pos.piece_on(SQ_E4) == W_ROOK);
    pos.undo_move(m_igui);
    assert(pos.key() == morphOrigKey);
    assert(pos.material_key() == morphOrigMaterialKey);
    assert(pos.piece_on(SQ_D5) == B_ROOK);

    Move m_to_only = make_two_step(SQ_E4, SQ_E5, SQ_D5, false);
    assert(pos.legal(m_to_only));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_to_only, next);
    assert(pos.piece_on(SQ_D5) == W_ROOK);
    pos.undo_move(m_to_only);
    assert(pos.key() == origKey);
}

static void test_two_step_piece_specific_promotion_zone() {
    StateInfo st{};
    Position pos;
    // test-piece-zone-lion promotes the lion to Q on *7 but pawns to R on *8,
    // so the global zone (*7|*8) is wider than the lion's own zone (*7).
    // From d6, landing on f8 is outside the lion zone: promotion is illegal
    // even though the landing square is inside the global zone.
    pos.set(variants.get("test-piece-zone-lion"),
            "8/8/3L4/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);

    Move m_promo = make_two_step(SQ_D6, SQ_E7, SQ_F8, true);
    Move m_plain = make_two_step(SQ_D6, SQ_E7, SQ_F8, false);
    assert(!pos.legal(m_promo));
    assert(pos.legal(m_plain));

    // From e7 the origin square is inside the lion zone, so promotion is fine.
    pos.set(variants.get("test-piece-zone-lion"),
            "8/4L3/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);
    Move m_promo2 = make_two_step(SQ_E7, SQ_F8, SQ_F7, true);
    assert(pos.legal(m_promo2));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_promo2, next);
    assert(pos.piece_on(SQ_F7) == W_QUEEN);
    pos.undo_move(m_promo2);
    assert(pos.key() == origKey);
}

static void test_two_step_via_capture_restrictions() {
    StateInfo st{};
    Position pos;
    // mutuallyImmuneTypes = l forbids lion-on-lion captures. captured_piece()
    // only sees the primary (to) victim, so a double capture whose forbidden
    // victim is on the via leg must be rejected explicitly.
    // White lion e4, black lion d5, black rook c6/d4.
    pos.set(variants.get("test-forbidden-lion"),
            "r3k2r/8/2r5/3l4/3rL3/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);

    // Double capture e4->d5(lion)->c6(rook): forbidden via victim.
    Move m_double = make_two_step(SQ_E4, SQ_D5, SQ_C6);
    assert(!pos.legal(m_double));

    // Igui via-capture of the lion is caught by the primary-victim check.
    Move m_igui = make_two_step(SQ_E4, SQ_D5, SQ_E4);
    assert(!pos.legal(m_igui));

    // Single via-capture of an allowed victim stays legal.
    Move m_single = make_two_step(SQ_E4, SQ_D4, SQ_C4, false);
    assert(pos.legal(m_single));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_single, next);
    assert(pos.piece_on(SQ_D4) == NO_PIECE);
    assert(pos.piece_on(SQ_C4) == make_piece(WHITE, CUSTOM_PIECE_1));
    pos.undo_move(m_single);
    assert(pos.key() == origKey);
    assert(pos.piece_on(SQ_D4) == B_ROOK);
}

static void test_hook_state_transitions() {
    StateInfo st{};
    Position pos;
    // Hook rook legs (R-R): bend must be on a rook ray, transit rays empty,
    // sliders cannot jump over pieces. Bent-path only: straight moves belong
    // to the ordinary Betza component.
    // White hook e4, black rooks e5/f5. The white king stands off the
    // e-file so the hook is not pinned by the e5 rook.
    pos.set(variants.get("test-hook-state"),
            "4k3/8/8/4rr2/4H3/8/8/K7 w - - 0 1", false, &st, nullptr);

    // Single bent capture around a 90-degree turn.
    Move m_double = make_hook(SQ_E4, SQ_F4, SQ_F5, false);
    assert(pos.legal(m_double));
    const Key origKey = pos.key();
    const Key origMatKey = pos.state()->materialKey;
    StateInfo next{};
    pos.do_move(m_double, next);
    assert(pos.piece_on(SQ_E5) == B_ROOK);
    assert(pos.piece_on(SQ_F5) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.count<ROOK>(BLACK) == 1);
    pos.undo_move(m_double);
    assert(pos.key() == origKey);
    assert(pos.state()->materialKey == origMatKey);
    assert(pos.piece_on(SQ_E5) == B_ROOK);
    assert(pos.piece_on(SQ_F5) == B_ROOK);

    // Double capture is illegal: hooks stop on capture.
    Move m_both = make_hook(SQ_E4, SQ_E5, SQ_F5, false);
    assert(!pos.legal(m_both));

    // Cannot jump over the e6 rook: e4->e5->e7 is not pseudo-legal.
    // (Path geometry is validated in pseudo_legal(), not legal().)
    Move m_jump = make_hook(SQ_E4, SQ_E5, SQ_E7, false);
    assert(!pos.pseudo_legal(m_jump));
    assert(!pos.pseudo_legal(make_hook(SQ_E4, SQ_D4, SQ_E4, false)));

    // Diagonal bend is outside the R-R mask.
    Move m_diag = make_hook(SQ_E4, SQ_E5, SQ_F6, false);
    assert(!pos.pseudo_legal(m_diag));
}

static void test_hook_capture_limits() {
    StateInfo st{};
    Position pos;
    // Hooks are single-capture: the double is illegal, singles stay legal.
    // Kings stand off the e-file so captures are judged on limits alone.
    pos.set(variants.get("test-hook-state"),
            "7k/8/8/4rr2/4H3/8/8/K7 w - - 0 1", false, &st, nullptr);

    Move m_double = make_hook(SQ_E4, SQ_E5, SQ_F5, false);
    assert(!pos.legal(m_double));

    Move m_single = make_hook(SQ_E4, SQ_F4, SQ_F5, false);
    assert(pos.legal(m_single));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_single, next);
    assert(pos.piece_on(SQ_E5) == B_ROOK);
    assert(pos.piece_on(SQ_F5) == make_piece(WHITE, CUSTOM_PIECE_1));
    assert(pos.count<ROOK>(BLACK) == 1);
    pos.undo_move(m_single);
    assert(pos.key() == origKey);
    assert(pos.piece_on(SQ_E5) == B_ROOK);
    assert(pos.piece_on(SQ_F5) == B_ROOK);
}

static void test_single_hook_capture_transfer() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("test-hook-two-boards"), "7k/8/8/4p3/4H3/8/8/K7 w - - 0 1", false, &st, nullptr);
    // Bent single capture e4-e5-f5 is illegal here (f5 empty); use e4-f4-f5
    // with the pawn moved to f5.
    pos.set(variants.get("test-hook-two-boards"), "7k/8/8/5p2/4H3/8/8/K7 w - - 0 1", false, &st, nullptr);
    Move capture = make_hook(SQ_E4, SQ_F4, SQ_F5, false);
    assert(pos.legal(capture));
    StateInfo next{};
    pos.do_move(capture, next);
    assert(pos.piece_to_partner() == "p");
}

static void test_hook_promotions() {
    StateInfo st{};
    Position pos;
    // Hook promotions use the from|to squares like two-step promotions.
    pos.set(variants.get("test-hook-promo-state"),
            "8/6H1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);

    Move m_promo = make_hook(SQ_G7, SQ_G8, SQ_H8, true);
    Move m_plain = make_hook(SQ_G7, SQ_G8, SQ_H8, false);
    assert(pos.legal(m_promo));
    assert(pos.legal(m_plain));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m_promo, next);
    assert(pos.piece_on(SQ_H8) == W_QUEEN);
    pos.undo_move(m_promo);
    assert(pos.key() == origKey);
    assert(pos.piece_on(SQ_G7) == make_piece(WHITE, CUSTOM_PIECE_1));
}

static void test_hook_transit_does_not_promote() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("test-hook-path-promo"), "k7/8/8/8/4H3/8/8/7K w - - 0 1", false, &st, nullptr);
    Move crossing = make_hook(SQ_E4, SQ_E5, SQ_F5, true);
    Move notCrossing = make_hook(SQ_E4, SQ_F4, SQ_F5, true);
    assert(!pos.legal(crossing));
    assert(!pos.legal(notCrossing));
    assert(!MoveList<LEGAL>(pos).contains(crossing));
    assert(!MoveList<LEGAL>(pos).contains(notCrossing));
}

static void test_quiet_two_leg_promotion_is_tactical() {
    StateInfo st{};
    Position pos;
    // A quiet (victimless) two-step promotion must appear in the CAPTURES
    // generation bucket, exactly like an ordinary quiet pawn promotion.
    pos.set(variants.get("test-lion-promo-only"),
            "8/8/6L1/8/8/8/8/4K1k1 w - - 0 1", false, &st, nullptr);
    Move m_quiet_promo = make_two_step(SQ_G6, SQ_G7, SQ_G8, true);
    assert(pos.legal(m_quiet_promo));
    assert(!pos.capture(m_quiet_promo));
    assert(MoveList<CAPTURES>(pos).contains(m_quiet_promo));
    assert(pos.capture_or_promotion(m_quiet_promo));
    // A quiet promotion searched in CAPTURES must not be duplicated in QUIETS.
    assert(!MoveList<QUIETS>(pos).contains(m_quiet_promo));
    assert(pos.gives_check(m_quiet_promo));
    assert(!MoveList<QUIET_CHECKS>(pos).contains(m_quiet_promo));
    Move m_quiet = make_two_step(SQ_G6, SQ_G7, SQ_G8, false);
    assert(!MoveList<CAPTURES>(pos).contains(m_quiet));
    assert(MoveList<QUIETS>(pos).contains(m_quiet));

    pos.set(variants.get("chess"),
            "8/6P1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);
    Move m_pawn_promo = make<PROMOTION>(SQ_G7, SQ_G8, QUEEN);
    // Ordinary pawn quiet promotions are tactical for search ordering even
    // though the fairy pawn generator currently keeps them out of CAPTURES.
    assert(pos.capture_or_promotion(m_pawn_promo));

    // Hook quiet promotions follow the same policy.
    pos.set(variants.get("test-hook-promo-state"),
            "8/6H1/8/8/8/8/8/4K2k w - - 0 1", false, &st, nullptr);
    Move m_hook_quiet_promo = make_hook(SQ_G7, SQ_G8, SQ_H8, true);
    assert(pos.legal(m_hook_quiet_promo));
    assert(!pos.capture(m_hook_quiet_promo));
    assert(MoveList<CAPTURES>(pos).contains(m_hook_quiet_promo));
    assert(pos.capture_or_promotion(m_hook_quiet_promo));
    assert(!MoveList<QUIETS>(pos).contains(m_hook_quiet_promo));
    assert(pos.gives_check(m_hook_quiet_promo));
    assert(!MoveList<QUIET_CHECKS>(pos).contains(m_hook_quiet_promo));
    // Quiet non-promotions stay out of CAPTURES.
    Move m_hook_quiet = make_hook(SQ_G7, SQ_G8, SQ_H8, false);
    assert(!MoveList<CAPTURES>(pos).contains(m_hook_quiet));
    assert(MoveList<QUIETS>(pos).contains(m_hook_quiet));
}

static void test_igui_clears_not_moved() {
    StateInfo st{};
    Position pos;
    pos.set(variants.get("test-lion-state"),
            "r3k2r/8/2r5/3r4/4L3/8/8/R3K2R w KQkq - 0 1", false, &st, nullptr);
    assert(pos.not_moved_pieces(WHITE) & SQ_E4);

    // Quiet igui: the board is unchanged but the piece has moved.
    Move m_igui = make_two_step(SQ_E4, SQ_E5, SQ_E4);
    assert(pos.legal(m_igui));
    StateInfo n1{};
    pos.do_move(m_igui, n1);
    assert(!(pos.not_moved_pieces(WHITE) & SQ_E4));
    pos.undo_move(m_igui);
    assert(pos.not_moved_pieces(WHITE) & SQ_E4);

    // Capturing igui.
    Move m_cap = make_two_step(SQ_E4, SQ_D5, SQ_E4);
    StateInfo n2{};
    pos.do_move(m_cap, n2);
    assert(!(pos.not_moved_pieces(WHITE) & SQ_E4));
    pos.undo_move(m_cap);
    assert(pos.not_moved_pieces(WHITE) & SQ_E4);
    assert(pos.piece_on(SQ_D5) == B_ROOK);
}

static void test_narrow_board_direction_alias() {
    StateInfo st{};
    Position pos;
    // 2-file cylinder: E and W both step A1->B1. Pseudo-legality accepts
    // either valid route even though move generation emits one canonical path.
    pos.set(variants.get("test-narrow-lion"),
            "1k/2/2/2/2/2/K1/H1 w - - 0 1", false, &st, nullptr);
    Move m = make_two_step(SQ_A1, SQ_B1, SQ_A1);
    assert(pos.pseudo_legal(m));
    assert(pos.legal(m));

    std::vector<Move> moves;
    for (Move move : MoveList<LEGAL>(pos))
    {
        assert(std::find(moves.begin(), moves.end(), move) == moves.end());
        moves.push_back(move);
    }
}

static void test_blast_via_capture() {
    StateInfo st{};
    Position pos;
    // Via-only capture under blastOnCapture: the blast is centered on the
    // via square, removing the victim, the adjacent bystander, and the mover.
    pos.set(variants.get("test-blast-lion"),
            "7k/8/3b4/3r4/4L3/8/8/K7 w - - 0 1", false, &st, nullptr);
    Move m = make_two_step(SQ_E4, SQ_D5, SQ_E4);
    assert(pos.legal(m));
    const Key origKey = pos.key();
    StateInfo next{};
    pos.do_move(m, next);
    assert(pos.piece_on(SQ_D5) == NO_PIECE);
    assert(pos.piece_on(SQ_D6) == NO_PIECE);
    assert(pos.piece_on(SQ_E4) == NO_PIECE);
    pos.undo_move(m);
    assert(pos.key() == origKey);
    assert(pos.piece_on(SQ_D5) == B_ROOK);
    assert(pos.piece_on(SQ_D6) == B_BISHOP);
    assert(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1));
}

static void test_two_leg_special_subtype_isolation() {
    StateInfo st{};
    Position pos;
    // A clone-capable piece using two-step movement must not decode as a
    // clone: two-leg moves reuse SPECIAL with a subtype, while clones are
    // plain SPECIAL moves.
    pos.set(variants.get("test-clone-lion"),
            "4k3/8/8/8/4L3/8/8/4K3 w - - 0 1", false, &st, nullptr);
    Move m_multi = make_two_step(SQ_E4, SQ_E5, SQ_E6, false);
    assert(pos.pseudo_legal(m_multi));
    assert(!pos.is_clone_move(m_multi));

    // An igui two-leg move (from == to) must not decode as opening
    // self-removal, which is also a plain SPECIAL from == to move.
    pos.set(variants.get("test-opening-lion"),
            "4k3/8/8/8/4L3/8/8/4K3 w - - 0 1", false, &st, nullptr);
    assert(pos.in_opening_self_removal_phase());
    Move m_igui = make_two_step(SQ_E4, SQ_D5, SQ_E4, false);
    assert(!pos.is_opening_self_removal_move(m_igui));
    assert(!pos.legal(m_igui));
}

static void test_hook_royal_attacks() {
    StateInfo st{};
    Position pos;
    // The h:0 hook piece has no Betza movement, so every attack below must
    // come from the shared two-leg attack model, not ordinary rays.
    // Bent-path only: straight adjacent attacks are NOT hook attacks.

    // No bend capture: white hook e4 does not attack the adjacent black king.
    pos.set(variants.get("test-hook-state"),
            "8/8/8/4k3/4H3/8/8/4K3 b - - 0 1", false, &st, nullptr);
    assert(!pos.evasion_checkers());
    assert(!pos.requires_full_evasion_generation());
    // King takes the adjacent hook.
    assert(pos.legal(make<NORMAL>(SQ_E5, SQ_E4)));

    // Final-leg capture: white hook e4 turns at e5 and attacks f5.
    pos.set(variants.get("test-hook-state"),
            "8/8/8/5k2/4H3/8/8/4K3 b - - 0 1", false, &st, nullptr);
    assert(pos.evasion_checkers());
    assert(pos.requires_full_evasion_generation());

    // King movement into a hook attack is illegal: d5 is checked via e5 and
    // d6 is attacked via e6, so the king cannot flee there.
    pos.set(variants.get("test-hook-state"),
            "8/8/8/3k4/4H3/8/8/4K3 b - - 0 1", false, &st, nullptr);
    assert(pos.evasion_checkers());
    assert(pos.requires_full_evasion_generation());
    assert(!pos.legal(make<NORMAL>(SQ_D5, SQ_D6)));

    // Capturing a royal on the bend is rejected: the hook must stop on
    // capture and cannot turn onto f5.
    pos.set(variants.get("test-hook-state"),
            "8/8/8/4k3/4H3/8/8/4K3 w - - 0 1", false, &st, nullptr);
    assert(!pos.legal(make_hook(SQ_E4, SQ_E5, SQ_F5, false)));

    // gives_check: after turning at e5 to f5, the hook attacks g6.
    pos.set(variants.get("test-hook-state"),
            "8/8/6k1/8/4H3/8/8/4K3 w - - 0 1", false, &st, nullptr);
    Move m_check = make_hook(SQ_E4, SQ_E5, SQ_F5, false);
    assert(pos.legal(m_check));
    assert(pos.gives_check(m_check));

    // Direct hook checks also work when the royal is a non-king piece.
    pos.set(variants.get("test-hook-nonking-state"),
            "8/8/6q1/8/4H3/8/8/4Q3 w - - 0 1", false, &st, nullptr);
    Move m_nonking_check = make_hook(SQ_E4, SQ_E5, SQ_F5, false);
    assert(pos.legal(m_nonking_check));
    assert(pos.gives_check(m_nonking_check));

    // Non-king move exposing the king to a bent hook attack is illegal:
    // Bd2 vacates the d-file, opening the d5-d1-e1 bend onto the white king.
    // (The d5-e5-e1 bend stays blocked by the e2 pawn.)
    pos.set(variants.get("test-hook-state"),
            "k7/8/8/3h4/8/8/P2BP3/4K3 w - - 0 1", false, &st, nullptr);
    assert(!pos.evasion_checkers());
    assert(!pos.legal(make<NORMAL>(SQ_D2, SQ_E3)));
    assert(pos.legal(make<NORMAL>(SQ_A2, SQ_A3)));
}

static void test_blast_capture_evasion_to_two_leg_check() {
    StateInfo st{};
    Position pos;
    // Capturing d4's pawn blasts the hook checking g6's king from e4
    // (bent via g4). This capture neither takes the checker nor lands on a
    // conventional interposition square, so checked-position capture queries
    // need full legal move generation.
    pos.set(variants.get("test-hook-blast-state"),
            "k7/8/6K1/8/3ph3/3R4/8/8 w - - 0 1", false, &st, nullptr);
    Move m = make<NORMAL>(SQ_D3, SQ_D4);
    assert(pos.evasion_checkers());
    assert(pos.legal(m));
    assert(pos.has_capture());

    // A hook captures the checking rook around the corner; the blast clears
    // the neighboring pawn as well.
    pos.set(variants.get("test-hook-blast-state"),
            "7k/8/8/8/8/8/pH6/r6K w - - 0 1", false, &st, nullptr);
    Move hookCapture = make_hook(SQ_B2, SQ_B1, SQ_A1, false);
    assert(pos.evasion_checkers());
    assert(pos.legal(hookCapture));
    assert(MoveList<LEGAL>(pos).contains(hookCapture));
}

static void test_two_step_vs_jump() {
    StateInfo st{};
    Position pos;
    // Horned Falcon: fD jumps over transit square, while two-step visits it
    pos.set(variants.get("test-horned-falcon"),
            "8/8/8/8/4P3/8/4H3/8 w - - 0 1", false, &st, nullptr);
    // e2e4 is a forward Dabbaba jump (fD) over friendly e3:
    Move m_jump = make<NORMAL>(SQ_E2, SQ_E4);
    assert(pos.legal(m_jump));
    // e2e3e4 is a two-step move visiting e3, which is empty here, but if e3 is blocked:
    pos.set(variants.get("test-horned-falcon"),
            "8/8/8/8/4p3/4P3/4H3/8 w - - 0 1", false, &st, nullptr);
    assert(pos.legal(m_jump)); // fD jumps over friendly e3!
    Move m_two_step = make_two_step(SQ_E2, SQ_E3, SQ_E4);
    assert(!pos.legal(m_two_step)); // two-step blocked by friendly e3!
}

static void test_crush_state_and_undo() {
    StateInfo root{};
    Position pos;
    pos.set(variants.get("test-crush"), "8/8/8/4k3/4K3/8/1P6/8 w - - 0 1",
            false, &root, nullptr);
    const Key rootKey = pos.key();
    const std::string rootFen = pos.fen();

    const Move m1 = make<NORMAL>(SQ_E4, SQ_D4);
    const Move m2 = make<NORMAL>(SQ_E5, SQ_D5);
    const Move m3 = make<NORMAL>(SQ_D4, SQ_E4);
    const Move m4 = make<NORMAL>(SQ_D5, SQ_E5);
    StateInfo s1{}, s2{}, s3{}, s4{};
    assert(pos.legal(m1));
    pos.do_move(m1, s1);
    assert(pos.wall_squares() == Bitboard(0));
    assert(pos.piece_on(SQ_B2) == make_piece(WHITE, PAWN));

    assert(pos.legal(m2));
    pos.do_move(m2, s2);
    assert(pos.wall_squares() & square_bb(SQ_A1));
    assert(pos.wall_squares() & square_bb(SQ_H8));
    assert(!(pos.wall_squares() & square_bb(SQ_B2)));
    assert(pos.piece_on(SQ_B2) == make_piece(WHITE, PAWN));
    const std::string afterFirstCrush = pos.fen();

    StateInfo reloadedState{};
    Position reloaded;
    reloaded.set(variants.get("test-crush"), afterFirstCrush, false, &reloadedState, nullptr);
    assert(reloaded.fen() == afterFirstCrush);
    assert(reloaded.key() == pos.key());
    assert(reloaded.wall_squares() == pos.wall_squares());
    assert(reloaded.piece_on(SQ_B2) == make_piece(WHITE, PAWN));

    assert(pos.legal(m3));
    pos.do_move(m3, s3);
    assert(!(pos.wall_squares() & square_bb(SQ_B2)));
    assert(pos.legal(m4));
    pos.do_move(m4, s4);
    assert(pos.wall_squares() & square_bb(SQ_B2));
    assert(pos.piece_on(SQ_B2) == NO_PIECE);
    assert(pos.wall_squares() & square_bb(SQ_G2));
    assert(!(pos.wall_squares() & square_bb(SQ_E4)));

    pos.undo_move(m4);
    pos.undo_move(m3);
    assert(pos.fen() == afterFirstCrush);
    assert(pos.wall_squares() == reloaded.wall_squares());
    assert(pos.key() == reloaded.key());
    pos.undo_move(m2);
    pos.undo_move(m1);
    assert(pos.fen() == rootFen);
    assert(pos.key() == rootKey);
    assert(pos.wall_squares() == Bitboard(0));
    assert(pos.piece_on(SQ_B2) == make_piece(WHITE, PAWN));

    Position castlingPos;
    StateInfo castleRoot{}, castleNext{}, castleReply{};
    castlingPos.set(variants.get("test-crush"),
                    "r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1",
                    false, &castleRoot, nullptr);
    const Move whitePawn = make<NORMAL>(SQ_E2, SQ_E4);
    const Move blackPawn = make<NORMAL>(SQ_E7, SQ_E5);
    assert(castlingPos.can_castle(ANY_CASTLING));
    assert(castlingPos.legal(whitePawn));
    castlingPos.do_move(whitePawn, castleNext);
    assert(castlingPos.can_castle(ANY_CASTLING));
    assert(castlingPos.legal(blackPawn));
    castlingPos.do_move(blackPawn, castleReply);
    assert(!castlingPos.can_castle(ANY_CASTLING));
    assert(castlingPos.piece_on(SQ_E1) == NO_PIECE);
    assert(castlingPos.piece_on(SQ_A1) == NO_PIECE);
    castlingPos.undo_move(blackPawn);
    assert(castlingPos.can_castle(ANY_CASTLING));
    castlingPos.undo_move(whitePawn);
    assert(castlingPos.can_castle(ANY_CASTLING));

    Position colorPos;
    StateInfo colorRoot{}, colorNext{};
    colorPos.set(variants.get("test-crush-color"),
                 "8/8/4k3/8/3K4/8/4r3/8 b - - 0 1", false, &colorRoot, nullptr);
    const Key colorKey = colorPos.key();
    const std::string colorFen = colorPos.fen();
    const Move colorMove = make<NORMAL>(SQ_E2, SQ_E1);
    assert(colorPos.legal(colorMove));
    colorPos.do_move(colorMove, colorNext);
    assert(colorPos.wall_squares() & square_bb(SQ_E1));
    assert(colorPos.piece_on(SQ_E1) == NO_PIECE);
    assert(colorPos.piece_on(SQ_E2) == NO_PIECE);
    colorPos.undo_move(colorMove);
    assert(colorPos.fen() == colorFen);
    assert(colorPos.key() == colorKey);
    assert(colorPos.piece_on(SQ_E2) == make_piece(BLACK, ROOK));
}

static void test_crush_limit_boundary() {
    Position pos;
    StateInfo root{}, s1{}, s2{};
    pos.set(variants.get("test-crush-limit"), "8/8/8/4k3/4K3/8/1P6/8 w - - 0 1",
            false, &root, nullptr);
    const Key rootKey = pos.key();
    const std::string rootFen = pos.fen();

    const Move m1 = make<NORMAL>(SQ_E4, SQ_D4);
    const Move m2 = make<NORMAL>(SQ_E5, SQ_D5);
    assert(pos.legal(m1));
    pos.do_move(m1, s1);
    const Key beforeLimitKey = pos.key();
    const std::string beforeLimitFen = pos.fen();

    Position reloadBefore;
    StateInfo reloadBeforeState{};
    reloadBefore.set(variants.get("test-crush-limit"), beforeLimitFen, false, &reloadBeforeState, nullptr);
    assert(reloadBefore.fen() == beforeLimitFen);
    assert(reloadBefore.key() == beforeLimitKey);

    assert(pos.legal(m2));
    pos.do_move(m2, s2);
    const Key afterLimitKey = pos.key();
    const std::string afterLimitFen = pos.fen();
    assert(pos.wall_squares() & square_bb(SQ_A1));
    assert(!(pos.wall_squares() & square_bb(SQ_B2)));

    Position reloadAfter;
    StateInfo reloadAfterState{};
    reloadAfter.set(variants.get("test-crush-limit"), afterLimitFen, false, &reloadAfterState, nullptr);
    assert(reloadAfter.fen() == afterLimitFen);
    assert(reloadAfter.key() == afterLimitKey);

    pos.undo_move(m2);
    assert(pos.fen() == beforeLimitFen);
    assert(pos.key() == beforeLimitKey);
    StateInfo s2Again{};
    pos.do_move(m2, s2Again);
    assert(pos.fen() == afterLimitFen);
    assert(pos.key() == afterLimitKey);

    const Move cycle[] = {
        make<NORMAL>(SQ_D4, SQ_E4), make<NORMAL>(SQ_D5, SQ_E5),
        make<NORMAL>(SQ_E4, SQ_D4), make<NORMAL>(SQ_E5, SQ_D5)
    };
    StateInfo cycleStates[4];
    for (int i = 0; i < 4; ++i)
    {
        assert(pos.legal(cycle[i]));
        pos.do_move(cycle[i], cycleStates[i]);
    }
    assert(pos.key() == afterLimitKey);
    assert(pos.state()->repetition != 0);
    pos.undo_move(cycle[3]);
    pos.undo_move(cycle[2]);
    pos.undo_move(cycle[1]);
    pos.undo_move(cycle[0]);
    pos.undo_move(m2);
    pos.undo_move(m1);
    assert(pos.fen() == rootFen);
    assert(pos.key() == rootKey);
}

static void test_crush_review_regressions() {
    // Finite crushLimit mixes the absolute ply, so positions with different
    // remaining collapse counts cannot share a same-phase key.
    Position first, second;
    StateInfo firstState{}, secondState{};
    first.set(variants.get("test-crush-limit-two"),
              "8/8/4k3/8/8/8/1K6/8 w - - 0 1", false, &firstState, nullptr);
    second.set(variants.get("test-crush-limit-two"),
               "8/8/4k3/8/8/8/1K6/8 w - - 0 2", false, &secondState, nullptr);
    assert(first.key() != second.key());

    // Capturing the enemy commoner king in a drop variant ends the game by
    // extinction, transfers the captured commoner to hand, and undoes cleanly.
    {
        Position pos;
        StateInfo root{}, next{};
        const std::string rootFen = "8/8/4k3/4R3/8/4K3/8/8[] w - - 0 1";
        pos.set(variants.get("test-crush-drops"), rootFen, false, &root, nullptr);
        const Key rootKey = pos.key();
        const Move m = make<NORMAL>(SQ_E5, SQ_E6);
        assert(pos.legal(m));
        pos.do_move(m, next);
        assert(pos.fen() == "8/8/4R3/8/8/4K3/8/8[K] b - - 0 1");
        assert(pos.count_in_hand(WHITE, COMMONER) == 1);
        assert(pos.count_in_hand(BLACK, COMMONER) == 0);
        assert(pos.is_immediate_game_end());
        pos.undo_move(m);
        assert(pos.fen() == rootFen);
        assert(pos.key() == rootKey);
        assert(pos.count_in_hand(WHITE, COMMONER) == 0);
        assert(pos.count_in_hand(BLACK, COMMONER) == 0);
    }

    // extinctionSimulValue governs both immediate adjudication and blast SEE
    // when both sides go extinct simultaneously.
    {
        const std::string blastFen = "8/8/8/8/3kK3/4r3/8/8 w - - 0 1";
        const Move blastMove = make<NORMAL>(SQ_E4, SQ_E3);
        Position pos;
        StateInfo root{}, next{};
        Value res = VALUE_NONE;

        pos.set(variants.get("nocheckatomic"), blastFen, false, &root, nullptr);
        pos.do_move(blastMove, next);
        assert(pos.is_immediate_game_end(res) && res == mate_in(0));

        pos.set(variants.get("test-blast-simul-default"), blastFen, false, &root, nullptr);
        assert(!pos.see_ge(blastMove, VALUE_ZERO));
        pos.do_move(blastMove, next);
        assert(pos.is_immediate_game_end(res) && res == mate_in(0));

        pos.set(variants.get("test-blast-simul-draw"), blastFen, false, &root, nullptr);
        assert(pos.see_ge(blastMove, VALUE_ZERO));
        assert(!pos.see_ge(blastMove, Value(1)));
        pos.do_move(blastMove, next);
        assert(pos.is_immediate_game_end(res) && res == VALUE_DRAW);

        pos.set(variants.get("test-blast-simul-win"), blastFen, false, &root, nullptr);
        assert(pos.see_ge(blastMove, Value(1)));
        pos.do_move(blastMove, next);
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        // Default extinctionAllPieceTypes=true with a single extinction type
        // honors extinctionSimulValue in SEE when the last copies are blasted,
        // and does not falsely trigger extinction when an extra copy survives.
        pos.set(variants.get("test-blast-simul-win-default-all"), blastFen, false, &root, nullptr);
        assert(pos.see_pruning_unreliable(blastMove, false));
        assert(pos.see_ge(blastMove, Value(1)));
        pos.do_move(blastMove, next);
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        pos.set(variants.get("test-blast-simul-win-default-all"),
                "7k/8/8/8/3kK3/4r3/8/8 w - - 0 1", false, &root, nullptr);
        assert(!pos.see_ge(blastMove, VALUE_ZERO));

        // Multi-type extinctionAllPieceTypes=true under blastOnSameTypeCapture
        // and blastCenter=false directly captured targets must both be modeled
        // in blast_see() and exempt from SEE pruning.
        const Move pawnBlast = make<NORMAL>(SQ_D3, SQ_E4);
        pos.set(variants.get("test-blast-same-multi"),
                "8/1p6/p7/3QRq2/3Kpk2/3P4/8/8 w - - 0 2", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(pawnBlast, false));
        assert(pos.see_ge(pawnBlast, Value(1)));
        pos.do_move(pawnBlast, next);
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        pos.set(variants.get("test-blast-nocenter-simul"),
                "8/8/8/8/3Kpk2/3P4/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(pawnBlast, false));
        assert(pos.see_ge(pawnBlast, Value(1)));
        pos.do_move(pawnBlast, next);
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        // Blast promotion converts blasted pieces instead of removing them, so
        // blast_see() must not report a terminal win when play continues.
        const Move promoteBlast = make<NORMAL>(SQ_D3, SQ_D4);
        pos.set(variants.get("test-blast-promote-simul"),
                "8/8/8/4k3/3p4/2KQ4/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(promoteBlast, false));
        assert(!pos.see_ge(promoteBlast, VALUE_MATE_IN_MAX_PLY));
        pos.do_move(promoteBlast, next);
        assert(pos.fen() == "8/8/8/4r3/8/2R5/8/8 b - - 0 1");
        assert(!pos.is_immediate_game_end(res));

        // Rifle captures keep the shooter on `from`; blast_see() must still
        // count `from` when removed as blast center or adjacent blast victim.
        const Move rifleBlast = make<NORMAL>(SQ_E4, SQ_E5);
        for (const char* varName : {"test-blast-rifle-mover-simul", "test-blast-rifle-adj-simul"})
        {
            pos.set(variants.get(varName), "8/8/8/4k3/4K3/8/8/8 w - - 0 1", false, &root, nullptr);
            assert(pos.see_pruning_unreliable(rifleBlast, false));
            assert(pos.see_ge(rifleBlast, VALUE_ZERO));
            assert(!pos.see_ge(rifleBlast, Value(1)));
            pos.do_move(rifleBlast, next);
            assert(pos.is_immediate_game_end(res) && res == VALUE_DRAW);
        }

        // Center-only rifle capture (no orthogonal/diagonal blast) leaves the
        // shooter alive on `from`, so blast_see() must score a win, not draw.
        pos.set(variants.get("test-blast-center-rifle-simul"),
                "8/8/8/4k3/4K3/8/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(rifleBlast, false));
        assert(pos.blast_see(rifleBlast) >= VALUE_MATE_IN_MAX_PLY);
        pos.do_move(rifleBlast, next);
        assert(pos.piece_on(SQ_E4) == make_piece(WHITE, COMMONER));
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        // captureMorph turns the capturing rook into a queen before the blast,
        // so blast_see() must skip the pre-move count estimate instead of
        // predicting a simultaneous-extinction draw.
        const Move morphBlast = make<NORMAL>(SQ_F1, SQ_F4);
        pos.set(variants.get("test-blast-capture-morph-simul"),
                "8/8/8/8/4Qq2/8/8/5R2 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(morphBlast, false));
        assert(pos.blast_see(morphBlast) != VALUE_DRAW);
        pos.do_move(morphBlast, next);
        assert(pos.fen() == "8/8/8/8/5Q2/8/8/8 b - - 0 1");
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        // Standard pawn promotion to queen survives a blastCenter=false blast,
        // so blast_see() must skip the pre-move count estimate rather than
        // predicting a simultaneous-extinction draw.
        const Move promoBlast = make<PROMOTION>(SQ_E7, SQ_F8, QUEEN);
        pos.set(variants.get("test-blast-pawn-promo-simul"),
                "4Qq2/4P3/8/8/8/8/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(promoBlast, false));
        assert(pos.blast_see(promoBlast) != VALUE_DRAW);
        pos.do_move(promoBlast, next);
        assert(pos.fen() == "5Q2/8/8/8/8/8/8/8 b - - 0 1");
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));

        // Self-destruct removes the mover unconditionally even with
        // blastCenter=false, so blast_see() must count it in simultaneous loss.
        const Move sdBlast = make<SPECIAL>(SQ_E4, SQ_E4, QUEEN);
        pos.set(variants.get("test-blast-selfdestruct-simul"),
                "8/8/8/4q3/4Q3/8/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(sdBlast, false));
        assert(pos.blast_see(sdBlast) == VALUE_DRAW);
        pos.do_move(sdBlast, next);
        assert(pos.is_immediate_game_end(res) && res == VALUE_DRAW);

        // Custodial capture removes an adjacent pawn immune to non-center blast,
        // so blast_see() must skip the pre-move count estimate rather than
        // scoring a one-sided loss.
        const Move surroundBlast = make<NORMAL>(SQ_C3, SQ_D4);
        pos.set(variants.get("test-blast-surround-simul"),
                "8/8/8/8/1Rpr4/2P5/8/8 w - - 0 1", false, &root, nullptr);
        assert(pos.see_pruning_unreliable(surroundBlast, false));
        assert(pos.blast_see(surroundBlast) > -VALUE_MATE_IN_MAX_PLY);
        pos.do_move(surroundBlast, next);
        assert(pos.is_immediate_game_end(res) && res == VALUE_DRAW);
    }

    // Any post-move effect that removes the only en passant attacker (here a
    // custodial capture on c5) must clear the EP right and its Zobrist term.
    {
        Position pos, reload;
        StateInfo root{}, next{}, reloadState{};
        pos.set(variants.get("test-surround-ep"),
                "4k3/1p6/8/2Pr4/8/8/8/4K3 b - - 0 1", false, &root, nullptr);
        const Move m = make<NORMAL>(SQ_B7, SQ_B5);
        assert(pos.legal(m));
        pos.do_move(m, next);
        assert(pos.ep_squares() == Bitboard(0));
        assert(pos.piece_on(SQ_C5) == NO_PIECE);
        const std::string fenAfter = pos.fen();
        reload.set(variants.get("test-surround-ep"), fenAfter, false, &reloadState, nullptr);
        assert(pos.key() == reload.key());
    }

    auto parse_uci = [](const Position& p, const char* uci) {
        std::string str(uci);
        return UCI::to_move(p, str);
    };

    // Counting-rule bookkeeping must stay symmetric when a collapse crushes
    // the mover's own last pawn or non-king piece (leaving the mover bare).
    {
        auto check_counting_case = [&](const char* varName, const std::string& fen,
                                       const char* uci1, const char* uci2,
                                       int expectedLimit, int expectedPly) {
            Position pos, reload;
            StateInfo root{}, s1{}, s2{}, rState{};
            pos.set(variants.get(varName), fen, false, &root, nullptr);
            const Move m1 = parse_uci(pos, uci1);
            assert(m1 != MOVE_NONE && pos.legal(m1));
            pos.do_move(m1, s1);
            const std::string fen1 = pos.fen();
            const Key key1 = pos.key();
            const int lim1 = pos.state()->countingLimit;
            const int ply1 = pos.state()->countingPly;

            const Move m2 = parse_uci(pos, uci2);
            assert(m2 != MOVE_NONE && pos.legal(m2));
            pos.do_move(m2, s2);
            assert(pos.state()->countingLimit == expectedLimit);
            assert(pos.state()->countingPly == expectedPly);
            const std::string fen2 = pos.fen();
            reload.set(variants.get(varName), fen2, false, &rState, nullptr);
            assert(reload.fen() == fen2);
            assert(reload.state()->countingLimit == expectedLimit);
            assert(reload.state()->countingPly == expectedPly);

            pos.undo_move(m2);
            assert(pos.fen() == fen1);
            assert(pos.key() == key1);
            assert(pos.state()->countingLimit == lim1);
            assert(pos.state()->countingPly == ply1);
        };

        // Makruk: Black's own pawn crushed leaves Black bare vs White K+R (32, ply 5).
        check_counting_case("test-crush-makruk", "8/p3k3/8/8/3RK3/8/8/8 w - - 0 1", "d4d5", "e7e6", 32, 5);
        // Makruk: Black's own rook crushed during active 128 board honor switches to 32, ply 5.
        check_counting_case("test-crush-makruk", "8/r3k3/8/8/3RK3/8/8/8 w - - 0 1", "d4d5", "e7f7", 32, 5);
        // Cambodian: Black's own pawn crushed during active 126 board honor switches to 30, ply 5.
        check_counting_case("test-crush-cambodian", "8/p3k3/8/8/3RK3/8/8/8 w - - 0 1", "d4d5", "e7e6", 30, 5);
        // ASEAN: Black's own pawn crushed starts counting at limit 32, ply 0.
        check_counting_case("test-crush-asean", "8/p3k3/8/8/3RK3/8/8/8 w - - 0 1", "d4d5", "e7e6", 32, 0);
    }

    // Push (rim crush + shove eject), pull, swap, gating, and holeRule round-trip
    // cleanly through do_move/undo_move and FEN reload on collapse plies.
    {
        auto check_crush_roundtrip = [&](const char* varName, const std::string& fen,
                                         const char* uci1, const char* uci2) {
            Position pos, reload;
            StateInfo root{}, s1{}, s2{}, rState{};
            pos.set(variants.get(varName), fen, false, &root, nullptr);
            const Move m1 = parse_uci(pos, uci1);
            assert(m1 != MOVE_NONE && pos.legal(m1));
            pos.do_move(m1, s1);
            const std::string fen1 = pos.fen();
            const Key key1 = pos.key();
            const Bitboard walls1 = pos.wall_squares();
            const Bitboard holes1 = pos.hole_squares();
            const Bitboard dead1 = pos.dead_squares();
            const Bitboard gatesW1 = pos.state()->gatesBB[WHITE];
            const Bitboard gatesB1 = pos.state()->gatesBB[BLACK];
            const Key psKey1 = pos.state()->pieceStateKey;
            const Bitboard deferred1 = pos.state()->promotionDeferred;
            const Bitboard orient0_1 = pos.state()->orientationBB[0];
            const Bitboard orient1_1 = pos.state()->orientationBB[1];

            const Move m2 = parse_uci(pos, uci2);
            assert(m2 != MOVE_NONE && pos.legal(m2));
            pos.do_move(m2, s2);
            const std::string fen2 = pos.fen();
            const Key key2 = pos.key();
            reload.set(variants.get(varName), fen2, false, &rState, nullptr);
            assert(reload.fen() == fen2);
            assert(reload.key() == key2);
            assert(reload.wall_squares() == pos.wall_squares());
            assert(reload.hole_squares() == pos.hole_squares());
            assert(reload.dead_squares() == pos.dead_squares());
            assert(reload.state()->promotionDeferred == pos.state()->promotionDeferred);
            assert(reload.state()->orientationBB[0] == pos.state()->orientationBB[0]);
            assert(reload.state()->orientationBB[1] == pos.state()->orientationBB[1]);

            pos.undo_move(m2);
            assert(pos.fen() == fen1);
            assert(pos.key() == key1);
            assert(pos.wall_squares() == walls1);
            assert(pos.hole_squares() == holes1);
            assert(pos.dead_squares() == dead1);
            assert(pos.state()->gatesBB[WHITE] == gatesW1);
            assert(pos.state()->gatesBB[BLACK] == gatesB1);
            assert(pos.state()->pieceStateKey == psKey1);
            assert(pos.state()->promotionDeferred == deferred1);
            assert(pos.state()->orientationBB[0] == orient0_1);
            assert(pos.state()->orientationBB[1] == orient1_1);
        };

        check_crush_roundtrip("test-crush-push", "8/8/4k3/8/2Pr4/8/4K3/8 w - - 0 1", "e2e3", "d4b4");
        check_crush_roundtrip("test-crush-push", "8/8/4k3/8/1Pr5/8/4K3/8 w - - 0 1", "e2e3", "c4a4");
        check_crush_roundtrip("test-crush-pull", "8/8/4k3/8/2rP4/8/4K3/8 w - - 0 1", "e2e3", "c4b4");
        check_crush_roundtrip("test-crush-swap", "8/8/4k3/8/2rP4/8/4K3/8 w - - 0 1", "e2e3", "c4d4s");
        check_crush_roundtrip("test-crush-gate",
                              "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe] w KQBCDFGkqbcdfg - 0 1",
                              "b1c3h", "b8c6e");
        check_crush_roundtrip("test-crush-hole", "8/8/4k3/8/4K3/8/r7/8 w - - 0 1", "e4d4", "a2b2");
        check_crush_roundtrip("test-crush-hole", "8/8/4k3/8/4K3/7^/r6_/8 w - - 0 1", "e4d4", "a2b2");
        check_crush_roundtrip("test-crush-orient", "r7/8/4k3/8/4K3/8/8/8 w - - 0 1", "e4d4", "e6d6");
        check_crush_roundtrip("test-crush-decline", "8/4k3/P7/8/4K3/8/8/8 w - - 0 1", "a6a7", "e7d7");
    }

    // Verify extinctionSimulValue interacts cleanly with extinctionClaim and capturesToHand.
    {
        Position pos;
        StateInfo root{}, s1{}, s2{};
        Value res = VALUE_NONE;

        pos.set(variants.get("test-ext-simul-claim"), "4k3/8/8/8/8/8/8/4K3 w - - 0 1", false, &root, nullptr);
        pos.do_move(parse_uci(pos, "e1d1"), s1);
        pos.do_move(parse_uci(pos, "e8d8"), s2);
        // White (stm) cannot claim with zero Black commoners remaining; Black is extinct -> White wins.
        assert(pos.is_immediate_game_end(res) && res == mate_in(0));

        pos.set(variants.get("test-ext-simul-hand"), "8/8/8/8/3kK3/4p3/8/8[] w - - 0 1", false, &root, nullptr);
        pos.do_move(parse_uci(pos, "e4e3"), s1);
        // Captured Black commoner converts to White's hand [KKP]; only Black is extinct -> White wins.
        assert(pos.fen() == "8/8/8/8/8/8/8/8[KKP] b - - 0 1");
        assert(pos.is_immediate_game_end(res) && res == mated_in(0));
    }

    // Undoing a clone or morphed rifle shot whose origin was removed by a
    // collapse must restore exact piece types, counts, bitboards, and sibling
    // move generation (st->wasCloneMove / st->wasRifleShot).
    {
        Position pos;
        StateInfo root{}, s1{}, s2{};
        Value res = VALUE_NONE;

        pos.set(variants.get("test-crush-clone"), "r7/8/8/8/4K3/8/8/8 b - - 0 1", false, &root, nullptr);
        const Bitboard wOcc0 = pos.pieces(WHITE);
        const Bitboard bOcc0 = pos.pieces(BLACK);
        const Bitboard rOcc0 = pos.pieces(ROOK);
        const Bitboard allOcc0 = pos.pieces();
        const Move mClone1 = parse_uci(pos, "a8a1c");
        const Move mClone2 = parse_uci(pos, "a8a2c");
        assert(mClone1 != MOVE_NONE && pos.legal(mClone1));
        assert(mClone2 != MOVE_NONE && pos.legal(mClone2));
        pos.do_move(mClone1, s1);
        assert(pos.pos_is_ok());
        assert(pos.is_immediate_game_end(res) && res == mate_in(0));
        pos.undo_move(mClone1);
        assert(pos.pos_is_ok());
        assert(pos.piece_on(SQ_A8) == B_ROOK && pos.piece_on(SQ_A1) == NO_PIECE);
        assert(pos.count<ROOK>(BLACK) == 1 && pos.count<ALL_PIECES>(BLACK) == 1);
        assert(pos.pieces(WHITE) == wOcc0 && pos.pieces(BLACK) == bOcc0);
        assert(pos.pieces(ROOK) == rOcc0 && pos.pieces() == allOcc0);
        // Next sibling must also see Black extinct with zero White replies.
        pos.do_move(mClone2, s2);
        assert(pos.pos_is_ok());
        assert(pos.count<ROOK>(BLACK) == 0);
        assert(pos.is_immediate_game_end(res) && res == mate_in(0));
        assert(MoveList<LEGAL>(pos).size() == 0);
        pos.undo_move(mClone2);
        assert(pos.pos_is_ok());

        auto check_rifle_morph_undo = [&](const char* varName, const std::string& fen, Piece expectedShooter) {
            const Variant* v = variants.get(varName);
            assert(v != nullptr);
            UCI::init_variant(v);
            Position p, direct;
            StateInfo r0{}, st1{}, st2{}, d0{}, ds1{};
            p.set(v, fen, false, &r0, nullptr);
            direct.set(v, fen, false, &d0, nullptr);
            const PieceType shooterPt = type_of(expectedShooter);
            const Bitboard w0 = p.pieces(WHITE);
            const Bitboard b0 = p.pieces(BLACK);
            const Bitboard s0 = p.pieces(shooterPt);
            const Bitboard n0 = p.pieces(KNIGHT);
            const Bitboard a0 = p.pieces();
            const Move shot = parse_uci(p, "a4a2");
            const Move sib = parse_uci(p, "a4b4");
            assert(shot != MOVE_NONE && p.legal(shot));
            assert(sib != MOVE_NONE && p.legal(sib));

            p.do_move(shot, st1);
            assert(p.pos_is_ok());
            assert(p.piece_on(SQ_A4) == NO_PIECE && p.piece_on(SQ_A2) == NO_PIECE);
            p.undo_move(shot);
            assert(p.pos_is_ok());
            assert(p.piece_on(SQ_A4) == expectedShooter && p.piece_on(SQ_A2) == W_KNIGHT);
            assert(p.count(BLACK, shooterPt) == 1 && p.count<KNIGHT>(BLACK) == 0);
            assert(p.pieces(WHITE) == w0 && p.pieces(BLACK) == b0);
            assert(p.pieces(shooterPt) == s0 && p.pieces(KNIGHT) == n0 && p.pieces() == a0);

            p.do_move(sib, st2);
            direct.do_move(sib, ds1);
            assert(p.pos_is_ok());
            assert(p.fen() == direct.fen() && p.key() == direct.key());
            assert(MoveList<LEGAL>(p).size() == MoveList<LEGAL>(direct).size());
            p.undo_move(sib);
            assert(p.pos_is_ok());
        };

        check_rifle_morph_undo("test-crush-rifle-morph", "8/8/5k2/8/r7/4K3/N7/8 b - - 0 1", B_ROOK);
        check_rifle_morph_undo("test-crush-piece-rifle-morph", "8/8/5k2/8/a7/4K3/N7/8 b - - 0 1", make_piece(BLACK, CUSTOM_PIECES));
    }
}

int main() {
    init_test_engine();
    load_variants();
    test_blast_center_pawn_promotion_updates_pawn_key();
    test_blast_see_values_enemy_royal_removal_as_win();
    test_null_move_clears_undo_payload();
    test_null_move_advances_multimove_ply();
    test_null_move_preserves_extinction_history();
    test_spell_chess_null_move_decays();
    test_stack_piece_transforms_and_undo();
    test_castling_preserves_piece_state();
    test_castling_geometry_mutation_undo();
    test_cached_check_detection();
    test_gating_special_collision();
    test_two_leg_tt_move_roundtrip();
    test_must_drop_evasion_to_two_leg_check();
    test_two_step_state_transitions();
    test_two_step_promotions();
    test_two_step_promotion_ignores_morph();
    test_two_step_double_capture_rejects_ambiguous_effects();
    test_two_step_piece_specific_promotion_zone();
    test_two_step_via_capture_restrictions();
    test_quiet_two_leg_promotion_is_tactical();
    test_igui_clears_not_moved();
    test_narrow_board_direction_alias();
    test_blast_via_capture();
    test_hook_state_transitions();
    test_hook_capture_limits();
    test_single_hook_capture_transfer();
    test_hook_promotions();
    test_hook_transit_does_not_promote();
    test_capture_ordering_squares_and_recapture();
    test_two_step_vs_jump();
    test_two_leg_special_subtype_isolation();
    test_hook_royal_attacks();
    test_blast_capture_evasion_to_two_leg_check();
    test_via_only_capture_effects();
    test_crush_state_and_undo();
    test_crush_limit_boundary();
    test_crush_review_regressions();
    return 0;
}
EOF

fsx_harness_collect_objects
fsx_harness_build "${HARNESS_CPP}" "${HARNESS_BIN}" \
  "stateinfo-regressions" "${HARNESS_BIN}.sig"

echo "StateInfo regression test started"
"${HARNESS_BIN}"
echo "StateInfo regression test passed"
