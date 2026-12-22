#include <algorithm>
#include <cstdint>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "apiutil.h"
#include "partner.h"
#include "test-support.hpp"
#include "uci.h"

using namespace Stockfish;

namespace Stockfish::Zobrist {
extern Key psq[PIECE_NB][SQUARE_NB];
extern Key noPawns;
}

namespace {

using Test = std::function<void()>;

[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error(message);
}

void check(bool condition, const std::string& message) {
    if (!condition)
        fail(message);
}

void set_position(Position& pos, StateListPtr& states, const char* variant, const char* fen) {
    const Variant* v = variants.get(variant);
    check(v != nullptr, std::string("required variant is missing: ") + variant);
    UCI::init_variant(v);
    states = StateListPtr(new std::deque<StateInfo>(1));
    pos.set(v, fen, false, &states->back(), nullptr);
}

Move parse_move(const Position& pos, const char* notation) {
    std::string text(notation);
    Move move = UCI::to_move(pos, text);
    check(move != MOVE_NONE, std::string("failed to parse move: ") + notation);
    return move;
}

void check_simulation_matches_move(Position& pos, StateListPtr& states, Move move,
                                   const std::string& context) {
    SimulatedMoveInfo simulated = pos.simulated_move_info(move);
    std::vector<std::pair<Square, Piece>> expectedPieces;
    {
        Position::SimulatedMoveInfoGuard guard(pos);
        guard.set(simulated);
        Bitboard occupied = simulated.occupiedAfterEffects;
        while (occupied)
        {
            Square sq = pop_lsb(occupied);
            expectedPieces.emplace_back(sq, pos.piece_at(sq, simulated.occupiedAfterEffects));
        }
    }

    const Key beforeKey = pos.key();
    const std::string beforeFen = pos.fen();
    states->emplace_back();
    pos.do_move(move, states->back());
    check(pos.pieces() == simulated.occupiedAfterEffects,
          context + " occupancy disagreed with move application");
    for (const auto& [sq, piece] : expectedPieces)
        check(pos.piece_on(sq) == piece,
              context + " piece identity disagreed with move application");
    pos.undo_move(move);
    states->pop_back();
    check(pos.key() == beforeKey && pos.fen() == beforeFen,
          context + " did not restore state after parity check");
}

Value public_game_result(Position& pos) {
    Value result = VALUE_NONE;
    if (pos.is_immediate_game_end(result))
        return result;
    const bool noRoyalDraw = pos.count<KING>() == 0 && pos.king_type() == NO_PIECE_TYPE
                          && !pos.pseudo_royal_types() && !pos.anti_royal_types();
    if (!noRoyalDraw && has_insufficient_material(WHITE, pos) && has_insufficient_material(BLACK, pos))
        return VALUE_DRAW;
    if (pos.is_optional_game_end(result))
        return result;
    if (MoveList<LEGAL>(pos).size() == 0)
        return pos.evasion_checkers() ? pos.checkmate_value() : pos.stalemate_value();
    return VALUE_NONE;
}

void promotion() {
    Position pos;
    StateListPtr states;
    set_position(pos, states, "chess",
                 "rnbqkbnr/1ppppppp/8/8/8/8/pPPPPPPP/RNBQKBNR w KQkq - 0 1");
    check(pos.promotion_square(WHITE, SQ_A2) == SQ_NONE,
          "promotion_square accepted a mismatched-color pawn");

    set_position(pos, states, "chess",
                 "rnbqkbnr/P1pppppp/8/8/8/8/1PPPPPPP/RNBQKBNR w KQkq - 0 1");
    check(pos.promotion_square(WHITE, SQ_A7) == SQ_A8,
          "promotion_square failed to find the promotion square");
}

void movement() {
    Position pos;
    StateListPtr states;
    set_position(pos, states, "chess",
                 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    check(!pos.clone_targets_from(WHITE, SQ_A3),
          "clone_targets_from returned targets for an empty square");

    set_position(pos, states, "composable-king-pass",
                 variants.get("composable-king-pass")->startFen.c_str());
    Move kingPass = make<SPECIAL>(SQ_A1, SQ_A1);
    check(MoveList<QUIETS>(pos).contains(kingPass)
          && MoveList<NON_EVASIONS>(pos).contains(kingPass)
          && MoveList<LEGAL>(pos).contains(kingPass),
          "king pass was omitted from the quiet move partitions");
    check(!MoveList<CAPTURES>(pos).contains(kingPass)
          && !MoveList<QUIET_CHECKS>(pos).contains(kingPass),
          "king pass was emitted as a capture or quiet check");

    set_position(pos, states, "composable-king-pass-freeze",
                 variants.get("composable-king-pass-freeze")->startFen.c_str());
    check(pos.freeze_squares() & square_bb(SQ_A1),
          "king-pass freeze fixture did not freeze the king");
    check(MoveList<QUIETS>(pos).contains(kingPass)
          && MoveList<LEGAL>(pos).contains(kingPass),
          "a frozen king lost its legal pass");

    set_position(pos, states, "composable-selfdestruct-check",
                 variants.get("composable-selfdestruct-check")->startFen.c_str());
    Move selfDestruct = make<SPECIAL>(SQ_B1, SQ_B1, PAWN);
    check(MoveList<QUIETS>(pos).contains(selfDestruct)
          && !MoveList<CAPTURES>(pos).contains(selfDestruct),
          "self-destruct move was not confined to the quiet partition");
    check(MoveList<QUIET_CHECKS>(pos).contains(selfDestruct) == pos.gives_check(selfDestruct),
          "self-destruct QUIET_CHECKS generation disagreed with gives_check");

    set_position(pos, states, "automove-forced-illegal",
                 variants.get("automove-forced-illegal")->startFen.c_str());
    Move forced = pos.forced_auto_move();
    check(forced != MOVE_NONE && !pos.legal(forced),
          "pseudo-royal safety did not reject the forced step exposing its ray: "
              + pos.fen() + " move=" + UCI::move(pos, forced)
              + " phase=" + std::to_string(pos.state()->autoMoveCount[WHITE]));
    Move forcedPass = make<SPECIAL>(SQ_E1, SQ_E1);
    check(pos.pass(WHITE), "illegal forced step did not permit the scheduled pass");
    check(pos.pseudo_legal(forcedPass), "scheduled pass was not pseudo-legal");
    MoveList<LEGAL> legalMoves(pos);
    std::string autoLegalMoves;
    for (const ExtMove& move : legalMoves)
        autoLegalMoves += (autoLegalMoves.empty() ? "" : ",") + UCI::move(pos, move);
    check(legalMoves.size() == 1 && is_pass(legalMoves.begin()->move),
          "legal generation did not replace an illegal forced step with a pass: " + autoLegalMoves);

    set_position(pos, states, "automove-frozen-mustcapture",
                 variants.get("automove-frozen-mustcapture")->startFen.c_str());
    check(pos.forced_auto_move() == MOVE_NONE
          && bool(pos.freeze_squares(WHITE) & square_bb(SQ_E2)),
          "frozen automatic mover did not resolve to a scheduled pass");
    check(pos.must_capture()
          && (pos.attacks_from(WHITE, ROOK, SQ_A1) & square_bb(SQ_A2)),
          "frozen auto-move fixture does not have a competing rook capture");
    MoveList<LEGAL> frozenPassMoves(pos);
    check(frozenPassMoves.size() == 1 && is_pass(frozenPassMoves.begin()->move),
          "mustCapture rejected a frozen scheduled pass or allowed an ordinary move");

    set_position(pos, states, "automove-quiet-capture",
                 "8/8/5k2/4p3/3S4/8/8/4K3 w - - 0 2");
    forced = pos.forced_auto_move();
    check(forced != MOVE_NONE && pos.capture(forced) && pos.gives_check(forced),
          "quiet-check automatic-movement fixture is not a checking capture");
    check(MoveList<CAPTURES>(pos).contains(forced),
          "forced automatic capture was omitted from capture generation");
    check(!MoveList<QUIETS>(pos).contains(forced),
          "forced automatic capture was included in quiet generation");
    for (const ExtMove& move : MoveList<QUIET_CHECKS>(pos))
        check(move.move != forced, "quiet-check generation included a forced capture");

    // Swap/pull have a dedicated legality branch. Its probe checked the
    // physical king but skipped the pseudo-royal safety check applied to
    // every other move, so a swap that exposed a pseudo-royal was accepted.
    Position swapPos;
    StateListPtr swapStates;
    set_position(swapPos, swapStates, "swap-pseudo-royal",
                 "1r5k/8/8/8/8/8/8/Bb5K w - - 0 1");
    Move swapMove = make<SWAP>(SQ_A1, SQ_B1);
    check(swapPos.pseudo_legal(swapMove),
          "swap-pseudo-royal fixture no longer offers the bishop swap");
    check(!swapPos.legal(swapMove),
          "swap early return ignored a checked pseudo-royal");
    bool generatedSwap = false;
    for (const auto& candidate : MoveList<LEGAL>(swapPos))
        generatedSwap |= candidate.move == swapMove;
    check(!generatedSwap, "checked pseudo-royal swap was generated as legal");

    // A mandatory-pass ply likewise has to reject a swap; the early return
    // previously skipped the multimove rule that other moves obey.
    Position multiPos;
    StateListPtr multiStates;
    set_position(multiPos, multiStates, "swap-multimove",
                 "1r5k/8/8/8/8/8/8/Bb5K w - - 0 2");
    check(multiPos.multimove_pass(multiPos.game_ply()),
          "swap-multimove fixture is not on a mandatory-pass ply");
    check(multiPos.pseudo_legal(swapMove),
          "swap-multimove fixture no longer offers the bishop swap");
    check(!multiPos.legal(swapMove),
          "swap early return ignored the multimove pass rule");
}

void composable_rules() {
    check(FEN::check_check_count("1+2") == FEN::OK
          && FEN::check_check_count("1x2") == FEN::NOK,
          "check-count validation did not enforce its '+' separator");
    check(FEN::check_lichess_check_count("+1+2") == FEN::OK
          && FEN::check_lichess_check_count("x1+2") == FEN::NOK
          && FEN::check_lichess_check_count("+1x2") == FEN::NOK,
          "Lichess check-count validation did not enforce both '+' separators");

    check(variants.get("chess")->endgameEval == EG_EVAL_CHESS,
          "standard chess lost its chess endgame evaluation");
    for (const char* name : {"losalamos", "checkless", "immobilizer", "spell-chess",
                             "witch-hunting", "ko-oshi", "linesofaction"})
    {
        const Variant* v = variants.get(name);
        check(v != nullptr, std::string("required endgame-rule variant is missing: ") + name);
        check(v->endgameEval == NO_EG_EVAL,
              std::string("chess endgame evaluation remained enabled for variant: ") + name);
    }

    // A " is a valid piece ID suffix, not a quote delimiter; it must not
    // disable stripping of a following whitespace-prefixed # comment.
    for (const char* name : {"castle", "capture-anything", "cheshire"})
    {
        const Variant* v = variants.get(name);
        check(v != nullptr, std::string("required endgame-rule variant is missing: ") + name);
        check(v->endgameEval == NO_EG_EVAL,
              std::string("chess endgame evaluation remained enabled for variant: ") + name);
    }

    const Variant* quoteVariant = variants.get("quote-comment");
    check(quoteVariant != nullptr && quoteVariant->pieceToCharTable == "PNBRQKpnbrqkA\"",
          "piece-ID quote suffix disabled inline comment stripping");

    Position pos;
    StateListPtr states;

    set_position(pos, states, "partner-time-test", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    PartnerHandler partner;
    std::istringstream partnerTime("time 214748365");
    partner.parse_ptell(partnerTime, pos);
    check(partner.time.load() == 2147483650LL,
          "partner time parsing overflowed a signed int before scaling");
    std::istringstream partnerOverflow("otim 9223372036854775807");
    partner.parse_ptell(partnerOverflow, pos);
    check(partner.opptime.load() == 0,
          "partner opponent-time parsing did not reject an overflowing scaled value");

    set_position(pos, states, "no-check-two-step-capture",
                 "8/8/8/8/8/1K6/1a6/k7 b - - 0 1");
    Move twoStepKingCapture = make_two_step(SQ_B2, SQ_B3, SQ_B2);
    check(!pos.pseudo_legal(twoStepKingCapture),
          "pseudo-legal accepted a two-step move that captures a king on its bend in a no-check variant");

    set_position(pos, states, "two-leg-death-capture",
                 "7k/8/8/3p4/3p4/3L4/8/K7 w - - 0 1");
    Move deathLionCapture = make_two_step(SQ_D3, SQ_D4, SQ_D5);
    check(pos.pseudo_legal(deathLionCapture) && pos.capture(deathLionCapture),
          "two-leg death-on-capture fixture did not offer the double capture");
    check_simulation_matches_move(pos, states, deathLionCapture,
                                  "two-leg death-on-capture state");

    set_position(pos, states, "two-leg-death-promotion",
                 "4r2k/4p3/4P3/8/8/8/8/K7 w - - 0 1");
    Move deathPawnPromotion = make_two_step(SQ_E6, SQ_E7, SQ_E8, true);
    check(pos.pseudo_legal(deathPawnPromotion) && pos.capture(deathPawnPromotion),
          "two-leg death-on-capture promotion fixture did not offer the double capture");
    check_simulation_matches_move(pos, states, deathPawnPromotion,
                                  "two-leg death-on-capture promotion state");

    set_position(pos, states, "rifle-petrify-audit",
                 "4k3/8/8/8/8/4p3/4R3/4K3 w - - 0 1");
    Move riflePetrify = parse_move(pos, "e2e3");
    check(pos.rifle_capture(riflePetrify),
          "rifle-petrify fixture did not produce a rifle capture");
    SimulatedMoveInfo riflePetrifyInfo = pos.simulated_move_info(riflePetrify);
    const Key riflePetrifyKey = pos.key();
    const std::string riflePetrifyFen = pos.fen();
    states->emplace_back();
    pos.do_move(riflePetrify, states->back());
    check(pos.piece_on(SQ_E2) == NO_PIECE
          && bool(pos.wall_squares() & square_bb(SQ_E2)),
          "rifle capture did not petrify the shooter square");
    check((pos.pieces() & ~pos.wall_squares()) == riflePetrifyInfo.occupiedAfterEffects,
          "rifle capture plus petrification simulation disagreed on piece occupancy");
    pos.undo_move(riflePetrify);
    states->pop_back();
    check(pos.key() == riflePetrifyKey && pos.fen() == riflePetrifyFen,
          "rifle capture plus petrification did not restore state after undo");

    set_position(pos, states, "prison-promoted-exchange",
                 "4k3/8/8/8/8/8/8/4K3[#rP] w - - 0 1");
    Move promotedExchange = make_exchange(SQ_A2, ROOK, PAWN, QUEEN);
    check(pos.pseudo_legal(promotedExchange) && pos.legal(promotedExchange),
          "promoted hostage exchange drop was not legal");
    const Key prisonKey = pos.key();
    const Key prisonReserveKey = pos.state()->reserveKey;
    const std::string prisonFen = pos.fen();
    check(pos.count_in_prison(WHITE, ROOK) == 1
          && pos.count_in_prison(BLACK, PAWN) == 1,
          "promoted hostage exchange fixture has incorrect prison buckets");
    states->emplace_back();
    pos.do_move(promotedExchange, states->back());
    check(pos.count_in_prison(WHITE, ROOK) == 0
          && pos.count_in_prison(BLACK, PAWN) == 0
          && pos.count_in_prison(BLACK, QUEEN) == 0
          && pos.count_in_hand(BLACK, ROOK) == 1,
          "promoted hostage exchange consumed the wrong prison bucket");
    check(pos.pos_is_ok(), "promoted hostage exchange left inconsistent keys or state");
    pos.undo_move(promotedExchange);
    states->pop_back();
    check(pos.key() == prisonKey && pos.state()->reserveKey == prisonReserveKey && pos.fen() == prisonFen
          && pos.count_in_prison(WHITE, ROOK) == 1
          && pos.count_in_prison(BLACK, PAWN) == 1,
          "promoted hostage exchange did not restore prison buckets and keys on undo");

    const Protocol prevProtocol = CurrentProtocol;
    CurrentProtocol = XBOARD;
    set_position(pos, states, "wall-color-split", "8/8/8/8/8/8/8/8 b - - 0 1");
    Move predictedWall = MOVE_NONE;
    for (const Move move : MoveList<LEGAL>(pos))
        if (is_gating(move) && from_sq(move) == to_sq(move))
        {
            predictedWall = move;
            break;
        }
    check(predictedWall != MOVE_NONE, "asymmetric wall variant has no ponderable wall move");
    const std::string predictedWallText = UCI::move(pos, predictedWall);
    states->emplace_back();
    pos.do_move(predictedWall, states->back());
    const std::string postWallText = UCI::move(pos, predictedWall);
    pos.undo_move(predictedWall);
    states->pop_back();
    CurrentProtocol = prevProtocol;
    check(predictedWallText != postWallText,
          "asymmetric wall ponder notation probe no longer distinguishes pre- and post-move positions");

    const Variant* inheritedLaser = variants.get("laser-emitter-child");
    check(inheritedLaser != nullptr, "laser emitter inheritance variant is missing");
    check(inheritedLaser->staticEmitters[WHITE] == std::vector<Square>{SQ_A1}
          && inheritedLaser->staticEmitterDirs[WHITE] == std::vector<Direction>{NORTH},
          "child laser variant did not preserve its parent's static emitter");
    check(inheritedLaser->staticEmitters[BLACK] == std::vector<Square>{SQ_H8}
          && inheritedLaser->staticEmitterDirs[BLACK] == std::vector<Direction>{SOUTH},
          "child laser variant did not append its static emitter");

    const Variant* inheritedPieceLaser = variants.get("laser-piece-emitter-child");
    const Variant* parentPieceLaser = variants.get("laser-piece-emitter-parent");
    check(inheritedPieceLaser != nullptr && parentPieceLaser != nullptr,
          "laser piece-emitter inheritance variants are missing");
    check(inheritedPieceLaser->emitterPieceType != parentPieceLaser->emitterPieceType
          && inheritedPieceLaser->pieceToSymbol[make_piece(WHITE, inheritedPieceLaser->emitterPieceType)] == "Y",
          "child laser variant did not replace its parent's piece emitter");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/4e3/4M3/8/7r/8 w - - 0 1");
    check(pos.freeze_squares() & square_bb(SQ_E4), "adjacent freezer mask missed the mover");
    check(pos.see_pruning_unreliable(),
          "SEE pruning remained enabled with static freezing");
    Move frozen = make_move(SQ_E4, SQ_E3);
    check(!pos.legal(frozen), "adjacent freezer did not freeze the mover");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/3e4/4M3/8/7r/8 w - - 0 1");
    check(!pos.legal(make_move(SQ_E4, SQ_E3)),
          "diagonal freezer did not freeze the mover");

    set_position(pos, states, "composable-freeze-orth-only",
                 "8/8/8/3e4/4M3/8/7r/8 w - - 0 1");
    check(pos.legal(make_move(SQ_E4, SQ_E3)),
          "orthogonal-only freezer unexpectedly froze diagonally");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/8/4e3/4M3/7r/8 w - - 0 1");
    check(pos.see_pruning_unreliable(),
          "SEE pruning remained enabled with trap effects");

    set_position(pos, states, "composable-freeze-immune",
                 "8/8/8/4e3/4M3/8/7r/8 w - - 0 1");
    check(pos.legal(make_move(SQ_E4, SQ_E3)),
          "freeze-immune piece was frozen");

    set_position(pos, states, "composable-pass-freeze",
                 "8/8/8/8/8/8/8/Ff6 w - - 0 1");
    Move frozenAnchorPass = make<SPECIAL>(SQ_A1, SQ_A1);
    check(pos.legal(frozenAnchorPass),
          "a frozen pass anchor incorrectly made passing illegal");
    check(MoveList<LEGAL>(pos).contains(frozenAnchorPass),
          "a frozen pass anchor was not generated");

    set_position(pos, states, "composable-freeze-wall",
                 "8/8/8/8/8/8/f7/F7 w - - 0 1");
    Move frozenAnchorWall = make_gating<SPECIAL>(SQ_A1, SQ_A1, NO_PIECE_TYPE, SQ_H8);
    check(pos.freeze_squares() & square_bb(SQ_A1),
          "pure wall test did not freeze the generated anchor");
    check(pos.pseudo_legal(frozenAnchorWall),
          "a frozen anchor incorrectly made a pure wall move pseudo-illegal");
    check(pos.legal(frozenAnchorWall),
          "a frozen anchor incorrectly made a pure wall move illegal");
    check(MoveList<LEGAL>(pos).contains(frozenAnchorWall),
          "a pure wall move with a frozen generated anchor was not generated");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/4m3/4M3/8/7r/8 w - - 0 1");
    Move nonFreezingPiece = parse_move(pos, "e4e3");
    check(pos.legal(nonFreezingPiece), "a non-freezer incorrectly froze the mover");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/4e3/4E3/8/7r/8 w - - 0 1");
    Move mutualFreeze = make_move(SQ_E4, SQ_E3);
    check(!pos.legal(mutualFreeze), "adjacent freezers did not freeze each other");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/8/8/8/2R4r/8 w - - 0 1");
    Move unprotectedTrap = parse_move(pos, "c2c3");
    SimulatedMoveInfo simulated = pos.simulated_move_info(unprotectedTrap);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_C3)),
          "unprotected trap occupant survived move simulation");
    const Key beforeTrap = pos.key();
    const std::string beforeTrapFen = pos.fen();
    states->emplace_back();
    pos.do_move(unprotectedTrap, states->back());
    check(pos.piece_on(SQ_C3) == NO_PIECE,
          "unprotected trap occupant survived move application");
    pos.undo_move(unprotectedTrap);
    states->pop_back();
    check(pos.key() == beforeTrap && pos.fen() == beforeTrapFen,
          "trap removal did not restore state exactly on undo");

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/8/8/8/2R4r/8 w - - 99 1");
    Move trapRule50 = parse_move(pos, "c2c3");
    states->emplace_back();
    pos.do_move(trapRule50, states->back());
    check(pos.state()->rule50 == 0,
          "trap removal did not reset the halfmove clock");
    pos.undo_move(trapRule50);
    states->pop_back();

    set_position(pos, states, "composable-trap-ep-stale",
                 "4k3/p7/8/1P6/8/8/8/4K3 b - - 0 1");
    Move trapDoubleStep = parse_move(pos, "a7a5");
    const Key beforeTrapDoubleStep = pos.key();
    const std::string beforeTrapDoubleStepFen = pos.fen();
    states->emplace_back();
    pos.do_move(trapDoubleStep, states->back());
    check(!pos.ep_squares(),
          "trap removal left an en-passant right for a removed pawn");
    check(!MoveList<LEGAL>(pos).contains(make<EN_PASSANT>(SQ_B5, SQ_A6)),
          "move generation exposed en passant for a trapped piece");
    pos.undo_move(trapDoubleStep);
    states->pop_back();
    check(pos.key() == beforeTrapDoubleStep && pos.fen() == beforeTrapDoubleStepFen,
          "trap en-passant cleanup did not restore state exactly on undo");

    set_position(pos, states, "composable-trap-claim-undo",
                 "4k3/8/8/4R3/3R1R2/2N1R3/8/4K3 w - - 0 1");
    Move trapClaim = make<NORMAL>(SQ_C3, SQ_E4);
    check_simulation_matches_move(pos, states, trapClaim, "trap/claim simulation");
    const Key beforeTrapClaim = pos.key();
    const std::string beforeTrapClaimFen = pos.fen();
    states->emplace_back();
    pos.do_move(trapClaim, states->back());
    check(pos.state()->trapRemoved & square_bb(SQ_E4),
          "trap/claim test did not remove the trapped piece");
    check(pos.state()->claimedSquares & square_bb(SQ_E4),
          "trap/claim test did not create the surrounding claim");
    pos.undo_move(trapClaim);
    states->pop_back();
    check(pos.key() == beforeTrapClaim && pos.fen() == beforeTrapClaimFen,
          "trap and surround claim did not restore state exactly on undo");

    set_position(pos, states, "composable-trap-claim-royal",
                 "k7/8/8/4p3/3pKp2/4p3/8/R7 w - - 0 1");
    Move trapRoyalClaim = make_move(SQ_A1, SQ_A2);
    SimulatedMoveInfo trapRoyalInfo = pos.simulated_move_info(trapRoyalClaim);
    {
        Position::SimulatedMoveInfoGuard view(pos);
        view.set(trapRoyalInfo);
        check(pos.piece_at(SQ_E4, trapRoyalInfo.occupiedAfterEffects) == make_piece(WHITE, PAWN),
              "trap/claim simulation did not replace the royal with the claim piece");
    }
    check(!pos.legal(trapRoyalClaim),
          "trap/claim replacement allowed a trapped royal to survive as a pawn");
    check(!MoveList<LEGAL>(pos).contains(trapRoyalClaim),
          "move generation retained a trap/claim replacement of the royal");

    set_position(pos, states, "composable-laser-freeze",
                 "8k/9/9/9/3rR(0)4/9/R8/K8 w - - 0 1");
    Move frozenSecondaryRotation = make_rotation<NORMAL>(SQ_A2, SQ_A3, 1, SQ_E5);
    check(pos.freeze_squares() & square_bb(SQ_E5),
          "laser secondary-rotation test did not freeze the rotator");
    check(!pos.pseudo_legal(frozenSecondaryRotation),
          "pseudo-legal accepted a rotation of a frozen secondary piece");
    check(!pos.legal(frozenSecondaryRotation),
          "laser move rotated a frozen secondary piece");
    check(!MoveList<LEGAL>(pos).contains(frozenSecondaryRotation),
          "move generation retained a rotation of a frozen secondary piece");

    set_position(pos, states, "composable-check-projected-freeze",
                 "8/8/8/3q3k/8/8/8/4R2K w - - 0 1");
    Move frozenCheckingRook = parse_move(pos, "e1e4");
    check(!pos.gives_check(frozenCheckingRook),
          "gives_check counted a checker frozen by a post-move freezer");
    check(pos.legal(frozenCheckingRook),
          "a post-move-frozen checker was incorrectly rejected as a check");

    set_position(pos, states, "composable-sacred-static-freeze",
                 "7k/8/8/8/8/8/3q4/4K3 w - - 0 1");
    check(!(pos.freeze_squares() & square_bb(SQ_E1)),
          "checked static royal did not ignore freeze");
    check(pos.legal(make_move(SQ_E1, SQ_F1)),
          "checked static royal remained immobilized by freeze");

    set_position(pos, states, "composable-sacred-static-freeze",
                 "k7/8/8/8/8/8/4q3/4K3 w - - 0 1");
    Move movedSacredRoyal = make_move(SQ_E1, SQ_F1);
    simulated = pos.simulated_move_info(movedSacredRoyal);
    check(!(pos.freeze_squares(WHITE, &simulated) & square_bb(SQ_F1)),
          "projected checked royal remained frozen at its destination");

    set_position(pos, states, "chess",
                 "R3k2K/8/8/8/8/8/8/8 w - - 0 1");
    Move captureEnemyKing = make_move(SQ_A8, SQ_E8);
    check(!pos.legal(captureEnemyKing),
          "simple legality allowed capturing the opposing king");

    set_position(pos, states, "composable-commitgate-castle",
                 "n7/4k3/8/8/8/8/8/8/4K2R/4R2R w K - 0 1");
    Move committedCastle = parse_move(pos, "e1g1");
    SimulatedMoveInfo castlingInfo = pos.simulated_move_info(committedCastle);
    check(castlingInfo.type_pieces(WHITE, ROOK) & square_bb(SQ_E1),
          "castling simulation missed the king-source committed gate");
    check(castlingInfo.type_pieces(WHITE, ROOK) & square_bb(SQ_H1),
          "castling simulation missed the rook-source committed gate");
    {
        Position::SimulatedMoveInfoGuard view(pos);
        view.set(castlingInfo);
        check(pos.piece_at(SQ_E1, castlingInfo.occupiedAfterEffects) == make_piece(WHITE, ROOK),
              "castling simulation hid the king-source committed gate identity");
        check(pos.piece_at(SQ_H1, castlingInfo.occupiedAfterEffects) == make_piece(WHITE, ROOK),
              "castling simulation hid the rook-source committed gate identity");
    }
    check_simulation_matches_move(pos, states, committedCastle,
                                  "committed-gate castling simulation");

    set_position(pos, states, "composable-commitgate-castle-blast",
                 "n7/4k3/8/8/8/8/8/8/4K2R/4R2R w K - 0 1");
    Move blastCastle = parse_move(pos, "e1g1");
    SimulatedMoveInfo blastCastlingInfo = pos.simulated_move_info(blastCastle);
    check(blastCastlingInfo.type_pieces(WHITE, QUEEN) & square_bb(SQ_H1),
          "blast promotion missed the rook-source committed gate identity");
    check_simulation_matches_move(pos, states, blastCastle,
                                  "blast-promoted committed-gate castling simulation");

    set_position(pos, states, "composable-commitgate-castle",
                 "8/8/8/8/8/8/8/8/r3R2K/4R3 w - - 0 1");
    Move committedBlock = make_move(SQ_E1, SQ_E2);
    check(pos.legal(committedBlock),
          "simple legality ignored a committed gate that still blocks check");
    states->emplace_back();
    pos.do_move(committedBlock, states->back());
    check(pos.piece_on(SQ_E1) == make_piece(WHITE, ROOK),
          "committed gate was not restored on the vacated source square");
    pos.undo_move(committedBlock);
    states->pop_back();

    set_position(pos, states, "composable-freeze-traps",
                 "8/8/8/8/8/1R6/2R4r/8 w - - 0 1");
    Move protectedTrap = parse_move(pos, "c2c3");
    simulated = pos.simulated_move_info(protectedTrap);
    check(simulated.occupiedAfterEffects & square_bb(SQ_C3),
          "friendly adjacent piece did not protect trap occupant");

    set_position(pos, states, "composable-freeze-traps-blast",
                 "8/8/8/4e3/8/8/4E3/8 w - - 0 1");
    Move blastMove = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastMove);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E4)),
          "blast-promoted trap occupant survived move simulation");
    states->emplace_back();
    pos.do_move(blastMove, states->back());
    check(pos.piece_on(SQ_E4) == NO_PIECE,
          "blast-promoted trap occupant survived move application");
    pos.undo_move(blastMove);
    states->pop_back();

    set_position(pos, states, "composable-trap-blocker",
                 "8/8/8/8/8/2*5/2R5/8 w - - 0 1");
    SimulatedMoveInfo blockerInfo = pos.simulated_move_info(make_move(SQ_C2, SQ_C1));
    check((blockerInfo.occupiedAfterEffects & square_bb(SQ_C3))
          && !(blockerInfo.removedByEffects & square_bb(SQ_C3)),
          "trap simulation treated a wall as a removable piece");

    set_position(pos, states, "composable-freeze-check",
                 "4k3/8/8/8/8/8/3Fr3/4K3 w - - 0 1");
    check(!(pos.attackers_to_king(SQ_E1, BLACK) & square_bb(SQ_E2)),
          "frozen enemy piece still counted as a checker");
    check(!pos.legal(make_move(SQ_D2, SQ_C3)),
          "moving a freezer away incorrectly left the king safe");

    set_position(pos, states, "composable-freeze-check",
                 "k7/4r3/8/8/8/8/3F4/4K3 b - - 0 1");
    Move frozenCheck = make_move(SQ_E7, SQ_E2);
    check(!pos.gives_check(frozenCheck),
          "a newly frozen direct checker still gave check");

    set_position(pos, states, "composable-check-morph-in",
                 "5k2/8/8/8/8/8/4B3/K7 w - - 0 1");
    Move checkMorphIn = make_move(SQ_E2, SQ_F3);
    check(pos.gives_check(checkMorphIn),
          "a move morph into a rook was omitted from direct check detection");
    check(MoveList<QUIET_CHECKS>(pos).contains(checkMorphIn),
          "quiet-check generation omitted a check created by move morph");

    set_position(pos, states, "composable-check-morph-out",
                 "4k3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    Move checkMorphOut = make_move(SQ_E2, SQ_E3);
    check(!pos.gives_check(checkMorphOut),
          "a move morph out of a rook retained a false direct check");

    set_position(pos, states, "composable-pseudoroyal-morph-in",
                 "5rk1/8/8/8/8/8/4B3/K7 w - - 0 1");
    Move pseudoRoyalMorphIn = make_move(SQ_E2, SQ_F3);
    check(!pos.legal(pseudoRoyalMorphIn),
          "a move-morphed pseudo-royal was allowed to move into attack");

    set_position(pos, states, "composable-color-attack",
                 "4k3/8/8/8/8/4p3/4R3/4K3 w - - 0 1");
    Move colorAttackCheck = make_move(SQ_E2, SQ_E3);
    check(!pos.gives_check(colorAttackCheck),
          "a color-changing mover was still reported as checking");

    set_position(pos, states, "composable-compact-check",
                 "4k3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    Move compactCheck = make_move(SQ_E2, SQ_E7);
    simulated = pos.simulated_move_info(compactCheck);
    check(!(simulated.colorOccupancy[WHITE] & square_bb(SQ_E2))
              && (simulated.colorOccupancy[WHITE] & square_bb(SQ_E7)),
          "compact simulation retained stale color occupancy");
    check(pos.gives_check(compactCheck),
          "a custom compact-simulation variant missed a direct check");
    check(MoveList<QUIET_CHECKS>(pos).contains(compactCheck),
          "a custom compact-simulation check was not generated");

    set_position(pos, states, "composable-color-promotion",
                 "7k/4P3/8/8/8/8/8/K7 w - - 0 1");
    Move colorPromotion = make<PROMOTION>(SQ_E7, SQ_E8, QUEEN);
    simulated = pos.simulated_move_info(colorPromotion);
    check(simulated.placedPiece == make_piece(BLACK, QUEEN),
          "promotion simulation did not apply the final color");
    check(!pos.gives_check(colorPromotion),
          "a color-changing promotion was still reported as checking");

    set_position(pos, states, "composable-freeze-evasion",
                 "k3r3/8/3F4/8/8/8/8/4K3 w - - 0 1");
    Move freezeEvasion = make_move(SQ_D6, SQ_D7);
    check(pos.evasion_checkers() & square_bb(SQ_E8),
          "freeze-evasion test position was not in check");
    check(pos.legal(freezeEvasion),
          "freezer move next to a checker was rejected as illegal");
    check(pos.pseudo_legal(freezeEvasion),
          "freezer evasion was rejected as pseudo-illegal");
    check(MoveList<LEGAL>(pos).contains(freezeEvasion),
          "freezer move next to a checker was not generated as an evasion");

    set_position(pos, states, "composable-trap-evasion",
                 "k2pr3/2B5/8/8/8/8/8/4K3 w - - 0 1");
    Move trapEvasion = make_move(SQ_C7, SQ_D8);
    check(pos.evasion_checkers() & square_bb(SQ_E8),
          "trap-evasion test position was not in check");
    check(pos.legal(trapEvasion) && pos.pseudo_legal(trapEvasion),
          "capturing a trap protector did not resolve check");
    check(MoveList<LEGAL>(pos).contains(trapEvasion),
          "trap-protector capture was not generated as an evasion");

    set_position(pos, states, "composable-trap-quiet-check",
                 "4k3/8/8/8/3RP3/8/8/K3R3 w - - 0 1");
    Move trapQuietCheck = make_move(SQ_D4, SQ_D5);
    check(pos.gives_check(trapQuietCheck),
          "moving a trap protector did not expose a discovered check");
    check(MoveList<QUIET_CHECKS>(pos).contains(trapQuietCheck),
          "trap-induced discovered check was not generated");

    set_position(pos, states, "composable-trap-pawn-quiet-check",
                 "4k3/8/8/8/3PB3/8/8/4R2K w - - 0 1");
    Move trapPawnQuietCheck = make_move(SQ_D4, SQ_D5);
    check(pos.gives_check(trapPawnQuietCheck),
          "moving a pawn protector did not expose a discovered check");
    check(MoveList<QUIET_CHECKS>(pos).contains(trapPawnQuietCheck),
          "trap-induced pawn discovered check was not generated");

    set_position(pos, states, "composable-royal-capture-filter",
                 "7k/8/8/8/8/8/r3p3/4K3 w - - 0 1");
    Move royalCapture = make_move(SQ_E1, SQ_E2);
    check(pos.legal(royalCapture),
          "royal capture used the captured piece type for attack filtering");

    set_position(pos, states, "composable-rex-royal-capture",
                 "7k/8/8/8/8/8/4q2q/4K3 w - - 0 1");
    Move rexRoyalCapture = make_move(SQ_E1, SQ_E2);
    check(pos.legal(rexRoyalCapture),
          "rex-exclusive royal capture used the captured type for attack filtering");

    set_position(pos, states, "composable-freeze-double-evasion",
                 "1F5k/8/2n1n3/8/3K4/8/8/8 w - - 0 1");
    Move doubleFreezeEvasion = make_move(SQ_B8, SQ_D7);
    check(popcount(pos.evasion_checkers()) == 2,
          "double-freeze-evasion test position did not have two checkers");
    check(pos.legal(doubleFreezeEvasion),
          "freezer move did not neutralize both checkers");
    check(MoveList<LEGAL>(pos).contains(doubleFreezeEvasion),
          "double-freeze evasion was not generated");

    set_position(pos, states, "composable-rex-blast",
                 "7k/8/8/8/8/8/4q3/4K3 w - - 0 1");
    Move rexCapture = make_move(SQ_E1, SQ_E2);
    simulated = pos.simulated_move_info(rexCapture);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E2)),
          "rex-exclusive king capture was incorrectly treated as blast-immune");
    states->emplace_back();
    pos.do_move(rexCapture, states->back());
    check(pos.piece_on(SQ_E2) == NO_PIECE,
          "rex-exclusive king capture disagreed with committed blast effects");
    pos.undo_move(rexCapture);
    states->pop_back();

    set_position(pos, states, "composable-stack-morph",
                 "k3r3/8/3A4/3A4/8/8/8/4K3 w - - 0 1");
    Move stackMorph = make<STACK>(SQ_D6, SQ_D7);
    simulated = pos.simulated_move_info(stackMorph);
    check(!(simulated.freezerOccupancy[WHITE] & square_bb(SQ_D7)),
          "stack simulation retained a freezer before applying move morph");
    check(!pos.legal(stackMorph),
          "stack move was accepted using the pre-morph freezer type");

    set_position(pos, states, "composable-stack-passive",
                 "k7/8/3A4/3An3/8/8/8/4K3 w - - 0 1");
    Move stackPassive = make<STACK>(SQ_D6, SQ_D5);
    simulated = pos.simulated_move_info(stackPassive);
    check(pos.variant()->blastPassiveTypes & piece_set(QUEEN),
          "stacked passive regression did not configure its burner");
    check(simulated.type_pieces(WHITE, QUEEN) & square_bb(SQ_D5),
          "stacked passive regression did not produce its final type");
    check(pos.blast_pattern(SQ_D5) & square_bb(SQ_E5),
          "stacked passive regression did not configure an adjacent blast");
    check(simulated.removedByEffects & square_bb(SQ_E5),
          "stacked passive burner was omitted from move simulation");
    states->emplace_back();
    pos.do_move(stackPassive, states->back());
    check(pos.piece_on(SQ_E5) == NO_PIECE,
          "stacked passive burner disagreed with committed effects");
    pos.undo_move(stackPassive);
    states->pop_back();

    set_position(pos, states, "composable-unstack-morph",
                 "k3r3/8/3B4/8/8/8/8/4K3 w - - 0 1");
    Move unstackMorph = make<UNSTACK>(SQ_D6, SQ_D7);
    simulated = pos.simulated_move_info(unstackMorph);
    check(simulated.freezerOccupancy[WHITE] & square_bb(SQ_D7),
          "unstack simulation missed the post-morph freezer type");
    check(pos.legal(unstackMorph),
          "unstack move was rejected without applying its move morph");

    set_position(pos, states, "composable-unstack-passive",
                 "k7/8/2nB4/8/8/8/8/4K3 w - - 0 1");
    Move unstackPassive = make<UNSTACK>(SQ_D6, SQ_D7);
    simulated = pos.simulated_move_info(unstackPassive);
    check(pos.variant()->blastPassiveTypes & piece_set(CUSTOM_PIECE_1),
          "unstacked passive regression did not configure its burner");
    check(simulated.type_pieces(WHITE, CUSTOM_PIECE_1) & square_bb(SQ_D6),
          "unstacked passive regression did not retain its final source type");
    check(pos.blast_pattern(SQ_D6) & square_bb(SQ_C6),
          "unstacked passive regression did not configure an adjacent blast");
    check(simulated.removedByEffects & square_bb(SQ_C6),
          "unstacked passive burner was omitted from move simulation");
    states->emplace_back();
    pos.do_move(unstackPassive, states->back());
    check(pos.piece_on(SQ_C6) == NO_PIECE,
          "unstacked passive burner disagreed with committed effects");
    pos.undo_move(unstackPassive);
    states->pop_back();

    set_position(pos, states, "composable-death-freeze",
                 "k7/8/8/8/8/4r3/3pQ3/4K3 w - - 0 1");
    Move deathFreezeCapture = make_move(SQ_E2, SQ_D2);
    simulated = pos.simulated_move_info(deathFreezeCapture);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E2))
          && (simulated.occupiedAfterEffects & square_bb(SQ_D2))
          && (simulated.addedDeadSquares & square_bb(SQ_D2)),
          "death-on-capture simulation omitted the dead-square blocker");
    {
        Position::SimulatedMoveGuard guard(pos, deathFreezeCapture);
        check(!(pos.freeze_squares(BLACK) & square_bb(SQ_E3)),
              "dead freezer continued neutralizing a checker");
    }
    check(!pos.legal(deathFreezeCapture),
          "move with a dead freezer incorrectly remained legal");

    set_position(pos, states, "composable-death-freeze",
                 "r7/8/8/8/8/p7/Q7/K7 w - - 0 1");
    Move deathDeadBlock = make_move(SQ_A2, SQ_A3);
    simulated = pos.simulated_move_info(deathDeadBlock);
    check(simulated.addedDeadSquares & square_bb(SQ_A3),
          "death-on-capture simulation omitted the new dead square");
    check(simulated.occupiedAfterEffects & square_bb(SQ_A3),
          "death-on-capture simulation omitted the dead-square blocker");
    check(pos.legal(deathDeadBlock),
          "death-on-capture dead square did not block the projected slider");
    states->emplace_back();
    pos.do_move(deathDeadBlock, states->back());
    check(pos.state()->deadSquares & square_bb(SQ_A3),
          "death-on-capture move did not install the dead square");
    pos.undo_move(deathDeadBlock);
    states->pop_back();

    set_position(pos, states, "composable-color-freeze",
                 "k7/8/8/8/8/4R3/2rpQ3/4K3 w - - 0 1");
    Move colorFreezeCapture = make_move(SQ_E2, SQ_D2);
    simulated = pos.simulated_move_info(colorFreezeCapture);
    check(simulated.colorOccupancy[BLACK] & square_bb(SQ_D2),
          "color-changing freezer remained on its original side in simulation");
    {
        Position::SimulatedMoveGuard guard(pos, colorFreezeCapture);
        check(pos.freeze_squares(WHITE) & square_bb(SQ_E3),
              "color-changing freezer did not freeze its former allies");
        check(!(pos.freeze_squares(BLACK) & square_bb(SQ_C2)),
              "color-changing freezer continued freezing its former allies");
    }
    states->emplace_back();
    pos.do_move(colorFreezeCapture, states->back());
    check(pos.piece_on(SQ_D2) == make_piece(BLACK, QUEEN),
          "committed color-changing freezer disagreed with simulation");
    pos.undo_move(colorFreezeCapture);
    states->pop_back();

    set_position(pos, states, "composable-trap-final-color",
                 "7k/8/8/8/3RP3/8/8/K7 w - - 0 1");
    Move trapColorProtector = make_move(SQ_D4, SQ_F4);
    simulated = pos.simulated_move_info(trapColorProtector);
    check(simulated.occupiedAfterEffects & square_bb(SQ_F4),
          "trap color-order simulation removed the mover");
    check(simulated.placedPiece == make_piece(BLACK, ROOK),
          "trap color-order simulation did not finalize the mover color");
    check(simulated.colorOccupancy[BLACK] & square_bb(SQ_F4),
          "trap color-order simulation did not recolor the protector");
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E4)),
          "trap occupant survived after its recolored protector moved");
    states->emplace_back();
    pos.do_move(trapColorProtector, states->back());
    check(pos.piece_on(SQ_F4) == make_piece(BLACK, ROOK)
              && pos.piece_on(SQ_E4) == NO_PIECE,
          "committed trap color ordering retained an unprotected occupant");
    pos.undo_move(trapColorProtector);
    states->pop_back();

    set_position(pos, states, "composable-flip-trap",
                 "8/8/8/8/2E1e3/8/8/8 w - - 0 1");
    Move flipTrap = make_move(SQ_C4, SQ_D4);
    simulated = pos.simulated_move_info(flipTrap, false);
    check(simulated.colorOccupancy[WHITE] & square_bb(SQ_E4),
          "flip simulation did not apply the pre-move color change before effects");
    simulated = pos.simulated_move_info(flipTrap);
    check(simulated.colorOccupancy[WHITE] & square_bb(SQ_E4),
          "flip simulation did not apply the pre-move color change: white="
              + std::to_string(bool(simulated.colorOccupancy[WHITE] & square_bb(SQ_E4)))
              + " black=" + std::to_string(bool(simulated.colorOccupancy[BLACK] & square_bb(SQ_E4))));
    check(simulated.occupiedAfterEffects & square_bb(SQ_E4),
          "trap simulation ignored a pre-move color change");
    states->emplace_back();
    pos.do_move(flipTrap, states->back());
    check(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1),
          "committed flip/trap ordering disagreed with simulation");
    pos.undo_move(flipTrap);
    states->pop_back();

    set_position(pos, states, "composable-blast-promotion-trap-color",
                 "8/8/8/8/3er3/8/4E3/8 w - - 0 1");
    Move blastPromotionTrapColor = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastPromotionTrapColor);
    check(simulated.blastPromotionOccupancy & square_bb(SQ_D4),
          "blast-promotion trap regression did not promote the bystander");
    check(simulated.occupiedAfterEffects & square_bb(SQ_E4),
          "simulation treated a blast-promoted bystander as a capture");
    states->emplace_back();
    pos.do_move(blastPromotionTrapColor, states->back());
    check(pos.piece_on(SQ_E4) == make_piece(BLACK, CUSTOM_PIECE_2),
          "committed blast-promotion trap ordering changed the mover color");
    pos.undo_move(blastPromotionTrapColor);
    states->pop_back();

    set_position(pos, states, "composable-flip-blast",
                 "8/8/8/8/3e4/8/4E3/8 w - - 0 1");
    Move flipBlast = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(flipBlast);
    check(simulated.type_pieces(WHITE, QUEEN) & square_bb(SQ_D4),
          "flip/blast simulation retained the bystander's old color");
    states->emplace_back();
    pos.do_move(flipBlast, states->back());
    check(pos.piece_on(SQ_D4) == make_piece(WHITE, QUEEN),
          "committed flip/blast ordering disagreed with simulation");
    pos.undo_move(flipBlast);
    states->pop_back();

    set_position(pos, states, "composable-flip-surround",
                 "8/8/8/4E3/4e3/8/4E3/8 w - - 0 1");
    Move flipSurround = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(flipSurround);
    check(!(simulated.removedByEffects & square_bb(SQ_E4)),
          "flip/surround simulation used the bystander's old color");
    states->emplace_back();
    pos.do_move(flipSurround, states->back());
    check(pos.piece_on(SQ_E4) == make_piece(WHITE, CUSTOM_PIECE_1),
          "committed flip/surround ordering disagreed with simulation");
    pos.undo_move(flipSurround);
    states->pop_back();

    set_position(pos, states, "composable-liberty-trap",
                 "9/9/9/9/3P5/2PpP4/9/p8 w - - 0 1");
    Move libertyTrap = parse_move(pos, "P@d3");
    simulated = pos.simulated_move_info(libertyTrap);
    check(simulated.removedByEffects & square_bb(SQ_D4),
          "liberty removal was omitted before simulated trap resolution");
    states->emplace_back();
    pos.do_move(libertyTrap, states->back());
    check(pos.piece_on(SQ_D4) == NO_PIECE && pos.piece_on(SQ_A1) == NO_PIECE,
          "committed liberty/trap ordering disagreed with simulation");
    pos.undo_move(libertyTrap);
    states->pop_back();

    set_position(pos, states, "composable-trap-final-death",
                 "7k/8/8/8/3RPp2/8/8/K7 w - - 0 1");
    Move trapDeathProtector = make_move(SQ_D4, SQ_F4);
    simulated = pos.simulated_move_info(trapDeathProtector);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E4)),
          "trap occupant survived after its capturer died");
    states->emplace_back();
    pos.do_move(trapDeathProtector, states->back());
    check(pos.piece_on(SQ_E4) == NO_PIECE,
          "committed trap death ordering retained an unprotected occupant");
    pos.undo_move(trapDeathProtector);
    states->pop_back();

    set_position(pos, states, "composable-color-attack",
                 "7k/8/8/8/8/8/4R3/4K3 w - - 0 1");
    Move colorAttack = make_move(SQ_E2, SQ_E3);
    check(!pos.legal(colorAttack),
          "color-changing mover left its own king attacked in simulation");

    set_position(pos, states, "composable-potion-freeze",
                 "4r2k/8/8/8/8/8/6N1/4K3[F] w - - 0 1");
    Move potionFreezeEvasion = parse_move(pos, "f@e7,g2f4");
    check(pos.evasion_checkers() & square_bb(SQ_E8),
          "potion freeze evasion test position was not in check");
    check(potionFreezeEvasion != MOVE_NONE
          && MoveList<LEGAL>(pos).contains(potionFreezeEvasion),
          "freeze potion did not admit a move that neutralized the checker");

    set_position(pos, states, "composable-potion-freeze",
                 "4r2k/8/8/1B6/8/8/8/4K3[F] w - - 0 1");
    Move potionCaptureEvasion = parse_move(pos, "f@a1,b5e8");
    check(pos.evasion_checkers() & square_bb(SQ_E8),
          "potion capture evasion test position was not in check");
    check(MoveList<LEGAL>(pos).contains(potionCaptureEvasion),
          "freeze potion omitted an evasion that captured the checker");

    set_position(pos, states, "composable-potion-freeze",
                 "4r2k/8/8/8/8/8/8/4K3[F] w - - 0 1");
    Move potionKingEvasion = parse_move(pos, "f@a1,e1f1");
    check(pos.evasion_checkers() & square_bb(SQ_E8),
          "potion king-evasion test position was not in check");
    check(potionKingEvasion != MOVE_NONE
          && MoveList<LEGAL>(pos).contains(potionKingEvasion),
          "freeze potion rejected a safe king destination while checking the old square");

    set_position(pos, states, "composable-drop-freeze-check",
                 "4k3/8/8/8/8/8/8/3f3K[R] w - - 0 1");
    Move frozenCheckDrop = make_drop(SQ_E1, ROOK, ROOK);
    check(!pos.gives_check(frozenCheckDrop),
          "a frozen checking drop was reported as checking");
    check(!pos.see_pruning_unreliable(frozenCheckDrop),
          "a non-king drop was misclassified as a king move for SEE pruning");
    check(!MoveList<QUIET_CHECKS>(pos).contains(frozenCheckDrop),
          "quiet-check generation retained a frozen checking drop");

    set_position(pos, states, "composable-drop-trap-check",
                 "4k3/8/8/8/8/8/8/7K[R] w - - 0 1");
    Move trappedCheckDrop = make_drop(SQ_E1, ROOK, ROOK);
    check(!pos.gives_check(trappedCheckDrop),
          "a trapped checking drop was reported as checking");
    check(!MoveList<QUIET_CHECKS>(pos).contains(trappedCheckDrop),
          "quiet-check generation retained a trapped checking drop");

    set_position(pos, states, "composable-drop-trap-discovered-check",
                 "k7/8/8/8/p7/8/7K/R7[R] w - - 0 1");
    Move trapDiscoveredCheckDrop = make_drop(SQ_H1, ROOK, ROOK);
    SimulatedMoveInfo trapDiscoveredCheckInfo = pos.simulated_move_info(trapDiscoveredCheckDrop);
    check(!(trapDiscoveredCheckInfo.occupiedAfterEffects & square_bb(SQ_A4)),
          "trap removal from a drop did not remove the line blocker in simulation");
    check(MoveList<LEGAL>(pos).contains(trapDiscoveredCheckDrop),
          "trap-discovered drop test move was not generated as legal");
    check(pos.gives_check(trapDiscoveredCheckDrop),
          "trap removal from a drop did not expose a discovered check");
    check(MoveList<QUIET_CHECKS>(pos).contains(trapDiscoveredCheckDrop),
          "quiet-check generation discarded a trap-discovered checking drop");

    set_position(pos, states, "composable-gate-trap",
                 "4k3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    pos.state()->gatesBB[WHITE] |= square_bb(SQ_E2);
    Move trapMove = make_move(SQ_E1, SQ_F1);
    check(pos.legal(trapMove), "trap gate cleanup test move was not legal");
    states->emplace_back();
    pos.do_move(trapMove, states->back());
    check(pos.piece_on(SQ_E2) == NO_PIECE
          && !(pos.gates(WHITE) & square_bb(SQ_E2)),
          "trap removal left a stale gate square");
    pos.undo_move(trapMove);
    states->pop_back();

    set_position(pos, states, "composable-hopper-morph",
                 "k7/3q4/8/8/4B3/3D4/8/8 w - - 0 1");
    Move hopperMorph = make_move(SQ_E4, SQ_D4);
    simulated = pos.simulated_move_info(hopperMorph);
    check(simulated.placedPiece == make_piece(WHITE, QUEEN),
          "hopper simulation retained the pre-morph hurdle identity");
    Bitboard simulatedHopperAttackers;
    {
        Position::SimulatedMoveGuard guard(pos, hopperMorph);
        Position::SimulatedMoveInfoGuard view(pos);
        view.set(simulated);
        check(pos.piece_at(SQ_D4, simulated.occupiedAfterEffects) == make_piece(WHITE, QUEEN),
              "simulated piece view lost the post-morph hurdle");
        simulatedHopperAttackers = pos.attackers_to(
            SQ_D6, simulated.occupiedAfterEffects, WHITE,
            pos.pieces(JANGGI_CANNON), &simulated);
    }
    check(simulatedHopperAttackers & square_bb(SQ_D3),
          "simulated hopper did not classify the post-morph hurdle");
    states->emplace_back();
    pos.do_move(hopperMorph, states->back());
    check(pos.attackers_to(SQ_D6, pos.pieces(), WHITE) & square_bb(SQ_D3),
          "hopper simulation disagreed with the committed attack map");
    pos.undo_move(hopperMorph);
    states->pop_back();

    set_position(pos, states, "composable-blast-janggi-screen",
                 "7k/8/4c3/3R4/4c3/8/8/4K3 w - - 0 1");
    Move blastCannonScreen = make_move(SQ_D5, SQ_D4);
    simulated = pos.simulated_move_info(blastCannonScreen);
    check(!(simulated.type_pieces(BLACK, JANGGI_CANNON) & square_bb(SQ_E4)),
          "blast cannon simulation retained a promoted screen as a cannon");
    Bitboard simulatedCannons = simulated.type_pieces(WHITE, JANGGI_CANNON)
                              | simulated.type_pieces(BLACK, JANGGI_CANNON);
    check(pos.attackers_to(SQ_E1, simulated.occupiedAfterEffects, BLACK,
                           pos.pieces(JANGGI_CANNON), &simulated)
              == pos.attackers_to(SQ_E1, simulated.occupiedAfterEffects, BLACK,
                                  simulatedCannons, &simulated),
          "simulated cannon attack ignored the final cannon classification");
    check(!pos.legal(blastCannonScreen),
          "blast promotion left a newly non-cannon screen undetected");

    set_position(pos, states, "composable-trap-ep-check",
                 "8/8/8/RPp4k/8/8/8/4K3 w - c6 0 1");
    Move trapEnPassant = parse_move(pos, "b5c6");
    check(!pos.gives_check(trapEnPassant),
          "en-passant check detection ignored the final trap removal");
    check(pos.legal(trapEnPassant),
          "en-passant was rejected after its discovered checker was trapped");

    set_position(pos, states, "composable-trap-ep-legality",
                 "7k/8/8/1Ppr4/8/8/8/3K4 w - c6 0 1");
    Move trapEvasionEnPassant = make<EN_PASSANT>(SQ_B5, SQ_C6);
    check(pos.evasion_checkers() & square_bb(SQ_D5),
          "trap en-passant evasion test position was not in check");
    check(pos.legal(trapEvasionEnPassant),
          "en-passant did not use trap removal when resolving check");

    set_position(pos, states, "composable-trap-ep-blocker",
                 "r6k/8/8/RPp5/8/8/8/K7 w - c6 0 1");
    Move trapBlockerEnPassant = make<EN_PASSANT>(SQ_B5, SQ_C6);
    check(!pos.legal(trapBlockerEnPassant),
          "en-passant ignored trap removal of a king-line blocker");

    set_position(pos, states, "composable-castle-freeze-destination",
                 "k7/8/8/8/8/8/4n3/4K2R w K - 0 1");
    check(pos.legal(make<CASTLING>(SQ_E1, SQ_H1)),
          "castling destination was checked before its final freezer arrived");

    set_position(pos, states, "composable-castle-effects",
                 "7k/8/8/8/8/8/6r1/4K2R w K - 0 1");
    Move trapCastle = make<CASTLING>(SQ_E1, SQ_H1);
    simulated = pos.simulated_move_info(trapCastle);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_G2)),
          "castling simulation retained an unprotected trap attacker");
    check(simulated.occupiedAfterEffects & square_bb(SQ_G1),
          "castling simulation did not place the king on its destination");
    check(!(pos.attackers_to_king(SQ_G1, simulated.occupiedAfterEffects, BLACK,
                                  pos.pieces(JANGGI_CANNON), NO_PIECE_TYPE, &simulated)
            & simulated.occupiedAfterEffects),
          "post-effect castling attack map still sees an attacker");
    check(pos.legal(trapCastle),
          "castling destination retained an attacker removed by a trap");

    set_position(pos, states, "composable-royal-path-freeze",
                 "8/8/8/8/3q4/8/8/4K3 w - - 0 1");
    check(pos.attackers_to(SQ_E3, pos.pieces(), BLACK,
                           pos.pieces(JANGGI_CANNON)) & square_bb(SQ_D4),
          "royal transit test position was not attacked on its intermediate square");
    check(!pos.legal(make_move(SQ_E1, SQ_E4)),
          "royal transit check incorrectly used the final freezer state");

    set_position(pos, states, "composable-freeze-traps-blast",
                 "8/8/8/4e3/8/8/4E3/8 w - - 0 1");
    Move blastMoverMove = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastMoverMove);
    check(simulated.occupiedAfterEffects & square_bb(SQ_E3),
          "blast-promoted mover disappeared from move simulation");
    states->emplace_back();
    pos.do_move(blastMoverMove, states->back());
    check(type_of(pos.piece_on(SQ_E3)) == QUEEN,
          "blast-promoted mover had the wrong committed type");
    pos.undo_move(blastMoverMove);
    states->pop_back();

    set_position(pos, states, "composable-freeze-traps-blast",
                 "8/8/8/8/8/8/4E3/4e3 w - - 0 1");
    Move blastCapture = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastCapture);
    check(simulated.occupiedAfterEffects & square_bb(SQ_E3),
          "blast-promoted capture destination disappeared from simulation");
    states->emplace_back();
    pos.do_move(blastCapture, states->back());
    check(type_of(pos.piece_on(SQ_E3)) == QUEEN,
          "blast-promoted capture destination had the wrong committed type");
    pos.undo_move(blastCapture);
    states->pop_back();

    set_position(pos, states, "composable-blast-promotion-color",
                 "8/8/8/4e3/8/8/4E3/8 w - - 0 1");
    Move blastPromotionColor = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastPromotionColor);
    check(simulated.blastPromotionOccupancy & square_bb(SQ_E3),
          "blast-promotion color regression did not promote its survivor");
    check(!(simulated.removedByEffects & square_bb(SQ_E3)),
          "blast-promotion color regression removed its survivor in simulation");
    check(simulated.colorOccupancy[WHITE] & square_bb(SQ_E3),
          "blast-promotion color simulation lost the mover color");
    check(!(simulated.colorOccupancy[BLACK] & square_bb(SQ_E3)),
          "blast-promotion survivor incorrectly triggered simulated color change");
    check_simulation_matches_move(pos, states, blastPromotionColor,
                                  "blast-promotion plus changing-color state");
    states->emplace_back();
    pos.do_move(blastPromotionColor, states->back());
    check(pos.piece_on(SQ_E3) == make_piece(WHITE, QUEEN),
          "blast-promotion survivor incorrectly triggered committed color change");
    pos.undo_move(blastPromotionColor);
    states->pop_back();

    set_position(pos, states, "composable-blast-promotion-trap-color-mismatch",
                 "8/8/8/8/4E3/8/4E3/8 w - - 0 1");
    Move blastPromotionTrapColorMismatch = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastPromotionTrapColorMismatch);
    check(!(simulated.occupiedAfterEffects & square_bb(SQ_E4)),
          "blast-promotion color simulation did not remove the unprotected trap piece");
    check_simulation_matches_move(pos, states, blastPromotionTrapColorMismatch,
                                  "blast-promotion plus changing-color trap state");
    states->emplace_back();
    pos.do_move(blastPromotionTrapColorMismatch, states->back());
    check(pos.piece_on(SQ_E3) == make_piece(BLACK, QUEEN),
          "committed blast-promotion color ordering lost the promoted mover");
    check(pos.piece_on(SQ_E4) == NO_PIECE,
          "committed blast-promotion color ordering disagreed with trap simulation");
    pos.undo_move(blastPromotionTrapColorMismatch);
    states->pop_back();

    set_position(pos, states, "composable-blast-immune",
                 "8/8/8/4e3/8/8/4R3/8 w - - 0 1");
    Move blastImmuneMove = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastImmuneMove);
    check(simulated.blastImmuneOccupancy & square_bb(SQ_E3),
          "moved blast-immune piece kept its immunity on the old square");
    check(simulated.occupiedAfterEffects & square_bb(SQ_E3),
          "moved blast-immune piece was removed from move simulation");
    states->emplace_back();
    pos.do_move(blastImmuneMove, states->back());
    check(pos.piece_on(SQ_E3) != NO_PIECE,
          "moved blast-immune piece was removed by committed effects");
    pos.undo_move(blastImmuneMove);
    states->pop_back();

    set_position(pos, states, "composable-rifle-morph",
                 "4k3/8/8/8/8/4p3/4R3/4K3 w - - 0 1");
    Move rifleMorph = parse_move(pos, "e2e3");
    check(pos.rifle_capture(rifleMorph) && pos.capture(rifleMorph),
          "rifle morph regression did not create a rifle capture");
    simulated = pos.simulated_move_info(rifleMorph);
    check(simulated.blastImmuneOccupancy & square_bb(SQ_E2),
          "rifle morph did not update the shooter's blast immunity");
    check(simulated.occupiedAfterEffects & square_bb(SQ_E2),
          "rifle morph shooter disappeared from move simulation");
    states->emplace_back();
    pos.do_move(rifleMorph, states->back());
    check(type_of(pos.piece_on(SQ_E2)) == QUEEN,
          "rifle shooter did not receive its configured morph");
    pos.undo_move(rifleMorph);
    states->pop_back();

    set_position(pos, states, "composable-rifle-morph-out",
                 "4k3/8/8/8/8/4p3/4Q3/4K3 w - - 0 1");
    Move rifleMorphOut = parse_move(pos, "e2e3");
    simulated = pos.simulated_move_info(rifleMorphOut);
    check(!(simulated.blastImmuneOccupancy & square_bb(SQ_E2))
          && !(simulated.occupiedAfterEffects & square_bb(SQ_E2)),
          "rifle morph out retained blast immunity in simulation");
    states->emplace_back();
    pos.do_move(rifleMorphOut, states->back());
    check(pos.piece_on(SQ_E2) == NO_PIECE,
          "rifle morph out retained blast immunity in committed effects");
    pos.undo_move(rifleMorphOut);
    states->pop_back();

    set_position(pos, states, "rifle-key-audit",
                 "4k2r/8/8/8/8/8/8/4K2R w KQkq - 0 1");
    Move rifleRook = parse_move(pos, "h1h8");
    states->emplace_back();
    pos.do_move(rifleRook, states->back());
    check(pos.piece_on(SQ_H1) == make_piece(WHITE, ROOK)
          && pos.piece_on(SQ_H8) == NO_PIECE
          && pos.can_castle(WHITE_OO)
          && !pos.can_castle(BLACK_OO),
          "rifle capture changed castling rights for the stationary shooter");
    Position rifleRookReloaded;
    StateListPtr rifleRookStates;
    set_position(rifleRookReloaded, rifleRookStates, "rifle-key-audit", pos.fen().c_str());
    check(pos.key() == rifleRookReloaded.key(),
          "rifle capture produced a key that did not match its FEN");
    pos.undo_move(rifleRook);
    states->pop_back();

    set_position(pos, states, "rifle-key-audit",
                 "4k3/8/8/8/8/3p4/4P3/4K3 w - - 0 1");
    Move riflePawn = parse_move(pos, "e2d3");
    states->emplace_back();
    pos.do_move(riflePawn, states->back());
    Position riflePawnReloaded;
    StateListPtr riflePawnStates;
    set_position(riflePawnReloaded, riflePawnStates, "rifle-key-audit", pos.fen().c_str());
    check(pos.pawn_key() == riflePawnReloaded.pawn_key()
          && pos.key() == riflePawnReloaded.key(),
          "rifle pawn capture produced inconsistent keys");
    pos.undo_move(riflePawn);
    states->pop_back();

    set_position(pos, states, "composable-ep-ghost",
                 "4k3/8/3r4/3pP3/8/8/8/4K3[F] w - d6 0 1");
    Move occupiedEp = make<EN_PASSANT>(SQ_E5, SQ_D6);
    simulated = pos.simulated_move_info(occupiedEp);
    check(!(simulated.colorOccupancy[BLACK] & square_bb(SQ_D6))
          && (simulated.colorOccupancy[WHITE] & square_bb(SQ_D6)),
          "occupied en-passant target left a ghost enemy in simulation");

    set_position(pos, states, "composable-trap-swap",
                 "4k3/8/8/8/8/8/8/4Kr2 w - - 0 1");
    check(!pos.legal(make<SWAP>(SQ_E1, SQ_F1)),
          "a swap accepted after a trap removed the moving royal");

    set_position(pos, states, "composable-blast-promotion-check",
                 "7k/8/8/8/4e2K/8/4E3/8 w - - 0 1");
    Move blastPromotionCheck = make_move(SQ_E2, SQ_E3);
    check(!pos.legal(blastPromotionCheck),
          "a blast-promoted bystander was omitted from post-move king safety");

    set_position(pos, states, "composable-wrap-trap",
                 "1r1R4 w - - 0 1");
    Move wrappedProtection = make_move(SQ_D1, SQ_E1);
    simulated = pos.simulated_move_info(wrappedProtection);
    check(simulated.removedByEffects & square_bb(SQ_B1),
          "one-rank wrapping treated a trap occupant as its own protector");

    set_position(pos, states, "composable-gated-pawn-blast",
                 "7k/8/8/8/8/8/4R3/7K w - - 0 1");
    Move gatedPawnBlast = make_gating<NORMAL>(SQ_E2, SQ_E3, PAWN, SQ_E4);
    simulated = pos.simulated_move_info(gatedPawnBlast);
    check(simulated.occupiedAfterEffects & square_bb(SQ_E4),
          "gated pawn was removed using its pre-move classification");

    set_position(pos, states, "composable-demotion-morph",
                 "4k3/8/8/8/8/8/8/2B~:P1K3 w - - 0 1");
    Move demotionMorph = make<PIECE_DEMOTION>(SQ_C1, SQ_D1);
    simulated = pos.simulated_move_info(demotionMorph);
    check(simulated.freezerOccupancy[WHITE] & square_bb(SQ_D1),
          "demotion skipped the subsequent move morph in simulation");
    const std::string demotionMorphFen = pos.fen();
    const Key demotionMorphKey = pos.key();
    states->emplace_back();
    pos.do_move(demotionMorph, states->back());
    check(type_of(pos.piece_on(SQ_D1)) == QUEEN,
          "demotion did not receive its configured move morph");
    pos.undo_move(demotionMorph);
    states->pop_back();
    check(pos.fen() == demotionMorphFen
          && pos.key() == demotionMorphKey
          && pos.piece_on(SQ_C1) == make_piece(WHITE, BISHOP)
          && pos.is_promoted(SQ_C1)
          && pos.unpromoted_piece_on(SQ_C1) == make_piece(WHITE, PAWN),
          "demotion-morph undo did not restore the promoted piece");

    set_position(pos, states, "composable-blast-surround",
                 "8/8/8/4R3/4e3/8/4E3/8 w - - 0 1");
    Move blastSurround = make_move(SQ_E2, SQ_E3);
    simulated = pos.simulated_move_info(blastSurround);
    check(simulated.blastPromotionOccupancy & square_bb(SQ_E4),
          "blast promotion candidate was lost to surround removal");
    check(!(simulated.removedByEffects & square_bb(SQ_E4)),
          "blast promotion candidate was removed after promotion simulation");
    check(simulated.occupiedAfterEffects & square_bb(SQ_E4),
          "blast promotion disagreed with surround removal in simulation");
    states->emplace_back();
    pos.do_move(blastSurround, states->back());
    check(type_of(pos.piece_on(SQ_E4)) == QUEEN,
          "blast promotion disagreed with surround removal in do_move");
    pos.undo_move(blastSurround);
    states->pop_back();

    set_position(pos, states, "composable-print-overlap",
                 "4k3/8/8/3Rr3/8/8/8/4K3[JJFFFFjjffff] w - - 0 1 wj:e4");
    std::ostringstream printed;
    printed << pos;
    check(!printed.str().empty(),
          "printing an overlapping generic freeze and jump zone failed");

    set_position(pos, states, "composable-trap-royal",
                 "4k3/8/8/8/8/8/8/4K2R w K - 0 1");
    check(!pos.legal(make<CASTLING>(SQ_E1, SQ_H1)),
          "castling onto an unprotected trap square removed the royal");
}

void gravity_legality() {
    Position pos;
    StateListPtr states;

    set_position(pos, states, "gravity-capture-forbidden",
                 "n6k/8/8/8/8/8/8/R6K w - - 0 1");
    Move forbiddenCapture = make_move(SQ_A1, SQ_A8);
    check(!pos.legal(forbiddenCapture),
          "gravity early return allowed a capture forbidden by the variant");

    set_position(pos, states, "gravity-multimove-check",
                 "4k3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    Move earlyCheck = make_move(SQ_E2, SQ_E7);
    check(pos.gives_check(earlyCheck),
          "gravity multimove fixture does not give check before gravity settles");
    check(pos.multimove_pass(pos.game_ply() + 1),
          "gravity multimove fixture is not on a non-final move");
    check(!pos.legal(earlyCheck),
          "gravity early return allowed a check on a non-final multimove");

    set_position(pos, states, "gravity-pseudoroyal-capture",
                 "4r2k/8/8/8/8/8/4N3/K7 b - - 0 1");
    Move pseudoRoyalCapture = make_move(SQ_E8, SQ_E2);
    check(!pos.legal(pseudoRoyalCapture),
          "gravity early return allowed capture of a protected pseudo-royal");

    set_position(pos, states, "gravity-castling",
                 "5r1k/8/8/8/8/8/8/4K2R w K - 0 1");
    Move castle = make<CASTLING>(SQ_E1, SQ_H1);
    check(pos.pseudo_legal(castle),
          "gravity castling fixture no longer offers kingside castling");
    check(!pos.legal(castle),
          "gravity early return allowed castling through an attacked transit square");

    set_position(pos, states, "gravity-castle-freeze",
                 "4k3/8/8/8/8/8/4p3/4K2R w K - 0 1");
    Move freezeCastle = make<CASTLING>(SQ_E1, SQ_H1);
    check(pos.pseudo_legal(freezeCastle),
          "gravity castling freeze fixture no longer offers kingside castling");
    check(!pos.legal(freezeCastle),
          "gravity castling transit check used the post-move freezer");
}

void extinction_color_settings() {
    Position pos;
    StateListPtr states;

    set_position(pos, states, "asym-extinction-audit",
                 "4k3/8/8/3p4/3Q4/8/8/4K3 w - - 0 1");
    Move capture = parse_move(pos, "d4d5");
    check(pos.see_ge(capture, VALUE_ZERO + 1),
          "SEE ignored the opponent color's losing extinction result");

    set_position(pos, states, "asym-extinction-blast-audit",
                 "4k3/8/8/3p4/3Q4/8/8/4K3 w - - 0 1");
    capture = parse_move(pos, "d4d5");
    check(pos.see_pruning_unreliable()
          && pos.see_pruning_unreliable(capture),
          "SEE pruning was not disabled for the configured opponent goal");
    check(pos.blast_see(capture) >= VALUE_KNOWN_WIN,
          "blast SEE ignored the opponent color's extinction result");
}

void locust_all() {
    Position pos;
    StateListPtr states;
    set_position(pos, states, "locust-all-audit",
                 "7k/8/8/3p4/3p4/3D4/8/K7 w - - 0 1");

    Move move = parse_move(pos, "d3d6");
    check(pos.capture(move), "locust_all move was not classified as a capture");
    check(pos.capture_square(move) == SQ_D4 && pos.captured_piece(move) == make_piece(BLACK, PAWN),
          "locust_all primary capture metadata disagreed");
    check(pos.see_ge(move, Value(150)),
          "locust_all SEE ignored the second captured hurdle");
    check(pos.jump_capture_mask(SQ_D3, SQ_D6)
          == (square_bb(SQ_D4) | square_bb(SQ_D5)),
          "locust_all full capture mask disagreed before simulation");
    SimulatedMoveInfo simulated = pos.simulated_move_info(move);
    Bitboard capturedHurdles = square_bb(SQ_D4) | square_bb(SQ_D5);
    check(simulated.captureSquare == SQ_D4,
          "locust_all simulated capture square disagreed");
    check(simulated.removedByEffects & square_bb(SQ_D5),
          "locust_all simulated removal mask missed the bycatch hurdle");
    check(!(simulated.occupiedAfterEffects & capturedHurdles),
          "locust_all simulated occupancy retained a captured hurdle");
    check(simulated.occupiedAfterEffects & square_bb(SQ_D6),
          "locust_all simulated occupancy lost the landing square");

    Key beforeKey = pos.key();
    std::string beforeFen = pos.fen();
    states->emplace_back();
    pos.do_move(move, states->back());
    check(pos.state()->captured.piece.piece == make_piece(BLACK, PAWN)
          && pos.state()->bycatchSquares == square_bb(SQ_D5),
          "locust_all capture metadata did not separate primary and bycatch captures");
    check(pos.piece_on(SQ_D4) == NO_PIECE && pos.piece_on(SQ_D5) == NO_PIECE,
          "locust_all did not remove every captured hurdle");
    Position reloaded;
    StateListPtr reloadedStates;
    set_position(reloaded, reloadedStates, "locust-all-audit", pos.fen().c_str());
    check(reloaded.key() == pos.key(), "locust_all post-move FEN changed the position key");

    pos.undo_move(move);
    states->pop_back();
    check(pos.key() == beforeKey && pos.fen() == beforeFen,
          "locust_all metadata audit failed do/undo restoration");

    set_position(pos, states, "locust-all-rifle-audit",
                 "7k/8/3p4/3p4/3p4/3D4/8/K7 w - - 0 1");
    Move rifleLocust = parse_move(pos, "d3d7");
    check(pos.rifle_capture(rifleLocust) && pos.capture(rifleLocust),
          "multi-hurdle locust rifle fixture did not produce a rifle capture");
    SimulatedMoveInfo rifleLocustInfo = pos.simulated_move_info(rifleLocust);
    Bitboard rifleHurdles = square_bb(SQ_D4) | square_bb(SQ_D5) | square_bb(SQ_D6);
    Bitboard rifleBycatch = rifleHurdles & ~square_bb(rifleLocustInfo.captureSquare);
    check((rifleLocustInfo.removedByEffects & rifleBycatch) == rifleBycatch,
          "rifle simulation removal mask missed a secondary locust victim");
    check(!(rifleLocustInfo.occupiedAfterEffects & rifleHurdles),
          "rifle simulation retained a locust victim");
    check(!(rifleLocustInfo.colorOccupancy[BLACK] & rifleHurdles),
          "rifle simulation retained a secondary locust victim in color occupancy");
    check_simulation_matches_move(pos, states, rifleLocust,
                                  "rifle locust multi-victim simulation");

    Position passivePos;
    StateListPtr passiveStates;
    set_position(passivePos, passiveStates, "locust-all-passive-order",
                 "7k/8/8/2Bn4/3p4/3D4/8/K7 w - - 0 1");
    check(passivePos.blast_pattern(SQ_D5) & square_bb(SQ_C5),
          "locust_all passive regression blast pattern was not adjacent");
    check(type_of(passivePos.piece_on(SQ_D5)) == KNIGHT
          && (passivePos.variant()->blastPassiveTypes & piece_set(KNIGHT)),
          "locust_all passive regression did not configure the burner");
    check(passivePos.simulated_move_info(parse_move(passivePos, "a1a2")).removedByEffects & square_bb(SQ_C5),
          "locust_all passive regression baseline did not blast");
    Move passiveMove = make<NORMAL>(SQ_D3, SQ_D6);
    SimulatedMoveInfo passiveInfo = passivePos.simulated_move_info(passiveMove);
    check(passiveInfo.captureSquare == SQ_D4
          && (passiveInfo.effectOccupancy & square_bb(SQ_D5)),
          "locust_all passive simulation lost the bycatch before effects");
    check(passiveInfo.removedByEffects & square_bb(SQ_D5),
          "locust_all passive simulation missed the locust hurdle");
    check(passiveInfo.removedByEffects & square_bb(SQ_C5),
          "locust_all passive simulation missed the passive blast");
    check(!(passiveInfo.occupiedAfterEffects & (square_bb(SQ_D5) | square_bb(SQ_C5))),
          "locust_all passive simulation retained an effect removal");
    passiveStates->emplace_back();
    passivePos.do_move(passiveMove, passiveStates->back());
    check(passivePos.piece_on(SQ_D5) == NO_PIECE && passivePos.piece_on(SQ_C5) == NO_PIECE,
          "locust_all passive effect result disagreed with simulation");
    passivePos.undo_move(passiveMove);
    passiveStates->pop_back();
    check_simulation_matches_move(passivePos, passiveStates, passiveMove,
                                  "locust_all passive-order simulation");

    Position riflePassivePos;
    StateListPtr riflePassiveStates;
    set_position(riflePassivePos, riflePassiveStates, "rifle-locust-passive",
                 "7k/8/3p4/2Bn4/3p4/3D4/8/K7 w - - 0 1");
    Move riflePassiveMove = parse_move(riflePassivePos, "d3d7");
    check(riflePassivePos.rifle_capture(riflePassiveMove)
          && riflePassivePos.capture(riflePassiveMove),
          "rifle locust_all passive fixture did not produce a rifle capture");
    SimulatedMoveInfo riflePassiveInfo =
        riflePassivePos.simulated_move_info(riflePassiveMove);
    check(riflePassiveInfo.removedByEffects & square_bb(SQ_C5),
          "rifle locust_all simulation missed the passive blast next to a secondary hurdle");
    check((riflePassiveInfo.removedByEffects & square_bb(SQ_D5))
          && !(riflePassiveInfo.occupiedAfterEffects & square_bb(SQ_C5))
          && !(riflePassiveInfo.occupiedAfterEffects & square_bb(SQ_D5)),
          "rifle locust_all simulation retained an effect-removed piece");
    check_simulation_matches_move(riflePassivePos, riflePassiveStates, riflePassiveMove,
                                  "rifle locust_all passive-order simulation");

    Position rifleSurroundPos;
    StateListPtr rifleSurroundStates;
    set_position(rifleSurroundPos, rifleSurroundStates, "rifle-locust-surround",
                 "7k/8/8/3p4/3p4/1PpD4/8/K7 w - - 0 1");
    Move rifleSurroundMove = parse_move(rifleSurroundPos, "d3d6");
    check(rifleSurroundPos.rifle_capture(rifleSurroundMove)
          && rifleSurroundPos.capture(rifleSurroundMove),
          "rifle locust_all surround fixture did not produce a rifle capture");
    SimulatedMoveInfo rifleSurroundInfo =
        rifleSurroundPos.simulated_move_info(rifleSurroundMove);
    check(rifleSurroundInfo.removedByEffects & square_bb(SQ_C3)
          && (rifleSurroundInfo.structuralRemoval & square_bb(SQ_C3)),
          "rifle locust_all surround capture missed its custodial victim");
    check(!(rifleSurroundInfo.occupiedAfterEffects & square_bb(SQ_C3))
          && !(rifleSurroundInfo.occupiedAfterEffects & square_bb(SQ_D4))
          && !(rifleSurroundInfo.occupiedAfterEffects & square_bb(SQ_D5)),
          "rifle locust_all surround simulation retained a removed piece");
    check_simulation_matches_move(rifleSurroundPos, rifleSurroundStates, rifleSurroundMove,
                                  "rifle locust_all surround simulation");

    Position wallPos;
    StateListPtr wallStates;
    set_position(wallPos, wallStates, "locust-all-audit",
                 "7k/8/8/3*4/3p4/3D4/8/K7 w - - 0 1");
    Move wallMove = make<NORMAL>(SQ_D3, SQ_D6);
    check(wallPos.state()->wallSquares & square_bb(SQ_D5),
          "locust_all wall regression did not configure the wall");
    check(!(wallPos.jump_capture_mask(SQ_D3, SQ_D6) & square_bb(SQ_D5)),
          "locust_all capture mask included a wall");
    check(wallPos.jump_capture_mask(SQ_D3, SQ_D6) & square_bb(SQ_D4),
          "locust_all capture mask lost the piece hurdle");
    SimulatedMoveInfo wallInfo = wallPos.simulated_move_info(wallMove);
    check((wallInfo.occupiedAfterEffects & square_bb(SQ_D5))
          && !(wallInfo.removedByEffects & square_bb(SQ_D5)),
          "locust_all simulation removed a wall hurdle");

    Position deadPos;
    StateListPtr deadStates;
    set_position(deadPos, deadStates, "locust-all-audit",
                 "7k/8/8/3^4/3p4/3D4/8/K7 w - - 0 1");
    check(!(deadPos.jump_capture_mask(SQ_D3, SQ_D6) & square_bb(SQ_D5))
          && (deadPos.jump_capture_mask(SQ_D3, SQ_D6) & square_bb(SQ_D4)),
          "locust_all capture mask included a dead square");

    Position dropPos;
    StateListPtr dropStates;
    set_position(dropPos, dropStates, "crazyhouse",
                 "7k/8/8/3p4/8/8/8/K7[P] w - - 0 1");
    Move captureDrop = make_drop(SQ_D4, PAWN, PAWN);
    dropPos.simulated_move_info(captureDrop);
    dropPos.pseudo_legal(captureDrop);
    dropPos.see_ge(captureDrop, VALUE_ZERO);

    Position checkPos;
    StateListPtr checkStates;
    set_position(checkPos, checkStates, "locust-all-audit",
                 "8/8/8/2Rp1k2/3p4/3D4/8/K7 w - - 0 1");
    check(checkPos.gives_check(make<NORMAL>(SQ_D3, SQ_D6)),
          "locust_all discovered check missed a removed bycatch hurdle");

    Position evasionPos;
    StateListPtr evasionStates;
    set_position(evasionPos, evasionStates, "locust-all-audit",
                 "3K3k/8/8/3r4/3p4/3D4/8/8 w - - 0 1");
    Move evasionMove = make<NORMAL>(SQ_D3, SQ_D6);
    check(evasionPos.evasion_checkers() & square_bb(SQ_D5),
          "locust_all evasion regression did not configure the checker");
    bool generatedEvasion = false;
    for (const auto& candidate : MoveList<EVASIONS>(evasionPos))
        generatedEvasion |= candidate == evasionMove;
    check(generatedEvasion && evasionPos.pseudo_legal(evasionMove),
          "locust_all evasion was rejected when recovered as a TT move");

    Position extinctionPos;
    StateListPtr extinctionStates;
    set_position(extinctionPos, extinctionStates, "locust-all-extinction",
                 "7k/8/8/3p4/3p4/3D4/8/K7 w - - 0 1");
    check(extinctionPos.see_ge(make<NORMAL>(SQ_D3, SQ_D6), Value(250)),
          "locust_all SEE ignored secondary extinction");

    Position atomicPos;
    StateListPtr atomicStates;
    set_position(atomicPos, atomicStates, "locust-all-atomic",
                 "7k/8/3p4/8/3p4/3D4/8/K7 w - - 0 1");
    check(atomicPos.see_ge(make<NORMAL>(SQ_D3, SQ_D7), Value(150)),
          "locust_all atomic SEE ignored secondary capture value");

    // EQUI_STOPPER look-ahead finds the second hurdle behind the landing
    // square; it must reject a friendly hurdle just like the ordinary path.
    Position equiPos;
    StateListPtr equiStates;
    set_position(equiPos, equiStates, "equi-locust-friendly",
                 "7k/8/8/P7/8/8/8/D6K w - - 0 1");
    check(equiPos.jump_capture_square(SQ_A1, SQ_A3) == SQ_NONE,
          "equi locust_last captured a friendly hurdle without self-capture");
}

void occupancy() {
    Position pos;
    StateListPtr states;

    set_position(pos, states, "chess", "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    Move move = parse_move(pos, "e1g1");
    check_simulation_matches_move(pos, states, move, "castling simulation");
    SimulatedMoveInfo info = pos.simulated_move_info(move);
    Bitboard castled = (pos.pieces() ^ square_bb(SQ_E1) ^ square_bb(SQ_H1))
                     | square_bb(SQ_G1) | square_bb(SQ_F1);
    check(info.castling && info.relocatedOccupancy == castled
          && info.occupiedAfterEffects == castled, "castling occupancy disagreed");

    set_position(pos, states, "chess", "7k/8/8/3pP3/8/8/8/K7 w - d6 0 1");
    move = parse_move(pos, "e5d6");
    info = pos.simulated_move_info(move);
    Bitboard ep = (pos.pieces() ^ square_bb(SQ_E5) ^ square_bb(SQ_D5)) | square_bb(SQ_D6);
    check(info.enPassant && info.captureSquare == SQ_D5 && info.relocatedOccupancy == ep,
          "en passant occupancy disagreed");

    set_position(pos, states, "occupancy-rifle",
                 "7k/8/8/3p4/3Q4/8/8/K7 w - - 0 1");
    info = pos.simulated_move_info(parse_move(pos, "d4d5"));
    check(info.rifle && (info.relocatedOccupancy & square_bb(SQ_D4))
          && !(info.relocatedOccupancy & square_bb(SQ_D5)), "rifle occupancy disagreed");

    set_position(pos, states, "occupancy-blast",
                 "7k/8/8/3pN3/3Q4/8/8/K7 w - - 0 1");
    info = pos.simulated_move_info(parse_move(pos, "d4d5"));
    check(info.removedByEffects & square_bb(SQ_E5), "blast occupancy disagreed");

    set_position(pos, states, "occupancy-clone", "7k/8/8/8/8/8/8/K7 w - - 0 1");
    info = pos.simulated_move_info(make<SPECIAL>(SQ_A1, SQ_A2));
    check(info.clone && (info.relocatedOccupancy & square_bb(SQ_A1))
          && (info.relocatedOccupancy & square_bb(SQ_A2)), "clone occupancy disagreed");

    set_position(pos, states, "occupancy-firstmove", "7k/8/8/8/8/8/8/4K3 w E - 0 1");
    info = pos.simulated_move_info(make<SPECIAL>(SQ_E1, SQ_F3, KNIGHT));
    Bitboard first_move = (pos.pieces() ^ square_bb(SQ_E1)) | square_bb(SQ_F3);
    check(!info.stationary && info.relocatedOccupancy == first_move,
          "first-move special was treated as stationary");

    set_position(pos, states, "pairedpawns", "8/8/8/8/8/8/8/8[PPpp] w - - 0 1");
    info = pos.simulated_move_info(parse_move(pos, "P@a2,h2"));
    check(info.paired && info.secondarySquare == SQ_H2
          && info.effectOccupancy == (square_bb(SQ_A2) | square_bb(SQ_H2)),
          "paired placement occupancy disagreed");

    set_position(pos, states, "occupancy-gating",
                 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQK1NR[HEhe] w KQBCDFGkqbcdfg - 0 1");
    info = pos.simulated_move_info(make_gating<NORMAL>(SQ_B1, SQ_A3, KNIGHT, SQ_B1));
    check(is_gating(make_gating<NORMAL>(SQ_B1, SQ_A3, KNIGHT, SQ_B1))
          && info.gatingSquare == SQ_B1 && (info.placementOccupancy & square_bb(SQ_B1))
          && (info.placementOccupancy & square_bb(SQ_A3)), "gating occupancy disagreed");

    set_position(pos, states, "occupancy-gating-blast",
                 "7k/8/8/8/8/8/8/R3K3[N] w A - 0 1");
    info = pos.simulated_move_info(make_gating<NORMAL>(SQ_A1, SQ_A2, KNIGHT, SQ_A1));
    check((info.effectOccupancy & square_bb(SQ_A1))
          && (info.removedByEffects & square_bb(SQ_A1))
          && !(info.occupiedAfterEffects & square_bb(SQ_A1)),
          "gating effects occupancy disagreed");

    set_position(pos, states, "occupancy-passive-order",
                 "8/8/8/3pnB2/3R4/8/8/8 w - - 0 1");
    info = pos.simulated_move_info(make<NORMAL>(SQ_D4, SQ_D5));
    check((info.removedByEffects & square_bb(SQ_E5))
          && !(info.removedByEffects & square_bb(SQ_F5)), "passive effect ordering disagreed");

    set_position(pos, states, "occupancy-clone-effects",
                 "8/8/8/8/3N4/2b5/8/8 w - - 0 1");
    info = pos.simulated_move_info(make<SPECIAL>(SQ_D4, SQ_F5));
    check(info.clone && (info.removedByEffects & square_bb(SQ_C3)),
          "clone effect ordering disagreed");

    set_position(pos, states, "occupancy-wall", "8/8/8/8/8/8/8/8 w - - 0 1");
    move = make_gating<SPECIAL>(SQ_A1, SQ_A1, NO_PIECE_TYPE, SQ_A1);
    info = pos.simulated_move_info(move);
    check(is_gating(move) && info.gatingSquare == SQ_A1
          && (info.addedPlacements & square_bb(SQ_A1)) && !info.effectOccupancy
          && (info.placementOccupancy & square_bb(SQ_A1)), "wall occupancy disagreed");

    set_position(pos, states, "chess", "r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1");
    Position::SimulatedMoveGuard guard(pos, parse_move(pos, "e1g1"));
    Bitboard occupied = (pos.pieces() ^ square_bb(SQ_E1) ^ square_bb(SQ_H1))
                      | square_bb(SQ_G1) | square_bb(SQ_F1);
    check(pos.piece_at(SQ_G1, occupied) == make_piece(WHITE, KING)
          && pos.piece_at(SQ_F1, occupied) == make_piece(WHITE, ROOK)
          && pos.piece_at(SQ_E1, occupied) == NO_PIECE
          && pos.piece_at(SQ_H1, occupied) == NO_PIECE,
          "piece_at disagreed during simulated castling");

    StateInfo* state = pos.state();
    state->wallSquares = square_bb(SQ_E4);
    state->deadSquares = square_bb(SQ_D4);
    occupied = pos.pieces() | square_bb(SQ_E4) | square_bb(SQ_D4) | square_bb(SQ_C4);
    check(pos.piece_at(SQ_E4, occupied) == NO_PIECE
          && pos.piece_at(SQ_D4, occupied) == NO_PIECE
          && pos.piece_at(SQ_C4, occupied) == NO_PIECE,
          "piece_at exposed synthetic occupancy");
}

void state() {
    Position pos;
    StateListPtr states;

    set_position(pos, states, "immortal-snail",
                 variants.get("immortal-snail")->startFen.c_str());
    const Key autoInitialKey = pos.key();
    const char* autoMoves[] = {
      "e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "a4b5", "a5b4"
    };
    Move autoMoveHistory[8];
    for (int ply = 0; ply < 8; ++ply)
    {
        Move autoMove = parse_move(pos, autoMoves[ply]);
        autoMoveHistory[ply] = autoMove;
        states->emplace_back();
        pos.do_move(autoMove, states->back());
        const Color mover = Color(ply & 1);
        check(pos.state()->autoMoveCount[mover] == ((ply / 2 + 1) % 4),
              "automatic-movement phase did not wrap after the forced turn");
        check(pos.state()->autoMoveCount[~mover] <= 3,
              "inactive automatic-movement phase escaped its configured range");
    }
    for (int ply = 7; ply >= 0; --ply)
        pos.undo_move(autoMoveHistory[ply]);
    check(pos.key() == autoInitialKey
          && pos.state()->autoMoveCount[WHITE] == 0
          && pos.state()->autoMoveCount[BLACK] == 0,
          "automatic-movement phase or key was not restored by undo");

    set_position(pos, states, "automove-repetition",
                 variants.get("automove-repetition")->startFen.c_str());
    const char* autoRepetitionMoves[] = {
      "e1f1", "e8f8", "f1f2", "f8f7", "f2e1", "f7e8", "0000", "0000",
      "e1f1", "e8f8", "f1f2", "f8f7", "f2e1", "f7e8", "0000", "0000",
      "e1f1", "e8f8", "f1f2", "f8f7", "f2e1", "f7e8", "0000", "0000"
    };
    for (int i = 0; i < int(std::size(autoRepetitionMoves)); ++i)
    {
        const char* notation = autoRepetitionMoves[i];
        Move move = parse_move(pos, notation);
        check(pos.legal(move), std::string("automatic-movement repetition move is illegal: ") + notation);
        states->emplace_back();
        pos.do_move(move, states->back());
    }
    check(pos.state()->repetition < 0,
          "automatic-movement threefold repetition was not recorded");
    Value autoRepetitionResult = VALUE_NONE;
    check(pos.is_optional_game_end(autoRepetitionResult) && autoRepetitionResult == VALUE_DRAW,
          "automatic-movement threefold repetition was not adjudicated as a draw");

    // A repetition needs the whole position, reserves included. White drops two
    // knights and Black captures both, so the final board is the start board
    // with the rook one square along while the hands have swapped sides. Both
    // positions differ by a single reversible move, which is what the cuckoo
    // lookup keys on, but the position itself never repeats.
    set_position(pos, states, "crazyhouse", "3kq3/8/8/8/8/8/8/1K5R[NN] w - - 0 1");
    for (const char* notation : {"N@e5", "e8e5", "N@e8", "e5e8", "h1h2" })
    {
        Move repeated = parse_move(pos, notation);
        check(pos.legal(repeated), std::string("reserve-cycle move is illegal: ") + notation);
        states->emplace_back();
        pos.do_move(repeated, states->back());
    }
    check(!pos.has_game_cycle(20),
          "hand-only change was reported as a repetition cycle");

    // Control: the same shuffle without the captures does repeat.
    set_position(pos, states, "crazyhouse", "3kq3/8/8/8/8/8/8/1K5R[] w - - 0 1");
    for (const char* notation : {"h1h2", "d8c8", "h2h1", "c8d8" })
    {
        Move repeated = parse_move(pos, notation);
        check(pos.legal(repeated), std::string("control cycle move is illegal: ") + notation);
        states->emplace_back();
        pos.do_move(repeated, states->back());
    }
    check(pos.has_game_cycle(20), "genuine repetition cycle was not detected");

    // A cycle only helps when the next occurrence still draws and the shuttle
    // move cannot be forced away, so the rule guards must decline the claim
    // even where a genuine shuttle exists.
    struct GuardCase { const char* variant; const char* fen; const char* moves[4]; };
    const GuardCase guardCases[] = {
      {"coffeehouse", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 0 1",
       {"g1f3", "g8f6", "f3g1", "f6g8"}},
      {"madrasi", "4k3/8/8/8/8/8/8/4K2R w - - 0 1", {"h1h2", "e8d8", "h2h1", "d8e8"}}
    };
    for (const GuardCase& c : guardCases)
    {
        Position guarded;
        StateListPtr guardedStates;
        set_position(guarded, guardedStates, c.variant, c.fen);
        for (const char* notation : c.moves)
        {
            Move shuttle = parse_move(guarded, notation);
            check(guarded.legal(shuttle), std::string(c.variant) + " shuttle move is illegal: " + notation);
            guardedStates->emplace_back();
            guarded.do_move(shuttle, guardedStates->back());
        }
        check(!guarded.has_game_cycle(20),
              std::string(c.variant) + " still claims a repetition cycle under a rule guard");
    }

    // Search checks a decisive immediate game end before the prospective
    // repetition cutoff. This position reaches a decisive flag loss while a
    // cuckoo cycle is still available; chess's immediate 75-move draw must
    // remain on the draw-scoring cycle path instead.
    set_position(pos, states, "cycle-immediate-guard",
                 "3k4/8/8/8/8/8/8/K5R1 w - - 0 1");
    for (const char* notation : {"g1g2", "d8e8", "g2g1", "e8d8", "g1g8"})
    {
        Move cycleMove = parse_move(pos, notation);
        check(pos.legal(cycleMove), std::string("cycle guard move is illegal: ") + notation);
        states->emplace_back();
        pos.do_move(cycleMove, states->back());
    }
    Value guardResult = VALUE_NONE;
    check(pos.has_game_cycle(6), "cycle guard fixture did not expose a game cycle");
    check(pos.is_immediate_game_end(guardResult, 6) && guardResult != VALUE_DRAW,
          "cycle guard fixture did not expose a decisive immediate game end");

    set_position(pos, states, "chess", "8/8/8/8/8/8/4K3/7k w - - 150 1");
    Value drawResult = VALUE_NONE;
    check(pos.is_immediate_game_end(drawResult, 6) && drawResult == VALUE_DRAW,
          "chess immediate 75-move adjudication is no longer a draw");

    set_position(pos, states, "atomic",
                 "4k3/8/8/8/8/8/1p6/R3K3 b - - 0 1");
    Move move = parse_move(pos, "b2a1q");
    std::string beforeFen = pos.fen();
    Key beforeKey = pos.key();
    states->emplace_back();
    pos.do_move(move, states->back());
    check(pos.state()->bycatchSquares & square_bb(SQ_A1),
          "Atomic promotion blast did not record the promoted mover");
    check(pos.state()->bycatchPieces[SQ_A1].piece() == make_piece(BLACK, QUEEN)
          && pos.state()->bycatchPieces[SQ_A1].promoted()
          && pos.state()->bycatchPieces[SQ_A1].unpromoted() == make_piece(BLACK, PAWN),
          "Atomic promotion blast lost the exact promoted mover state");
    pos.undo_move(move);
    states->pop_back();
    check(pos.fen() == beforeFen && pos.key() == beforeKey,
          "Atomic promotion blast undo mismatch");

    set_position(pos, states, "atomic",
                 "4k3/8/8/8/8/8/1r6/N~:PR2K3 b - - 0 1");
    check(pos.is_promoted(SQ_A1)
          && pos.unpromoted_piece_on(SQ_A1) == make_piece(WHITE, PAWN),
          "Atomic bycatch regression did not load a promoted bystander");
    move = parse_move(pos, "b2b1");
    beforeFen = pos.fen();
    beforeKey = pos.key();
    states->emplace_back();
    pos.do_move(move, states->back());
    check(pos.state()->bycatchPieces[SQ_A1].piece() == make_piece(WHITE, KNIGHT)
          && pos.state()->bycatchPieces[SQ_A1].promoted()
          && pos.state()->bycatchPieces[SQ_A1].unpromoted() == make_piece(WHITE, PAWN),
          "Atomic blast lost an underpromoted bystander's exact state");
    pos.undo_move(move);
    states->pop_back();
    check(pos.fen() == beforeFen && pos.key() == beforeKey
          && pos.piece_on(SQ_A1) == make_piece(WHITE, KNIGHT)
          && pos.is_promoted(SQ_A1)
          && pos.unpromoted_piece_on(SQ_A1) == make_piece(WHITE, PAWN),
          "Atomic underpromoted bystander undo mismatch");

    set_position(pos, states, "pairedpawns", "8/8/8/8/8/8/8/8[PPpp] w - - 0 1");
    move = parse_move(pos, "P@a2,h2");
    states->emplace_back();
    pos.do_move(move, states->back());
    Key expected = Zobrist::noPawns;
    for (Bitboard b = pos.pieces(); b;) {
        Square square = pop_lsb(b);
        Piece piece = pos.piece_on(square);
        if (type_of(piece) == PAWN)
            expected ^= Zobrist::psq[piece][square];
    }
    check(expected == pos.state()->pawnKey, "paired drop pawn key mismatch");
    pos.undo_move(move);
    states->pop_back();
    expected = Zobrist::noPawns;
    for (Bitboard b = pos.pieces(); b;) {
        Square square = pop_lsb(b);
        Piece piece = pos.piece_on(square);
        if (type_of(piece) == PAWN)
            expected ^= Zobrist::psq[piece][square];
    }
    check(expected == pos.state()->pawnKey, "paired drop undo pawn key mismatch");

    set_position(pos, states, "dos-laser-chess",
                 "r(1)s(0)b(2)q(2)kls(0)b(2)r(1)/d(2)m(0)d(2)m(2)pm(3)d(2)m(1)d(2)/9/9/9/9/9/D(0)M(3)D(0)M(1)PM(0)D(0)M(2)D(0)/R(1)B(0)S(0)LKQ(0)B(0)S(0)R(1) w - - 0 1");
    move = parse_move(pos, "b2b3:1b3");
    beforeKey = pos.key();
    states->emplace_back();
    pos.do_move(move, states->back());
    Position recomputed;
    StateListPtr recomputedStates;
    set_position(recomputed, recomputedStates, "dos-laser-chess", pos.fen().c_str());
    check(pos.key() == recomputed.key()
          && pos.state()->materialKey == recomputed.state()->materialKey,
          "DOS laser key or material key mismatch after gating move");
    pos.undo_move(move);
    states->pop_back();
    check(pos.key() == beforeKey, "DOS laser key mismatch after undo");

    struct Case { const char* variant; const char* fen; const char* move; };
    const Case cases[] = {
      {"khet1", "9k/10/10/10/10/10/OO8/9K w - - 0 1", "a2b2+"},
      {"khet1", "9k/10/10/10/10/10/1T8/9K w - - 0 1", "b2c3-"},
      {"pawn-stack", "8/8/8/8/8/8/PP6/8 w - - 0 1", "a2b2+"},
      {"pawn-stack", "8/8/8/8/8/8/1A6/8 w - - 0 1", "b2c3-"},
      {"khet1", "9k/10/10/10/3p6/2S(0)5/10/9K w - - 0 1", "c3d4s"},
      {"dos-laser-chess", "9/9/9/9/9/9/5k3/9/K4L(0)3 w - - 0 1", "f1f1f"},
      {"dos-laser-chess", "8k/9/9/9/9/9/5~Q(0)3/9/K4L(0)3 w - - 0 1", "f1f1f"},
      {"dos-laser-chess", "r(1)s(0)b(2)q(2)kls(0)b(2)r(1)/d(2)m(0)d(2)m(2)pm(3)d(2)m(1)d(2)/9/9/9/9/9/D(0)M(3)D(0)M(1)PM(0)D(0)M(2)D(0)/R(1)B(0)S(0)LKQ(0)B(0)S(0)R(1) w - - 0 1", "e2e3:1d1"},
      {"dos-laser-chess", "k8/9/9/9/5R(1)3/3M(0)5/9/9/K4L(0)3 w - - 0 1", "d4d5:2f5"},
      {"dos-laser-chess", "k8/9/9/9/9/3M(0)5/9/9/K4L(0)3 w - - 0 1", "d4d5:1d5"},
      {"dos-laser-chess", "k8/9/9/9/3m(0)5/3M(0)5/9/9/K4L(0)3 w - - 0 1", "d4d5:1d5"},
      {"dos-laser-chess", "8k/M(0)8/9/9/9/9/9/9/K4L(0)3 w - - 0 1", "a8a9q:2"}
    };
    for (const Case& test : cases) {
        set_position(pos, states, test.variant, test.fen);
        std::string beforeFen = pos.fen();
        Key beforeKey = pos.key();
        Key beforeMaterial = pos.state()->materialKey;
        Key beforePawn = pos.state()->pawnKey;
        Move compound = parse_move(pos, test.move);
        check(pos.pseudo_legal(compound) && pos.legal(compound),
              std::string("compound laser move is not legal: ") + test.move);
        for (int cycle = 0; cycle < 3; ++cycle) {
            states->emplace_back();
            pos.do_move(compound, states->back());
            Position expectedPos;
            StateListPtr expectedStates;
            set_position(expectedPos, expectedStates, test.variant, pos.fen().c_str());
            check(pos.key() == expectedPos.key()
                  && pos.state()->materialKey == expectedPos.state()->materialKey
                  && pos.state()->pawnKey == expectedPos.state()->pawnKey,
                  std::string("compound move state mismatch: ") + test.move);
            pos.undo_move(compound);
            states->pop_back();
            check(pos.fen() == beforeFen && pos.key() == beforeKey
                  && pos.state()->materialKey == beforeMaterial
                  && pos.state()->pawnKey == beforePawn,
                  std::string("compound move undo mismatch: ") + test.move);
        }
    }

    // pieces() includes wall squares, but apply_gravity() only snapshots real
    // pieces. Tracking walls in gravity.occupied made undo restore stale
    // entries onto them.
    set_position(pos, states, "gravity-wall-test",
                 "8/8/8/8/8/8/8/2P*1^[] w - - 0 1");
    Move gravityMove = parse_move(pos, "P@a2");
    check(pos.legal(gravityMove), "gravity/wall probe drop was illegal");
    states->emplace_back();
    pos.do_move(gravityMove, states->back());
    check(!(pos.state()->gravity.occupied & square_bb(SQ_D1)),
          "gravity snapshot tracked a wall square");
    pos.undo_move(gravityMove);
    states->pop_back();
    check(pos.piece_on(SQ_D1) == NO_PIECE,
          "gravity undo spawned a piece onto a wall square");

    const std::string prevVariant = std::string(Options["UCI_Variant"]);
    const int prevHash = int(Options["Hash"]);
    const bool prevPonder = bool(Options["Ponder"]);

    Options["UCI_Variant"] = std::string("CHESS");
    check(std::string(Options["UCI_Variant"]) == "chess",
          "case-insensitive combo option assignment did not normalize to canonical value");

    Options["UCI_Variant"] = "CHESS";
    check(std::string(Options["UCI_Variant"]) == "chess",
          "const char* option assignment did not normalize combo value");
    check(Options["UCI_Variant"].get_type() == "combo",
          "const char* option assignment overwrote combo type");

    Options["Hash"] = 32;
    check(Options["Hash"].get_type() == "spin" && int(Options["Hash"]) == 32,
          "int option assignment corrupted spin option type or value");

    Options["Ponder"] = true;
    check(Options["Ponder"].get_type() == "check" && bool(Options["Ponder"]),
          "bool(true) option assignment corrupted check option");
    Options["Ponder"] = false;
    check(Options["Ponder"].get_type() == "check" && !bool(Options["Ponder"]),
          "bool(false) option assignment corrupted check option");

    Options["Hash"] = prevHash;
    Options["Ponder"] = prevPonder;
    Options["UCI_Variant"] = prevVariant;
}

void royal() {
    Position pinnedCheckless;
    StateListPtr pinnedChecklessStates;
    set_position(pinnedCheckless, pinnedChecklessStates, "checkless",
                 "k3r3/8/8/8/8/8/4R3/4K3 w - - 0 1");
    const Move pinnedCheck = make<NORMAL>(SQ_E2, SQ_A2);
    check(pinnedCheckless.gives_check(pinnedCheck),
          "mate-only pinned-check fixture does not give check");
    check(!pinnedCheckless.legal(pinnedCheck),
          "mate-only check probe accepted a pinned move that leaves the royal attacked");

    struct Case { const char* variant; const char* fen; };
    const Case cases[] = {
      {"khet1", "9k/10/10/10/10/10/OO8/9K w - - 0 1"},
      {"dos-laser-chess", "r(1)s(0)b(2)q(2)kls(0)b(2)r(1)/d(2)m(0)d(2)m(2)pm(3)d(2)m(1)d(2)/9/9/9/9/9/D(0)M(3)D(0)M(1)PM(0)D(0)M(2)D(0)/R(1)B(0)S(0)LKQ(0)B(0)S(0)R(1) w - - 0 1"},
      {"dos-laser-chess", "9/9/9/9/9/9/5k3/9/K4L(0)3 w - - 0 1"}
    };
    for (const Case& test : cases) {
        Position pos;
        StateListPtr states;
        set_position(pos, states, test.variant, test.fen);
        for (const auto& move : MoveList<QUIET_CHECKS>(pos))
            check(pos.gives_check(move), std::string("non-checking quiet move in ") + test.variant);
        if (std::string(test.fen) == "9/9/9/9/9/9/5k3/9/K4L(0)3 w - - 0 1")
            check(MoveList<QUIET_CHECKS>(pos).contains(parse_move(pos, "f1f1f")),
                  "royal-destroying laser fire missing from quiet checks");
    }

    {
        Position pos;
        StateListPtr states;
        Value result = VALUE_NONE;
        set_position(pos, states, "royal-blast-extinction",
                     "4k3/4p3/8/8/8/8/8/K3R3 w - - 0 1");
        Move blastKill = parse_move(pos, "e1e7");
        check(pos.legal(blastKill), "blast capture adjacent to enemy king should be legal");
        states->emplace_back();
        pos.do_move(blastKill, states->back());
        check(pos.is_immediate_game_end(result, 0) && result == VALUE_MATE,
              "non-laser blast king destruction did not honor extinctionValue = win");
    }

    {
        // A child variant that does not redefine laser_<piece> must inherit the
        // parent's per-orientation optics. dos-laser-chess-1994 redefines no
        // laser_* key, so its ruin has to react exactly like its parent's.
        auto fire_fen = [](const char* variant) {
            Position p;
            StateListPtr s;
            set_position(p, s, variant, "r(2)3k4/9/9/9/L(0)8/9/9/9/4K4 w - - 0 1");
            s->emplace_back();
            p.do_move(parse_move(p, "a5a5f"), s->back());
            return p.fen();
        };
        check(fire_fen("dos-laser-chess") == fire_fen("dos-laser-chess-1994"),
              "child variant did not inherit the parent's laser orientation optics");
    }

    {
        // A destroyed castling rook loses its right and the kill makes the
        // move irreversible; the do_move() castling block only knows the
        // mover's own squares, so fire_laser() has to apply both.
        Position lasered;
        StateListPtr laseredStates;
        set_position(lasered, laseredStates, "dos-laser-chess-1994",
                     "4k4/9/9/9/L(2)8/9/9/9/R3K4 w Q - 0 1");
        check(lasered.castling_rights(WHITE) == WHITE_OOO, "laser fixture lacks the queenside right");
        laseredStates->emplace_back();
        lasered.do_move(parse_move(lasered, "a5a5f"), laseredStates->back());
        check(lasered.piece_on(SQ_A1) == NO_PIECE, "laser fire did not destroy the a1 rook");
        check(!(lasered.castling_rights(WHITE) & WHITE_OOO),
              "destroyed castling rook left the queenside right set");
        check(lasered.rule50_count() == 0, "laser kill did not reset rule50");
        check(lasered.pos_is_ok(), "laser kill left the position inconsistent");
    }
    {
        // No shipped laser variant captures to hand, so derive one: a laser
        // kill must enter the hand through the same add_capture_transfer()
        // path that undo_move() unwinds, otherwise the counts underflow.
        Variant* handVariant = new Variant(*variants.get("dos-laser-chess-1994"));
        handVariant->name = "laser-hand-probe";
        handVariant->captureType = HAND;
        handVariant->pieceDrops = true;
        handVariant->conclude();
        variants.emplace(handVariant->name, handVariant);

        Position hand;
        StateListPtr handStates;
        set_position(hand, handStates, "laser-hand-probe",
                     "r3k4/9/9/9/L(0)8/9/9/9/4K4 w q - 0 1");
        const Key handKey = hand.key();
        check(hand.count_in_hand(WHITE, ROOK) == 0, "laser hand fixture starts with a rook in hand");
        check(hand.castling_rights(BLACK) == BLACK_OOO, "laser hand fixture lacks Black's queenside right");

        Move beam = parse_move(hand, "a5a5f");
        StateInfo handNext;
        hand.do_move(beam, handNext);
        // The fixture only runs on large-board engines, but this file is also
        // compiled for 8x8, where SQ_A9 does not exist: check the piece type
        // instead of naming the square.
        check(hand.pieces(BLACK, ROOK) == Bitboard(0), "laser fire did not destroy the a9 rook");
        check(hand.pieces(BLACK) == hand.pieces(BLACK, KING), "laser fire left more than the black king");
        check(hand.count_in_hand(WHITE, ROOK) == 1,
              "laser kill did not transfer the captured rook into the capturing side's hand");
        check(!(hand.castling_rights(BLACK) & BLACK_OOO),
              "destroyed castling rook left Black's queenside right set");
        check(hand.pos_is_ok(), "laser hand transfer left the position inconsistent");

        hand.undo_move(beam);
        check(hand.pos_is_ok(), "undo_move() of a laser hand transfer left the position inconsistent");
        check(hand.count_in_hand(WHITE, ROOK) == 0,
              "undo_move() did not remove the transferred rook from the hand");
        check(hand.key() == handKey, "undo_move() of a laser hand transfer did not restore the key");
    }

    {
        // Rotating a rook in place, here appended to another piece's move,
        // does not forfeit its castling right: only moving the piece does.
        Position rotated;
        StateListPtr rotatedStates;
        set_position(rotated, rotatedStates, "dos-laser-chess-1994",
                     "4k4/9/9/9/9/9/2D6/9/R3K4 w Q - 0 1");
        Move spin = parse_move(rotated, "c3c4:1a1");
        check(rotated.legal(spin), "rotation fixture move is illegal");
        rotatedStates->emplace_back();
        rotated.do_move(spin, rotatedStates->back());
        check(rotated.castling_rights(WHITE) & WHITE_OOO,
              "rotating a rook in place forfeited its castling right");
    }

    {
        Position pos;
        StateListPtr states;
        Value result = VALUE_NONE;
        set_position(pos, states, "dos-laser-chess",
                     "9/9/9/9/9/9/5k3/9/K4L(0)3 w - - 0 1");
        Move laserKill = parse_move(pos, "f1f1f");
        check(pos.legal(laserKill), "laser fire move should be legal");
        states->emplace_back();
        pos.do_move(laserKill, states->back());
        check(pos.is_immediate_game_end(result, 0) && result == mated_in(0),
              "laser royal destruction did not adjudicate immediate loss");
    }

    {
        Position pos;
        StateListPtr states;
        set_position(pos, states, "royal-moa-check",
                     "8/8/8/8/2a5/8/P7/K6k b - - 0 1");
        check(!(pos.check_squares(CUSTOM_PIECE_1) & square_bb(SQ_B3)),
              "diagfirst custom lame piece retained blocked reverse-path check square");
        check(bool(pos.check_squares(CUSTOM_PIECE_1) & square_bb(SQ_C2)),
              "diagfirst custom lame piece missed unblocked forward check square");
    }
}

void adjudication() {
    auto expect_nonterminal = [](Position& pos, const char* label) {
        Value result = VALUE_NONE;
        check(!pos.is_immediate_game_end(result) && !pos.is_optional_game_end(result),
              std::string("unexpected game end in ") + label);
    };

    Position pos;
    StateListPtr states;
    Value result = VALUE_NONE;

    Variant pushing;
    pushing.connectN = 3;
    pushing.pushingStrength[ROOK] = 1;
    pushing.conclude();
    check(pushing.hasPushing && !pushing.simpleSimulationBase && !pushing.simpleLegality
          && !pushing.connectionMoverOnly,
          "conclude did not derive active pushing and connection flags");
    pushing.conclude();
    check(pushing.hasPushing && !pushing.simpleSimulationBase && !pushing.simpleLegality
          && !pushing.connectionMoverOnly,
          "repeated conclude changed active pushing flags");
    pushing.pushingStrength[ROOK] = 0;
    pushing.conclude();
    check(!pushing.hasPushing && pushing.simpleSimulationBase && pushing.simpleLegality
          && pushing.connectionMoverOnly,
          "conclude did not clear pushing flags after strength was removed");
    pushing.pieceTypes = piece_set(PAWN);
    pushing.pushingStrength[QUEEN] = 1;
    pushing.hasPushing = true; // Simulate the parser's former all-piece derivation.
    pushing.conclude();
    check(!pushing.hasPushing && pushing.connectionMoverOnly,
          "inactive piece strength incorrectly enabled pushing behavior");

    // Pulling is derived for the lazy-evaluation flags but was missing from
    // simpleLegality, so a chess-piece variant with pull strength still took
    // the short-cut attack/legality path.
    Variant pulling;
    pulling.pullingStrength[ROOK] = 1;
    pulling.conclude();
    check(!pulling.simpleLegality,
          "conclude did not clear simpleLegality for a pulling variant");
    pulling.pullingStrength[ROOK] = 0;
    pulling.conclude();
    check(pulling.simpleLegality,
          "conclude did not restore simpleLegality after pull strength was removed");

    // A per-color bool override must take precedence over a global piece-set
    // setting in both overloads, as it already did in the no-argument form.
    Variant selfCap = *variants.get("chess");
    selfCap.selfCaptureTypes = piece_set(ROOK);
    selfCap.selfCapture.set_color(WHITE, true);
    selfCap.selfCapture.set_color(BLACK, false);
    UCI::init_variant(&selfCap);
    states = StateListPtr(new std::deque<StateInfo>(1));
    pos.set(&selfCap, "4k3/8/8/8/8/8/8/R3K3 w - - 0 1", false, &states->back(), nullptr);
    check(pos.self_capture() && pos.self_capture(KNIGHT) && pos.self_capture(ROOK),
          "white selfCapture override was ignored by the piece-type query");
    states = StateListPtr(new std::deque<StateInfo>(1));
    pos.set(&selfCap, "4k3/8/8/8/8/8/8/R3K3 b - - 0 1", false, &states->back(), nullptr);
    check(!pos.self_capture() && !pos.self_capture(ROOK),
          "black selfCapture override was ignored by the piece-type query");

    // Per-color selfCapture / selfCaptureTypes overrides must clear simpleLegality.
    Variant selfCapWhite = *variants.get("chess");
    selfCapWhite.selfCapture.set_color(WHITE, true);
    selfCapWhite.conclude();
    check(!selfCapWhite.simpleLegality,
          "conclude did not clear simpleLegality for per-color selfCaptureWhite");
    Variant selfCapTypesWhite = *variants.get("chess");
    selfCapTypesWhite.selfCaptureTypes.set_color(WHITE, piece_set(ROOK));
    selfCapTypesWhite.conclude();
    check(!selfCapTypesWhite.simpleLegality,
          "conclude did not clear simpleLegality for per-color selfCaptureTypesWhite");
    {
        VariantMap localVariants;
        localVariants.init();
        std::istringstream ini(
            "[selfcap-white-only:chess]\n"
            "selfCaptureWhite = true\n");
        localVariants.parse_istream<true>(ini);
        const Variant* v = localVariants.get("selfcap-white-only");
        check(v != nullptr && !v->simpleLegality,
              "parsed selfCaptureWhite variant unexpectedly kept simpleLegality");
        UCI::init_variant(v);
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(v, "4k2r/8/8/8/8/8/8/R3K3 w - - 0 1", false, &states->back(), nullptr);
        check(!MoveList<LEGAL>(pos).contains(make_move(SQ_A1, SQ_E1)),
              "white was allowed to self-capture royal");
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(v, "4k2r/8/8/8/8/8/R7/R3K3 w - - 0 1", false, &states->back(), nullptr);
        Move wSelfRook = parse_move(pos, "a1a2");
        check(wSelfRook != MOVE_NONE && pos.legal(wSelfRook),
              "white selfCaptureWhite rook self-capture was rejected");
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(v, "4k2r/7r/8/8/8/8/8/R3K3 b - - 0 1", false, &states->back(), nullptr);
        check(!MoveList<LEGAL>(pos).contains(make_move(SQ_H8, SQ_H7)),
              "black was allowed to self-capture under selfCaptureWhite = true");
    }
    {
        VariantMap localVariants;
        localVariants.init();
        std::istringstream ini(
            "[selfcap-types-white:chess]\n"
            "selfCaptureTypesWhite = r\n"
            "[nfold-white-win:chess]\n"
            "nFoldRule = 3\n"
            "nFoldValueWhite = win\n");
        localVariants.parse_istream<true>(ini);

        const Variant* vst = localVariants.get("selfcap-types-white");
        check(vst != nullptr && !vst->simpleLegality,
              "parsed selfCaptureTypesWhite variant unexpectedly kept simpleLegality");
        UCI::init_variant(vst);
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(vst, "4k2r/8/8/8/8/8/R7/RB2K3 w - - 0 1", false, &states->back(), nullptr);
        Move wRookSelf = parse_move(pos, "a1a2");
        check(wRookSelf != MOVE_NONE && pos.legal(wRookSelf),
              "white rook self-capture under selfCaptureTypesWhite = r was rejected");
        check(!MoveList<LEGAL>(pos).contains(make_move(SQ_B1, SQ_A2)),
              "white bishop was allowed to self-capture under selfCaptureTypesWhite = r");
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(vst, "4k2r/7r/8/8/8/8/8/R3K3 b - - 0 1", false, &states->back(), nullptr);
        check(!MoveList<LEGAL>(pos).contains(make_move(SQ_H8, SQ_H7)),
              "black rook was allowed to self-capture under selfCaptureTypesWhite = r");

        const Variant* vnf = localVariants.get("nfold-white-win");
        check(vnf != nullptr, "failed to parse nfold-white-win variant");
        UCI::init_variant(vnf);
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(vnf, "4k3/8/8/8/8/8/8/4K3 w - - 0 1", false, &states->back(), nullptr);
        check(!has_insufficient_material(WHITE, pos) && !has_insufficient_material(BLACK, pos),
              "per-color nFoldValueWhite = win did not suppress insufficient material");

        const Variant* vchess = variants.get("chess");
        UCI::init_variant(vchess);
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(vchess, "4k3/8/8/8/8/8/8/4K3 w - - 0 1", false, &states->back(), nullptr);
        check(has_insufficient_material(WHITE, pos) && has_insufficient_material(BLACK, pos),
              "chess bare kings unexpectedly lost insufficient material");
    }

    set_position(pos, states, "push-connect",
                 "6/6/6/Rr1rr1/6 w - - 0 1");
    check(!variants.get("push-connect")->connectionMoverOnly,
          "pushing connection variant incorrectly uses mover-only adjudication");
    Move push = parse_move(pos, "a2b2");
    check(pos.legal(push), "push completing the opponent's connection is illegal");
    states->emplace_back();
    pos.do_move(push, states->back());
    check(pos.piece_on(SQ_C2) == make_piece(BLACK, ROOK)
          && pos.piece_on(SQ_D2) == make_piece(BLACK, ROOK)
          && pos.piece_on(SQ_E2) == make_piece(BLACK, ROOK),
          "push did not move the opponent's pieces into a connection");
    check(pos.is_immediate_game_end(result) && result > VALUE_ZERO,
          "push completing the opponent's connection was not awarded to that opponent");

    set_position(pos, states, "snort", "8/8/8/7p/7P/8/8/8 w - - 0 1");
    expect_nonterminal(pos, "snort start position");
    check(!has_insufficient_material(WHITE, pos) && !has_insufficient_material(BLACK, pos),
          "snort enclosing-drop material was misclassified");

    set_position(pos, states, "brandub", "7/7/3r3/2r1r2/3R3/7/7 w - - 0 1");
    check(pos.is_immediate_game_end(result) && result < VALUE_ZERO,
          "brandub missing king was not adjudicated as a loss");

    set_position(pos, states, "antiminishogi", "rbsgk/4p/5/P4/KGSBR[] w - - 0 1");
    expect_nonterminal(pos, "antiminishogi start position");

    set_position(pos, states, "anti-losalamos", "rn1knr/pppppp/6/6/PPPPPP/RNQKNR w - - 0 1");
    expect_nonterminal(pos, "anti-losalamos start position");

    set_position(pos, states, "goal-immediate",
                 "k3r3/8/8/8/8/8/8/4K3 w - - 2 1");
    check(pos.is_immediate_game_end(result) && result == VALUE_DRAW,
          "immediate n-move rule did not return a draw");

    set_position(pos, states, "no-royal-insufficient",
                 "8/8/8/8/8/8/8/8 w - - 0 1");
    check(has_insufficient_material(WHITE, pos) && has_insufficient_material(BLACK, pos),
          "no-royal pass position did not trigger both insufficient-material predicates");
    check(MoveList<LEGAL>(pos).size() > 0, "no-royal pass position has no legal move");
    check(!pos.is_immediate_game_end(result), "no-royal pass position immediately ended");
    check(public_game_result(pos) == VALUE_NONE,
          "no-royal position was incorrectly drawn for insufficient material");

    // Dobutsu's official rules make Try a win only when the Lion cannot be
    // immediately captured; an unsafe arrival is neither a win nor a loss.
    // https://joshi-shogi.com/5965/
    set_position(pos, states, "dobutsu", "1L1/1l1/3/3 b - - 0 1");
    expect_nonterminal(pos, "unsafe Dobutsu Try");
    set_position(pos, states, "dobutsu", "1L1/3/3/3 b - - 0 1");
    check(pos.is_immediate_game_end(result) && result < VALUE_ZERO,
          "safe Dobutsu Try was not awarded after the opponent's reply");
    set_position(pos, states, "dobutsu", "1L1/3/3/3 w - - 0 1");
    check(pos.is_immediate_game_end(result) && result > VALUE_ZERO,
          "safe Dobutsu Try was not awarded when it became the moving side's turn");
    set_position(pos, states, "dobutsu", "1L1/3/3/1l1 w - - 0 1");
    check(pos.is_immediate_game_end(result) && result == VALUE_DRAW,
          "simultaneous safe Dobutsu goals did not draw");

    // Alapo enables both settings: flagMove gives the opponent a reply, while
    // flagPieceSafe remains a separate requirement for the eventual win.
    set_position(pos, states, "alapo", "5K/6/6/6/6/6 b - - 0 1");
    expect_nonterminal(pos, "Alapo flag before the opponent's extra move");
    set_position(pos, states, "alapo", "5K/6/6/6/6/6 w - - 0 1");
    check(pos.is_immediate_game_end(result) && result > VALUE_ZERO,
          "Alapo safe flag was not awarded after the opponent's extra move");
    set_position(pos, states, "alapo", "5K/6/6/6/6/k5 b - - 0 1");
    check(pos.is_immediate_game_end(result) && result == VALUE_DRAW,
          "simultaneous safe Alapo goals did not draw");

    // flagPieceCount composes with flagPieceSafe by requiring that many safe
    // goal pieces; unsafe surplus pieces do not count toward the threshold.
    Variant flagCountVariant = *variants.get("alapo");
    flagCountVariant.flagPieceCount = 2;
    flagCountVariant.flagMove = false;
    UCI::init_variant(&flagCountVariant);
    auto set_flag_count_position = [&](const char* fen) {
        states = StateListPtr(new std::deque<StateInfo>(1));
        pos.set(&flagCountVariant, fen, false, &states->back(), nullptr);
    };
    set_flag_count_position("KRB3/r5/6/6/6/6 b - - 0 1");
    check(pos.flag_reached(WHITE),
          "two safe Alapo goal pieces did not satisfy flag_reached with one capturable surplus");
    check(pos.is_immediate_game_end(result) && result < VALUE_ZERO,
          "two safe Alapo goal pieces did not count when a surplus piece was capturable");
    set_flag_count_position("KRB3/r1r3/6/6/6/6 b - - 0 1");
    expect_nonterminal(pos, "Alapo with only one safe goal piece for a count of two");

    set_position(pos, states, "mixed-goal-simul", "ssAB b - - 0 1");
    check(pos.is_immediate_game_end(result) && result == VALUE_DRAW,
          "simultaneous connection goal did not return a draw");

    set_position(pos, states, "chess",
                 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    check(!pos.see_pruning_unreliable()
          && !pos.see_pruning_unreliable(parse_move(pos, "e2e4")),
          "orthodox SEE pruning was disabled");

    set_position(pos, states, "kingofthehill",
                 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    check(pos.see_pruning_unreliable()
          && !pos.see_pruning_unreliable(parse_move(pos, "a2a3")),
          "flag-goal SEE policy was not move scoped");
    set_position(pos, states, "kingofthehill",
                 "k7/8/8/8/8/4K3/8/8 w - - 0 1");
    check(pos.see_pruning_unreliable(parse_move(pos, "e3e4")),
          "flag-entering king move was not protected from SEE pruning");

    set_position(pos, states, "giveaway",
                 "7k/8/8/3p4/4Q3/8/8/K7 w - - 0 1");
    check(pos.see_pruning_unreliable()
          && pos.see_pruning_unreliable(parse_move(pos, "e4d5")),
          "last extinction-piece capture was not protected from SEE pruning");

    set_position(pos, states, "oshi", variants.get("oshi")->startFen.c_str());
    check(pos.see_pruning_unreliable()
          && pos.see_pruning_unreliable(*MoveList<LEGAL>(pos).begin()),
          "points-goal SEE pruning was enabled");

    set_position(pos, states, "cfour", variants.get("cfour")->startFen.c_str());
    check(pos.see_pruning_unreliable()
          && pos.see_pruning_unreliable(*MoveList<LEGAL>(pos).begin()),
          "connection-goal SEE pruning was enabled");

    set_position(pos, states, "prison-no-king", "8/8/8/8/8/8/4P3/8 w - - 0 1");
    expect_nonterminal(pos, "prison promotion without an opponent king");

    // A solitary attacked pseudo-royal is adjudicated by pseudoRoyalValue,
    // not always as a mate loss.
    set_position(pos, states, "sole-pseudo-draw", variants.get("sole-pseudo-draw")->startFen.c_str());
    check(pos.is_immediate_game_end(result) && result == VALUE_DRAW,
          "sole pseudo-royal mate ignored pseudoRoyalValue = draw");

    set_position(pos, states, "checkers",
                 "8/8/5k2/8/8/2K5/8/8 w - - 0 1");
    const char* repetitionMoves[] = {
      "c3b4", "f6g5", "b4c3", "g5f6",
      "c3b4", "f6g5", "b4c3", "g5f6"
    };
    for (const char* notation : repetitionMoves)
    {
        Move move = parse_move(pos, notation);
        check(pos.legal(move), std::string("checkers repetition move is illegal: ") + notation);
        states->emplace_back();
        pos.do_move(move, states->back());
    }
    check(pos.is_optional_game_end(result) && result == VALUE_DRAW,
          "checkers threefold repetition was not adjudicated as a draw");
}

void board_games() {
    Position pos;
    StateListPtr states;

    struct Case {
        const char* fen;
        Value result;
    };
    const Case results[] = {
      {"*****/*B*B*/*****/*B*B*/***** w - - 12 7", VALUE_MATE},
      {"*****/*B*B*/*****/*B*b*/***** w - - 12 7", VALUE_MATE},
      {"*****/*B*B*/*****/*b*b*/***** w - - 12 7", VALUE_DRAW},
      {"*****/*B*b*/*****/*b*b*/***** w - - 12 7", -VALUE_MATE}
    };
    for (const Case& test : results) {
        set_position(pos, states, "dots-boxes-2x2", test.fen);
        check(public_game_result(pos) == test.result,
              "dots-and-boxes result disagreed with the public game result");
    }

    set_position(pos, states, "dots-boxes-2x2",
                 "***1*/*b*2/***1*/5/*1*1* b - - 4 3");
    std::vector<std::string> moves;
    for (const auto& move : MoveList<LEGAL>(pos))
        moves.push_back(UCI::move(pos, move));
    std::sort(moves.begin(), moves.end());
    const std::vector<std::string> expected = {
      "0000,a2", "0000,b1", "0000,c2", "0000,d1",
      "0000,d3", "0000,d5", "0000,e2", "0000,e4"
    };
    std::string actual;
    for (const std::string& move : moves)
        actual += (actual.empty() ? "" : ",") + move;
    check(moves == expected, "dots-and-boxes pass move set changed: " + actual);

    set_position(pos, states, "yavalath", variants.get("yavalath")->startFen.c_str());
    check(MoveList<LEGAL>(pos).size() == 61,
          "Yavalath standard start position must have 61 legal placements");

    set_position(pos, states, "yavalath",
                 "****5/***6/**7/*8/2PP5/8*/7**/6***/5**** w - - 0 1");
    Move three = parse_move(pos, "P@e5");
    states->emplace_back();
    pos.do_move(three, states->back());
    Value result = VALUE_NONE;
    check(pos.is_immediate_game_end(result) && result > VALUE_ZERO,
          "Yavalath line of three without four must lose for the mover");
    pos.undo_move(three);
    states->pop_back();

    set_position(pos, states, "yavalath",
                 "****5/***6/**7/*8/2PPP4/8*/7**/6***/5**** b - - 0 1");
    check(public_game_result(pos) > VALUE_ZERO,
          "Yavalath FEN with a prior three-line did not award the win to the opponent");

    set_position(pos, states, "yavalath",
                 "****5/***6/**7/*8/2PPP4/8*/7**/6***/5**** w - - 0 1");
    Move four = parse_move(pos, "P@f5");
    states->emplace_back();
    pos.do_move(four, states->back());
    result = VALUE_NONE;
    check(pos.is_immediate_game_end(result) && result < VALUE_ZERO,
          "Yavalath line of four must take precedence and win for the mover");
    pos.undo_move(four);
    states->pop_back();
}

void load_config(const std::string& path) {
    std::ifstream file(path);
    check(file.good(), "cannot read variants file: " + path);
    variants.parse_istream<false>(file);
    std::stringstream inline_config(R"INI(
[pairedpawns:chess]
startFen = 8/8/8/8/8/8/8/8[PPpp] w - - 0 1
pieceDrops = true
symmetricDropTypes = p

[automove-repetition:immortal-snail]
customPiece2 = x:K
autoMoveTarget = s:x
startFen = 4k3/8/8/8/8/8/8/4K3 w - - 0 1

[automove-forced-illegal:chess]
king = -
customPiece1 = s:K
customPiece2 = u:K
customPiece3 = v:K
pseudoRoyalTypes = u v
pseudoRoyalCount = 1
pseudoRoyalValue = loss
autoMoveTarget = s:v
autoMoveN = 1
startFen = 4r3/8/8/8/8/6v1/4S3/4U3 w - - 0 2

[automove-quiet-capture:chess]
customPiece1 = s:K
allowChecks = true
autoMoveTarget = s:k
autoMoveN = 1

[automove-frozen-mustcapture:chess]
customPiece1 = s:K
customPiece2 = i:mQ
allowChecks = true
freezePieceTypes = i
mustCapture = true
autoMoveTarget = s:k
autoMoveN = 1
startFen = 7k/8/8/8/8/8/p2iS3/R3K3 w - - 0 2

[occupancy-rifle:chess]
rifleCapture = true

[rifle-key-audit:chess]
rifleCapture = true

[asym-extinction-audit:chess]
checking = false
castling = false
extinctionValueWhite = win
extinctionPieceTypesWhite = q
extinctionAllPieceTypesWhite = false
extinctionValueBlack = loss
extinctionPieceTypesBlack = p
extinctionAllPieceTypesBlack = false

[asym-extinction-blast-audit:asym-extinction-audit]
extinctionValueWhite = none
extinctionPieceTypesWhite = -
blastOnCapture = true

[occupancy-blast:chess]
blastOnCapture = true

[occupancy-clone:chess]
king = -
commoner = k
castling = false
pseudoRoyalTypes = k
pseudoRoyalCount = 64
cloneMoveTypes = k

[occupancy-gating:chess]
gating = true
seirawanGating = true

[occupancy-firstmove:chess]
gating = true
firstMovePieceTypes = k:n
castling = false

[occupancy-gating-blast:chess]
gating = true
seirawanGating = true
blastOnMove = true

[occupancy-passive-order:chess]
checking = false
blastOnCapture = true
blastPassiveTypes = N

[occupancy-clone-effects:chess]
checking = false
cloneMoveTypes = n
blastPassiveTypes = N

[occupancy-wall:chess]
checking = false
wallingRule = edge
wallingWhite = true
wallingBlack = false
wallOrMove = true
wallingRegionWhite = a1

[sole-pseudo-draw:chess]
maxFile = b
maxRank = 2
allowChecks = true
captureForbidden = k:b
pseudoRoyalTypes = k b
pseudoRoyalCount = 1
pseudoRoyalValue = draw
startFen = Pb/KP w - - 0 1

[locust-all-audit:chess]
pieceToCharTable = PNBRQKDFGHS
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; hurdle_types: enemy,wall,dead; capture: locust_all}R

[equi-locust-friendly:chess]
pieceToCharTable = PNBRQKDFGHS
customPiece1 = d:c{hurdles: 1,1; equi: stopper; capture: locust_last}R

[locust-all-passive-order:chess]
pieceToCharTable = PNBRQKDFGHS
blastPassiveTypes = n
blastPattern = W
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; capture: locust_all}R

[locust-all-extinction:chess]
pieceToCharTable = PNBRQKDFGHS
extinctionValue = loss
extinctionPieceTypes = p
extinctionAllPieceTypes = false
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; capture: locust_all}R

[locust-all-atomic:chess]
pieceToCharTable = PNBRQKDFGHS
blastOnCapture = true
blastPattern = W
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; capture: locust_all}R

[pawn-stack:fairy]
laserGame = true
checking = false
king = -
castling = false
customPiece1 = a:K
stackedPieceType = p:a
startFen = 8/8/8/8/8/8/PP6/8 w - - 0 1

[goal-immediate:fairy]
nMoveRuleImmediate = 1
nMoveRule = 0
startFen = k3r3/8/8/8/8/8/8/4K3 w - - 2 1

[no-royal-insufficient:chess]
king = -
castling = false
pass = true
nMoveRule = 0
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[mixed-goal-simul:fairy]
maxFile = d
maxRank = 1
pieceToCharTable = -
king = -
customPiece1 = a:m
customPiece2 = b:m
customPiece3 = s:m
connectGoalByType = true
connectPieceGoalWhite = a b
connectPieceGoalBlack = a a
connectPieceTypes = s
connectHorizontal = true
connectVertical = false
connectDiagonal = false
connectRegion1Black = a1
connectRegion2Black = b1
connectGoalSimulValueByMover = draw
startFen = ssAB b - - 0 1

[prison-no-king:fairy]
king = -
checking = false
prisonPawnPromotion = true
startFen = 8/8/8/8/8/8/4P3/8 w - - 0 1

[gravity-wall-base]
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
connectN = 0

[gravity-wall-test:gravity-wall-base]
gravity = south
startFen = 8/8/8/8/8/8/8/2P*1^[] w - - 0 1

[dots-boxes-2x2:fairy]
maxRank = 5
maxFile = e
startFen = *1*1*/5/*1*1*/5/*1*1* w - - 0 1
king = -
immobile = b
wallingRule = static
wallOrMove = true
wallingRegion = b1 d1 a2 c2 e2 b3 d3 a4 c4 e4 b5 d5
surroundClaimRegion = b2 d2 b4 d4
surroundClaimPiece = b
surroundClaimExtraTurn = true
materialCounting = unweighted
materialCountingPieceTypes = b

[composable-freeze-traps:fairy]
pieceToCharTable = -
pawn = -
knight = -
bishop = -
rook = -
queen = -
king = -
fers = -
silver = -
aiwok = -
archbishop = -
customPiece1 = e:mW
customPiece2 = m:mW
customPiece3 = r:R
castling = false
checking = false
freezePieceTypes = e
trapRegion = c3 f3 c6 f6
trapProtection = friendly-orthogonal
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[composable-freeze-orth-only:composable-freeze-traps]
freezeDiagonals = false

[composable-freeze-immune:composable-freeze-traps]
freezeImmunePieceTypes = m

[composable-pass-freeze:chess]
king = -
customPiece1 = f:W
freezePieceTypes = f
pass = true
checking = false
castling = false
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[composable-freeze-wall:composable-pass-freeze]
pass = false
wallingRule = edge
wallOrMove = true
wallingRegion = h8

[composable-check-morph-in:chess]
moveMorphPieceType = b:r
castling = false

[composable-check-morph-out:chess]
moveMorphPieceType = r:b
castling = false

[composable-pseudoroyal-morph-in:chess]
pseudoRoyalTypes = r
pseudoRoyalCount = 1
moveMorphPieceType = b:r
castling = false

[composable-freeze-traps-blast:fairy]
pieceToCharTable = -
pawn = -
knight = -
bishop = -
rook = -
queen = q
king = -
fers = -
silver = -
aiwok = -
archbishop = -
customPiece1 = e:mW
customPiece2 = r:R
castling = false
checking = false
promotedPieceType = e:q
blastOnMove = true
blastOnCapture = true
blastPromotion = true
trapRegion = e4
trapProtection = friendly-orthogonal
startFen = 8/8/8/8/8/8/8/8 w - - 0 1

[composable-blast-promotion-color:composable-freeze-traps-blast]
changingColorTrigger = capture
changingColorPieceTypes = q
checking = false
trapRegion = -

[composable-rifle-morph-out:chess]
rifleCapture = true
moveMorphPieceType = q:r
blastOnCapture = true
blastImmuneTypes = q
castling = false

[composable-blast-immune:composable-freeze-traps-blast]
blastImmuneTypes = r

[composable-rifle-morph:chess]
rifleCapture = true
moveMorphPieceType = r:q
blastOnCapture = true
blastImmuneTypes = q
castling = false

[composable-ep-ghost:spell-chess]
freezePieceTypes = r

[composable-trap-swap:chess]
adjacentSwapMoveTypes = k
checking = false
trapRegion = f1
trapProtection = none

[composable-wrap-trap:fairy]
maxRank = 1
maxFile = h
toroidal = true
pieceToCharTable = -
pawn = -
knight = -
bishop = -
rook = -
queen = -
king = -
customPiece1 = r:mW
checking = false
trapRegion = b1
trapProtection = friendly-orthogonal
startFen = 8 w - - 0 1

[composable-gated-pawn-blast:chess]
gating = true
blastOnMove = true
checking = false
castling = false

[composable-demotion-morph:chess]
pieceDemotion = true
moveMorphPieceType = p:q
freezePieceTypes = q
checking = false
castling = false

[composable-blast-surround:composable-freeze-traps-blast]
surroundCaptureOpposite = true
trapRegion = -

[composable-blast-promotion-check:composable-freeze-traps-blast]
checking = true
allowChecks = false
king = k
trapRegion = -

[composable-print-overlap:spell-chess]
freezePieceTypes = r

[composable-trap-blocker:fairy]
pieceToCharTable = -
pawn = -
knight = -
bishop = -
rook = -
queen = -
king = -
fers = -
silver = -
aiwok = -
archbishop = -
customPiece1 = r:R
castling = false
checking = false
wallingRule = static
wallingRegion = c3
trapRegion = c3
trapProtection = friendly-orthogonal
startFen = 8/8/8/8/8/2*5/8/8 w - - 0 1

[composable-king-pass:chess]
pass = true
checking = false
castling = false
startFen = 8/8/8/8/8/8/8/K6k w - - 0 1

[composable-king-pass-freeze:composable-king-pass]
customPiece1 = f:W
freezePieceTypes = f
startFen = 7k/8/8/8/8/8/1f6/K7 w - - 0 1

[composable-selfdestruct-check:chess]
selfDestructTypes = p
blastOnSelfDestruct = true
castling = false
startFen = 8/8/8/8/8/8/8/KP5k w - - 0 1

[composable-freeze-check:chess]
customPiece1 = f:Q
freezePieceTypes = f
castling = false

[composable-freeze-evasion:chess]
customPiece1 = f:W
freezePieceTypes = f
castling = false

[composable-trap-evasion:chess]
trapRegion = e8
trapProtection = friendly-orthogonal
castling = false

[composable-trap-quiet-check:chess]
trapRegion = e4
trapProtection = friendly-orthogonal
castling = false

[composable-trap-pawn-quiet-check:chess]
trapRegion = e4
trapProtection = friendly-orthogonal
castling = false

[composable-royal-capture-filter:chess]
captureForbiddenBlack = r:k
castling = false

[composable-rex-royal-capture:chess]
captureMorph = true
rexExclusiveMorph = true
captureForbiddenBlack = q:k
castling = false

[composable-freeze-double-evasion:chess]
customPiece1 = f:N
freezePieceTypes = f
castling = false

[composable-rex-blast:chess]
captureMorph = true
rexExclusiveMorph = true
blastOnCapture = true
blastImmuneTypes = q
castling = false

[composable-stack-morph:chess]
customPiece1 = a:W
customPiece2 = b:W
stackedPieceType = a:b
moveMorphPieceType = b:q
freezePieceTypes = b
castling = false

[composable-stack-passive:chess]
customPiece1 = a:W
customPiece2 = b:W
stackedPieceType = a:b
moveMorphPieceType = b:q
blastPassiveTypes = q
blastPattern = W
checking = false
castling = false

[composable-unstack-morph:chess]
customPiece1 = a:W
customPiece2 = b:W
stackedPieceType = a:b
moveMorphPieceType = a:q
freezePieceTypes = q
castling = false

[composable-unstack-passive:chess]
customPiece1 = a:W
customPiece2 = b:W
stackedPieceType = a:b
moveMorphPieceType = a:q
blastPassiveTypes = a
blastPattern = W
checking = false
castling = false

[composable-death-freeze:chess]
freezePieceTypes = q
deathOnCaptureTypes = q
castling = false

[composable-color-freeze:chess]
freezePieceTypes = q
changingColorTrigger = capture
changingColorPieceTypes = q
castling = false

[composable-trap-final-color:chess]
trapRegion = e4
trapProtection = friendly-orthogonal
changingColorTrigger = always
changingColorPieceTypes = r
castling = false

[composable-flip-trap:composable-freeze-traps]
flipEnclosedPieces = ataxx
trapRegion = e4
startFen = 8/8/8/2E1e3/8/8/8/8 w - - 0 1

[composable-blast-promotion-trap-color:composable-freeze-traps-blast]
blastOrthogonals = false
blastDiagonals = true
blastCenter = false
changingColorTrigger = capture
changingColorPieceTypes = e
trapRegion = e4

[composable-blast-promotion-trap-color-mismatch:composable-freeze-traps-blast]
blastOrthogonals = false
blastDiagonals = true
blastCenter = true
changingColorTrigger = always
changingColorPieceTypes = q
trapRegion = e4

[composable-flip-blast:composable-freeze-traps-blast]
flipEnclosedPieces = ataxx
blastOrthogonals = false
blastDiagonals = true
blastCenter = false
trapRegion = -

[composable-flip-surround:composable-freeze-traps]
flipEnclosedPieces = ataxx
surroundCaptureOpposite = true
trapRegion = -

[composable-liberty-trap:go9]
trapRegion = a1
trapProtection = friendly-orthogonal

[composable-trap-final-death:chess]
trapRegion = e4
trapProtection = friendly-orthogonal
deathOnCaptureTypes = r
castling = false

[composable-color-attack:chess]
changingColorTrigger = always
changingColorPieceTypes = r
castling = false

[composable-compact-check:chess]
pieceToCharTable = -
castling = false

[composable-color-promotion:chess]
changingColorTrigger = always
changingColorPieceTypes = q
castling = false

[composable-potion-freeze:chess]
customPiece1 = f:W
potions = true
freezePotion = f
freezeCooldown = 3
potionDropOnOccupied = true
castling = false

[composable-drop-freeze-check:chess]
customPiece1 = f:W
freezePieceTypes = f
castling = false

[composable-drop-trap-check:chess]
trapRegion = e1
trapProtection = none
castling = false

[composable-drop-trap-discovered-check:chess]
trapRegion = a4
trapProtection = none
pieceDrops = true
freeDrops = true
castling = false

[composable-gate-trap:chess]
gating = true
trapRegion = e2
trapProtection = none
castling = false

[composable-hopper-morph:chess]
pieceToCharTable = PNBRQKDB
customPiece1 = d:c{hurdles: 1,1; pre: 1,1; post: 2,2; hurdle_types: wall; hurdle_piece_types: q; capture: dest}R
customPiece2 = b:W
moveMorphPieceType = b:q
castling = false

[composable-blast-janggi-screen:chess]
castling = false
janggiCannon = c
immobile = i
promotedPieceType = c:i r:q
blastOnMove = true
blastPromotion = true

[composable-trap-ep-check:chess]
castling = false
checking = false
trapRegion = a5
trapProtection = friendly-orthogonal

[composable-trap-ep-legality:chess]
trapRegion = d5
trapProtection = friendly-orthogonal
castling = false

[composable-trap-ep-blocker:chess]
trapRegion = a5
trapProtection = friendly-orthogonal
castling = false

[composable-trap-ep-stale:chess]
checking = false
castling = false
trapRegion = a5
trapProtection = none

[composable-trap-claim-undo:chess]
checking = false
castling = false
trapRegion = e4
trapProtection = none
surroundClaimRegion = e4
surroundClaimPiece = p

[composable-trap-claim-royal:chess]
castling = false
trapRegion = e4
trapProtection = none
surroundClaimRegion = e4
surroundClaimPiece = p

[composable-commitgate-castle:chess]
commitGates = true
startFen = n7/4k3/8/8/8/8/8/8/4K2R/4R2R w K - 0 1

[composable-commitgate-castle-blast:composable-commitgate-castle]
blastOnMove = true
blastPromotion = true
blastCenter = false
promotedPieceType = r:q

[composable-laser-freeze:dos-laser-chess]
freezePieceTypes = r

[composable-check-projected-freeze:chess]
checking = false
freezePieceTypes = q

[composable-sacred-static-freeze:chess]
checkedRoyalsIgnoreFreeze = true
freezePieceTypes = q

[composable-castle-freeze-destination:chess]
freezePieceTypes = r

[composable-castle-effects:chess]
trapRegion = g2
trapProtection = none

[composable-royal-path-freeze:chess]
freezePieceTypes = q
royalPieceNoThroughCheck = true

[composable-trap-royal:chess]
castling = true
trapRegion = g1
trapProtection = none

[laser-emitter-parent:fairy]
laserGame = true
laserEmitters = white@a1:0

[laser-emitter-child:laser-emitter-parent]
laserEmitters = black@h8:2

[laser-piece-emitter-parent:fairy]
laserGame = true
customPiece1 = x:K
orientedPieceTypes = x
laserEmitters = piece:x

[laser-piece-emitter-child:laser-piece-emitter-parent]
customPiece2 = y:K
orientedPieceTypes = x y
laserEmitters = piece:y

[push-connect:fairy]
maxFile = f
maxRank = 5
castling = false
checking = false
rook = r
pushingStrength = r:5
connectN = 3
startFen = 6/6/6/Rr1rr1/6 w - - 0 1

[quote-comment:chess]
pieceToCharTable = PNBRQKpnbrqkA" # trailing table comment
startFen = 8/8/8/8/8/8/8/K6k w - - 0 1

[swap-pseudo-royal:chess]
castling = false
adjacentSwapMoveTypes = b
pseudoRoyalTypes = b
startFen = 1r5k/8/8/8/8/8/8/Bb5K w - - 0 1

[swap-multimove:chess]
castling = false
adjacentSwapMoveTypes = b
progressiveMultimove = true
startFen = 1r5k/8/8/8/8/8/8/Bb5K w - - 0 2

[gravity-capture-forbidden:chess]
gravity = south
captureForbidden = r:n
castling = false

[gravity-multimove-check:chess]
gravity = south
multimoves = 2 2
multimoveCheck = false

[gravity-pseudoroyal-capture:chess]
gravity = south
pseudoRoyalTypes = n
pseudoRoyalCaptureIllegal = true
castling = false

[gravity-castling:chess]
gravity = south

[royal-blast-extinction:chess]
blastOnCapture = true
extinctionValue = win
extinctionPieceTypes = k
castling = false

[royal-moa-check:chess]
customPiece1 = a:n{path:diagfirst}N
pieceToCharTable = PNBRQ............A...Kpnbrq............a...k
castling = false

[no-check-two-step-capture:chess]
checking = false
allowChecks = false
customPiece1 = a:0
twoStepMoves = a:N>S
startFen = 8/8/8/8/8/1K6/1a6/k7 b - - 0 1
castling = false

[prison-promoted-exchange:chess]
captureType = prison
pieceDrops = true
dropPromoted = true
promotedPieceType = p:q
hostageExchange = p:r
startFen = 4k3/8/8/8/8/8/8/4K3[#rP] w - - 0 1
castling = false

[partner-time-test:chess]
twoBoards = true

[wall-color-split:fairy]
checking = false
wallingRule = edge
wallingWhite = false
wallingBlack = true
wallOrMove = true
wallingRegionWhite = a1
wallingRegionBlack = h8
startFen = 8/8/8/8/8/8/8/8 b - - 0 1

[endgame-nonstandard-geometry:chess]
maxFile = f
maxRank = 6
startFen = 6/6/6/6/6/6 w - - 0 1

[endgame-forbidden-checking:chess]
checking = false

[endgame-free-drops:chess]
pieceDrops = true
freeDrops = true

[endgame-cylinder:chess]
cylindrical = true

[endgame-walling:chess]
wallingRule = edge
wallingBlack = true

[endgame-rifle:chess]
rifleCapture = true

[endgame-push-pull-swap:chess]
customPiece1 = a:K
pushingStrength = a:1
pullingStrength = a:1
adjacentSwapMoveTypes = a

[endgame-frozen:chess]
freezePieceTypes = *

[endgame-points:chess]
pointsCounting = true

[endgame-connect-group:chess]
connectGroup = 2

[two-leg-death-capture:chess]
customPiece1 = l:ADNWK
twoStepMoves = l:N>N
deathOnCaptureTypes = l
castling = false

[two-leg-death-promotion:chess]
twoStepMoves = p:N>N
promotedPieceType = p:q
deathOnCaptureTypes = p
castling = false

[rifle-petrify-audit:chess]
rifleCapture = true
petrifyOnCaptureTypes = r
castling = false

[locust-all-rifle-audit:locust-all-audit]
rifleCapture = true
customPiece1 = d:c{hurdles: 3,3; pre: 1,*; post: 1,1; hurdle_types: enemy,wall,dead; capture: locust_all}R

[rifle-locust-passive:chess]
pieceToCharTable = PNBRQKDFGHS
blastPassiveTypes = n
blastPattern = W
rifleCapture = true
customPiece1 = d:c{hurdles: 3,3; pre: 1,*; post: 1,1; hurdle_types: enemy,wall,dead; capture: locust_all}R

[rifle-locust-surround:chess]
pieceToCharTable = PNBRQKDFGHS
surroundCaptureOpposite = true
rifleCapture = true
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; hurdle_types: enemy,wall,dead; capture: locust_all}R

[gravity-castle-freeze:chess]
gravity = south
freezePieceTypes = r

[cycle-immediate-guard:chess]
flagPieceTypesWhite = r
flagPieceTypesBlack = p
flagRegionWhite = g8
flagRegionBlack = a1
flagPieceCount = 1
flagPieceSafe = false
)INI");
    variants.parse_istream<false>(inline_config);
}

} // namespace

int main(int argc, char** argv) {
    try {
        init_test_engine();
        auto is_group = [](const std::string& name) {
            return name == "all" || name == "promotion" || name == "movement"
                || name == "locust-all" || name == "occupancy" || name == "state" || name == "royal"
                || name == "adjudication" || name == "board-games" || name == "composable-rules"
                || name == "extinction-color" || name == "gravity-legality";
        };
        bool first_is_group = argc > 1 && is_group(argv[1]);
        std::string config_path = first_is_group ? "src/variants.ini"
                              : (argc > 1 && std::string(argv[1]) != "--all" ? argv[1] : "src/variants.ini");
        if (!std::ifstream(config_path).good() && config_path == "src/variants.ini")
            config_path = "variants.ini";
        load_config(config_path);
        std::vector<std::string> requested;
        int first_group = first_is_group ? 1 : (argc > 1 && std::string(argv[1]) != "--all" ? 2 : 1);
        for (int i = first_group; i < argc; ++i)
            requested.emplace_back(argv[i]);
        if (requested.empty())
            requested = {"promotion", "movement", "occupancy", "state", "royal", "adjudication", "board-games"};

        const std::vector<std::pair<std::string, Test>> registry = {
          {"promotion", promotion}, {"movement", movement}, {"occupancy", occupancy},
          {"extinction-color", extinction_color_settings},
          {"locust-all", locust_all},
          {"composable-rules", composable_rules},
          {"gravity-legality", gravity_legality},
          {"state", state}, {"royal", royal}, {"adjudication", adjudication},
          {"board-games", board_games}
        };
        for (const std::string& name : requested) {
            if (name == "all") {
                for (const auto& entry : registry) {
                    entry.second();
                    std::cout << "ok: native " << entry.first << '\n';
                }
                continue;
            }
            auto it = std::find_if(registry.begin(), registry.end(),
                                   [&](const auto& entry) { return entry.first == name; });
            check(it != registry.end(), "unknown native group: " + name);
            it->second();
            std::cout << "ok: native " << name << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "engine-rules failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
