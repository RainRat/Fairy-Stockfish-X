/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2022 The Stockfish developers (see AUTHORS file)

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef POSITION_H_INCLUDED
#define POSITION_H_INCLUDED

#include <array>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <deque>
#include <memory> // For std::unique_ptr
#include <string>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

#include "bitboard.h"
#include "evaluate.h"
#include "psqt.h"
#include "types.h"
#include "variant.h"
#include "movegen.h"
#include "piece.h"
#include "two_leg.h"

#include "nnue/nnue_accumulator.h"

namespace Stockfish {

constexpr int MAX_PUSH_SNAPSHOT = 32;

extern Square JumpMidpoint[SQUARE_NB][SQUARE_NB];

// Piece-square Zobrist keys (defined in position.cpp). Exposed for probe
// sites that fold piece placement into a hash identity without routing
// through the incremental key update paths (e.g. Pawns::probe folding
// SHOGI_PAWN/SOLDIER into the pawn-table key).
namespace Zobrist {
extern Key psq[PIECE_NB][SQUARE_NB];
// Separators folded into the pawn-table probe key for state that affects
// the cached score but is not part of the pawn key (per-color "no
// non-pawn pieces" doubling flag).
extern Key pawnBare[COLOR_NB];
}

struct SpellContext {
  Bitboard freezeExtra = Bitboard(0);
  Bitboard jumpRemoved = Bitboard(0);

  SpellContext() = default;
  SpellContext(Bitboard freezeExtra_, Bitboard jumpRemoved_)
      : freezeExtra(freezeExtra_), jumpRemoved(jumpRemoved_) {}

  bool active() const { return bool(freezeExtra | jumpRemoved); }
};

struct PotionContext {
  Variant::PotionType potion = Variant::POTION_TYPE_NB;
  Bitboard freezeExtra = Bitboard(0);
  Bitboard jumpRemoved = Bitboard(0);
  bool valid = true;
};

struct PushInfo {
  bool valid = false;
  bool captures = false;
  bool ejects = false;
  Square tail = SQ_NONE;
  Square first = SQ_NONE;
  int stepF = 0;
  int stepR = 0;
  int count = 0;
  int distance = 0;
};

// Occupancy used while reasoning about a move before it is committed.  Keep
// the stages separate: effects are evaluated before a newly gated/walled
// square is placed, while paired placements are part of the move itself.
struct SimulatedMoveInfo {
  Bitboard relocatedOccupancy = Bitboard(0);
  Bitboard effectOccupancy = Bitboard(0);
  std::array<Bitboard, COLOR_NB> colorOccupancy = {};
  // Allocated only when effects or placements can change projected piece
  // identities; ordinary variants keep SimulatedMoveInfo compact.
  std::vector<Bitboard> typeOccupancy;
  std::array<Bitboard, COLOR_NB> freezerOccupancy = {};
  std::array<Bitboard, COLOR_NB> freezeImmuneOccupancy = {};
  Bitboard pawnOccupancy = Bitboard(0);
  Bitboard blastImmuneOccupancy = Bitboard(0);
  Bitboard blastPromotionOccupancy = Bitboard(0);
  Bitboard blastPromotionExcluded = Bitboard(0);
  Bitboard placementOccupancy = Bitboard(0);
  Bitboard occupiedAfterEffects = Bitboard(0);
  Bitboard addedDeadSquares = Bitboard(0);
  Bitboard removedByEffects = Bitboard(0);
  Bitboard structuralRemoval = Bitboard(0);
  Bitboard addedPlacements = Bitboard(0);
  Bitboard claimedSquares = Bitboard(0);
  Bitboard removedWalls = Bitboard(0);
  Piece placedPiece = NO_PIECE;
  Piece sourcePiece = NO_PIECE;
  Piece gatingPiece = NO_PIECE;
  Piece secondaryPiece = NO_PIECE;
  Piece castlingKingPiece = NO_PIECE;
  Piece castlingRookPiece = NO_PIECE;
  Square from = SQ_NONE;
  Square to = SQ_NONE;
  Square effectiveTo = SQ_NONE;
  Square captureSquare = SQ_NONE;
  Square secondarySquare = SQ_NONE;
  Square gatingSquare = SQ_NONE;
  bool castling = false;
  bool enPassant = false;
  bool rifle = false;
  bool clone = false;
  bool stationary = false;
  bool paired = false;

  Bitboard& type_pieces(Color c, PieceType pt) {
      return typeOccupancy[size_t(c) * PIECE_TYPE_NB + pt];
  }
  Bitboard type_pieces(Color c, PieceType pt) const {
      return typeOccupancy.empty() ? Bitboard(0)
                                   : typeOccupancy[size_t(c) * PIECE_TYPE_NB + pt];
  }
  Piece piece_on(Square sq) const {
      if (typeOccupancy.empty())
          return NO_PIECE;
      Bitboard bit = square_bb(sq);
      for (Color c : { WHITE, BLACK })
          for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
              if (type_pieces(c, pt) & bit)
                  return make_piece(c, pt);
      return NO_PIECE;
  }
};

const SpellContext* current_spell_context() noexcept;
void set_current_spell_context(const SpellContext* ctx) noexcept;

struct ScopedSpellContext {
  SpellContext prev;
  bool prevActive;
  SpellContext ctx;
  bool active;

  // Composing semantics: an inner scope keeps outer speculative state and
  // adds its own, so nested legality probes never lose pending effects.
  // Install discipline is unchanged (install only when this scope
  // contributes new bits); restore is unchanged.
  ScopedSpellContext(Bitboard freezeExtra, Bitboard jumpRemoved)
      : prev(current_spell_context() ? *current_spell_context() : SpellContext()),
        prevActive(current_spell_context() && current_spell_context()->active()),
        ctx((prevActive ? prev.freezeExtra : Bitboard(0)) | freezeExtra,
            (prevActive ? prev.jumpRemoved : Bitboard(0)) | jumpRemoved),
        active(bool(freezeExtra | jumpRemoved)) {
    if (active)
      set_current_spell_context(&ctx);
  }

  ~ScopedSpellContext() {
    if (active)
      set_current_spell_context(prevActive ? &prev : nullptr);
  }
};

struct ReversiblePieceState {
  Piece piece = NO_PIECE;
  Piece unpromoted = NO_PIECE;
  bool promoted = false;

  void clear() {
    piece = NO_PIECE;
    unpromoted = NO_PIECE;
    promoted = false;
  }

  void set(Piece pc, bool isPromoted, Piece unpromotedPc = NO_PIECE) {
    piece = pc;
    promoted = isPromoted;
    unpromoted = isPromoted ? unpromotedPc : NO_PIECE;
  }

  explicit operator bool() const { return piece != NO_PIECE; }
};

struct ReversiblePieceOnSquare {
  ReversiblePieceState piece;
  Square square = SQ_NONE;

  void clear() {
    piece.clear();
    square = SQ_NONE;
  }

  void set(Piece pc, bool isPromoted, Piece unpromotedPc = NO_PIECE, Square sq = SQ_NONE) {
    piece.set(pc, isPromoted, unpromotedPc);
    square = sq;
  }

  explicit operator bool() const { return bool(piece); }
};

struct PackedReversiblePiece {
#if defined(VERY_LARGE_BOARDS)
  static_assert(PIECE_NB <= 256, "Packed reversible piece needs wider fields");
  uint32_t value = 0;
#else
  static_assert(PIECE_NB <= 128, "Packed reversible piece needs wider fields");
  uint16_t value = 0;
#endif

  void clear() { value = 0; }

  void set(Piece pc, bool isPromoted, Piece unpromotedPc = NO_PIECE) {
    assert(pc > NO_PIECE && pc < PIECE_NB);
    assert(unpromotedPc >= NO_PIECE && unpromotedPc < PIECE_NB);
#if defined(VERY_LARGE_BOARDS)
    value = uint32_t(pc) | (uint32_t(unpromotedPc) << 8) | (uint32_t(isPromoted) << 16);
#else
    value = uint16_t(pc) | (uint16_t(unpromotedPc) << 7) | (uint16_t(isPromoted) << 14);
#endif
  }

#if defined(VERY_LARGE_BOARDS)
  Piece piece() const { return Piece(value & 0xff); }
  Piece unpromoted() const { return Piece((value >> 8) & 0xff); }
  bool promoted() const { return bool(value & (1U << 16)); }
#else
  Piece piece() const { return Piece(value & 0x7f); }
  Piece unpromoted() const { return Piece((value >> 7) & 0x7f); }
  bool promoted() const { return bool(value & (1U << 14)); }
#endif
  explicit operator bool() const { return value != 0; }
};
#if defined(VERY_LARGE_BOARDS)
static_assert(sizeof(PackedReversiblePiece) == sizeof(uint32_t));
#else
static_assert(sizeof(PackedReversiblePiece) == sizeof(uint16_t));
#endif

struct InPlaceTransformState {
  ReversiblePieceOnSquare morphedFrom;
  ReversiblePieceOnSquare colorChanged;

  void clear() {
    morphedFrom.clear();
    colorChanged.clear();
  }
};

static_assert(std::is_trivially_copyable_v<InPlaceTransformState>, "InPlaceTransformState must remain trivially copyable");

struct PushSnapshot {
  Square sq = SQ_NONE;
  Piece piece = NO_PIECE;
  Piece unpromoted = NO_PIECE;
  int orientation = 0;
  bool promoted = false;
};

struct PushTransfer {
  Piece piece = NO_PIECE;
  Piece unpromoted = NO_PIECE;
  bool promoted = false;
};

struct PushUndo {
  Square tailSquare = SQ_NONE;
  int stepF = 0;
  int stepR = 0;
  int count = 0;
  int snapshotCount = 0;
  PushSnapshot snapshots[MAX_PUSH_SNAPSHOT];
  int transferCount = 0;
  PushTransfer transfers[MAX_PUSH_SNAPSHOT];
  bool didPush = false;
  bool stepwise = false;
  bool ejected = false;
  bool blockedCapture = false;

  void clear() {
    tailSquare = SQ_NONE;
    stepF = 0;
    stepR = 0;
    count = 0;
    snapshotCount = 0;
    transferCount = 0;
    didPush = false;
    stepwise = false;
    ejected = false;
    blockedCapture = false;
  }

  bool active() const { return didPush; }
};

struct GravityUndo {
  Bitboard squares = Bitboard(0);
  Bitboard occupied = Bitboard(0);
  // Only entries in occupied are read during undo. apply_gravity() keeps
  // walls/holes out of occupied because they have no snapshot entry, so stale
  // entries there never need clearing for every gravity move.
  PackedReversiblePiece pieces[SQUARE_NB];
  Bitboard orientationBB[2] = {};

  void clear() {
    squares = Bitboard(0);
    occupied = Bitboard(0);
    orientationBB[0] = orientationBB[1] = Bitboard(0);
  }

  bool active() const { return squares != Bitboard(0); }
};

struct StateInfo;

struct StateInfoCopied {
  Key    pawnKey;
  Key    materialKey;
  Value  nonPawnMaterial[COLOR_NB];
  int    castlingRights;
  int    rule50;
  int    pliesFromNull;
  int    countingPly;
  int    countingLimit;
  int    pointsCount[COLOR_NB];
  CheckCount checksRemaining[COLOR_NB];
  // Current automatic-movement phase per color, in [0, autoMoveN].
  int    autoMoveCount[COLOR_NB] = {0, 0};
  Bitboard epSquares;
  Bitboard promotionDeferred = Bitboard(0);
  // Squares on which the immediately preceding non-Lion move captured an
  // enemy Lion. Empty unless the last move qualifies; read by
  // lion_capture_legal() instead of inspecting st->previous. Part of the
  // Zobrist key so identical boards with different trade restrictions hash
  // differently. Serialized as the optional trailing " T:..." FEN field;
  // absent on FEN load means no restriction.
  Bitboard lionTradeSquares = Bitboard(0);
  Bitboard edgeInsertLocks[COLOR_NB];
  Square castlingKingSquare[COLOR_NB];
  Bitboard wallSquares;
  Bitboard deadSquares;
  Bitboard holeSquares;
  Bitboard gatesBB[COLOR_NB];
  Bitboard not_moved_pieces[COLOR_NB];
  Bitboard potionZones[COLOR_NB][Variant::POTION_TYPE_NB];
  int potionCooldown[COLOR_NB][Variant::POTION_TYPE_NB];
  Bitboard orientationBB[2];
  Key pieceStateKey;
  Key reserveKey;
  Key layoutKey;
};

struct StateInfoDerived {
  Key        key;
  Bitboard   checkersBB;
  Bitboard   evasionCheckersBB;
  StateInfo* previous;
  Bitboard   blockersForKing[COLOR_NB];
  Bitboard   pinners[COLOR_NB];
  Bitboard   checkSquares[PIECE_TYPE_NB];
  Bitboard   nonSlidingRiders;
  Bitboard   pseudoRoyalCandidates;
  Bitboard   pseudoRoyals;
  PieceSet   extinctionSeen[COLOR_NB];
  int        repetition;
  bool       shak;
  bool       bikjang;
  Move       move = MOVE_NONE;
  bool pendingClaimPass = false;
  OptBool    legalCapture = NO_VALUE;
  OptBool    legalEnPassant = NO_VALUE;
  Bitboard   chased = Bitboard(0);
  // JCSA perpetual-check priority also applies when royal attacks may be ignored.
  bool       jcsaCheck = false;
};

struct MoveUndoInfo {
  // Largest collapsible ring perimeter is 2 * (FILE_NB + RANK_NB) - 4 (+4 slack).
  static constexpr int MAX_CRUSH_PIECES = 2 * (FILE_NB + RANK_NB);
  static_assert(SQUARE_NB <= UINT16_MAX,
                "crushedPieceSquares requires SQUARE_NB to fit in uint16_t");
  Bitboard   bycatchSquares = Bitboard(0);
  Bitboard   trapRemoved = Bitboard(0);
  Bitboard   libertySelfRemoved = Bitboard(0);
  PackedReversiblePiece bycatchPieces[SQUARE_NB];
  // Pieces removed by crushTurns are restored before all other move effects
  // on undo, so they use dedicated LIFO storage rather than bycatchPieces.
  uint16_t   crushedPieceSquares[MAX_CRUSH_PIECES] = {};
  PackedReversiblePiece crushedPieceStates[MAX_CRUSH_PIECES];
  uint8_t    crushedPieceOrientations[MAX_CRUSH_PIECES] = {};
  int        crushedCount = 0;
  Bitboard   blastPromotedSquares = Bitboard(0);
  Bitboard   laserTransformedSquares = Bitboard(0);
  ReversiblePieceOnSquare captured;
  // Extra victim beyond st->captured (en-passant potion or two-leg via).
  ReversiblePieceOnSquare extraCaptured;
  ReversiblePieceState dead;
  Piece      promotionPawn = NO_PIECE;
  Piece      consumedPromotionHandPiece = NO_PIECE;
  Bitboard   flippedPieces = Bitboard(0);
  Bitboard   claimedSquares = Bitboard(0);
  Square     forcedJumpSquare = SQ_NONE;
  Color      dropHandColor = COLOR_NB;
  int        forcedJumpStep = 0;
  PieceType  removedGatingType = NO_PIECE_TYPE;
  PieceType  removedCastlingGatingType = NO_PIECE_TYPE;
  PieceType  capturedGatingType = NO_PIECE_TYPE;
  InPlaceTransformState transforms;
  PushUndo   push;
  GravityUndo gravity;
  ReversiblePieceOnSquare pulled;
  bool       suppressedCaptureTransfer = false;
  bool       pass = false;
  bool       forcedJumpHasFollowup = false;
  bool       didPull = false;
  bool       wasRifleShot = false;
  bool       wasCloneMove = false;
  Piece      replacedPiece = NO_PIECE;
  Piece      replacedUnpromoted = NO_PIECE;
  bool       replacedPromoted = false;
  Piece      stackBasePiece = NO_PIECE;
  Piece      stackResultPiece = NO_PIECE;
  bool       castlingGeometryChanged = false;
  int        castlingRightsMask[SQUARE_NB];
  Square     castlingRookSquare[CASTLING_RIGHT_NB];
  Bitboard   castlingPath[CASTLING_RIGHT_NB];

  void clear() {
    bycatchSquares = Bitboard(0);
    crushedCount = 0;
    trapRemoved = Bitboard(0);
    libertySelfRemoved = Bitboard(0);
    for (auto& saved : bycatchPieces)
        saved.clear();
    blastPromotedSquares = Bitboard(0);
    laserTransformedSquares = Bitboard(0);
    captured.clear();
    extraCaptured.clear();
    dead.clear();
    promotionPawn = NO_PIECE;
    consumedPromotionHandPiece = NO_PIECE;
    flippedPieces = Bitboard(0);
    claimedSquares = Bitboard(0);
    forcedJumpSquare = SQ_NONE;
    replacedPiece = NO_PIECE;
    replacedUnpromoted = NO_PIECE;
    replacedPromoted = false;
    stackBasePiece = NO_PIECE;
    stackResultPiece = NO_PIECE;
    castlingGeometryChanged = false;
    dropHandColor = COLOR_NB;
    forcedJumpStep = 0;
    removedGatingType = NO_PIECE_TYPE;
    removedCastlingGatingType = NO_PIECE_TYPE;
    capturedGatingType = NO_PIECE_TYPE;
    transforms.clear();
    push.clear();
    gravity.clear();
    pulled.clear();
    suppressedCaptureTransfer = false;
    pass = false;
    forcedJumpHasFollowup = false;
    didPull = false;
    wasRifleShot = false;
    wasCloneMove = false;
  }

#ifndef NDEBUG
  bool empty() const {
    return bycatchSquares == Bitboard(0)
        && crushedCount == 0
        && trapRemoved == Bitboard(0)
        && libertySelfRemoved == Bitboard(0)
        && blastPromotedSquares == Bitboard(0)
        && laserTransformedSquares == Bitboard(0)
        && !captured
        && !extraCaptured
        && !castlingGeometryChanged
        && !dead
        && promotionPawn == NO_PIECE
        && consumedPromotionHandPiece == NO_PIECE
        && flippedPieces == Bitboard(0)
        && claimedSquares == Bitboard(0)
        && forcedJumpSquare == SQ_NONE
        && dropHandColor == COLOR_NB
        && forcedJumpStep == 0
        && removedGatingType == NO_PIECE_TYPE
        && removedCastlingGatingType == NO_PIECE_TYPE
        && capturedGatingType == NO_PIECE_TYPE
        && !transforms.morphedFrom
        && !transforms.colorChanged
        && !push.active()
        && !gravity.active()
        && !pulled
        && !suppressedCaptureTransfer
        && !pass
        && !forcedJumpHasFollowup
        && !didPull
        && !wasRifleShot
        && !wasCloneMove
        && replacedPiece == NO_PIECE
        && replacedUnpromoted == NO_PIECE
        && !replacedPromoted
        && stackBasePiece == NO_PIECE
        && stackResultPiece == NO_PIECE;
  }
#endif
};

struct NnueStateInfo {
  bool nnueRefreshNeeded = false;
  Eval::NNUE::Accumulator accumulator;
  DirtyPiece dirtyPiece;
};

/// StateInfo struct stores information needed to restore a Position object to
/// its previous state when we retract a move. Whenever a move is made on the
/// board (by calling Position::do_move), a StateInfo object must be passed.

struct StateInfo : public StateInfoCopied, public StateInfoDerived, public MoveUndoInfo, public NnueStateInfo {
};

static_assert(std::is_trivially_copyable_v<StateInfoCopied>, "StateInfoCopied must remain trivially copyable");
static_assert(std::is_trivially_copyable_v<StateInfoDerived>, "StateInfoDerived must remain trivially copyable");
static_assert(std::is_trivially_copyable_v<MoveUndoInfo>, "MoveUndoInfo must remain trivially copyable");
static_assert(std::is_trivially_copyable_v<NnueStateInfo>, "NnueStateInfo must remain trivially copyable");
static_assert(std::is_trivially_copyable_v<StateInfo>, "StateInfo must remain trivially copyable");

static_assert(std::is_standard_layout_v<StateInfoCopied>, "StateInfoCopied must remain standard layout");
static_assert(std::is_standard_layout_v<StateInfoDerived>, "StateInfoDerived must remain standard layout");
static_assert(std::is_standard_layout_v<MoveUndoInfo>, "MoveUndoInfo must remain standard layout");
static_assert(std::is_standard_layout_v<NnueStateInfo>, "NnueStateInfo must remain standard layout");

struct CaptureTransferTarget {
  Piece hashedPiece = NO_PIECE;
  int oldCount = 0;
  bool prison = false;
  bool valid = false;
};


/// A list to keep track of the position states along the setup moves (from the
/// start position to the position just before the search starts). Needed by
/// 'draw by repetition' detection. Use a std::deque because pointers to
/// elements are not invalidated upon list resizing.
typedef std::unique_ptr<std::deque<StateInfo>> StateListPtr;


/// Position class stores information regarding the board representation as
/// pieces, side to move, hash keys, castling info, etc. Important methods are
/// do_move() and undo_move(), used by the search to update node info when
/// traversing the search tree.
class Thread;

class Position {
public:
  struct SimulatedMoveGuard {
      const Position& pos;
      Move previous;
      const SimulatedMoveInfo* previousInfo;
      Move previousFreezeCacheMove;
      const StateInfo* previousFreezeCacheState;
      std::array<Bitboard, COLOR_NB> previousFreezeCacheFreezers;
      std::array<Bitboard, COLOR_NB> previousFreezeCacheTargets;

      SimulatedMoveGuard(const Position& p, Move m, const SimulatedMoveInfo* info = nullptr)
          : pos(p),
            previous(p.simulatedMove),
            previousInfo(p.simulatedInfo),
            previousFreezeCacheMove(p.simulatedFreezeCacheMove),
            previousFreezeCacheState(p.simulatedFreezeCacheState),
            previousFreezeCacheFreezers(p.simulatedFreezeCacheFreezers),
            previousFreezeCacheTargets(p.simulatedFreezeCacheTargets) {
          set(m, info);
      }

      void set(Move m, const SimulatedMoveInfo* info = nullptr) const {
          pos.simulatedMove = m;
          pos.simulatedInfo = info;
          pos.simulatedFreezeCacheMove = MOVE_NONE;
          pos.simulatedFreezeCacheState = nullptr;
          pos.simulatedFreezeCacheFreezers = {};
          pos.simulatedFreezeCacheTargets = {};
      }

      void clear() const {
          set(MOVE_NONE);
      }

      ~SimulatedMoveGuard() {
          pos.simulatedMove = previous;
          pos.simulatedInfo = previousInfo;
          pos.simulatedFreezeCacheMove = previousFreezeCacheMove;
          pos.simulatedFreezeCacheState = previousFreezeCacheState;
          pos.simulatedFreezeCacheFreezers = previousFreezeCacheFreezers;
          pos.simulatedFreezeCacheTargets = previousFreezeCacheTargets;
      }
  };

  struct SimulatedMoveInfoGuard {
      const Position& pos;
      const SimulatedMoveInfo* previous;

      explicit SimulatedMoveInfoGuard(const Position& p)
          : pos(p), previous(p.simulatedInfo) {}

      void set(const SimulatedMoveInfo& info) const {
          pos.simulatedInfo = &info;
      }

      ~SimulatedMoveInfoGuard() {
          pos.simulatedInfo = previous;
      }
  };

  struct JumpCaptureInfo {
      Square primaryCaptureSq;
      Bitboard captureMask;
  };

  static void init();

  Position() = default;
  Position(const Position&) = delete;
  Position& operator=(const Position&) = delete;

  // FEN string input/output
  Position& set(const Variant* v, const std::string& fenStr, bool isChess960, StateInfo* si, Thread* th, bool sfen = false);
  void set_thread(Thread* th) { thisThread = th; }
  Position& set(const std::string& code, Color c, StateInfo* si);
  std::string fen(bool sfen = false, bool showPromoted = false, int countStarted = 0, std::string holdings = "-", Bitboard fogArea = 0) const;

  // Variant rule properties
  const Variant* variant() const;
  bool search_laser_rotation_filter() const { return searchLaserRotationFilter; }
  void set_search_laser_rotation_filter(bool enabled) { searchLaserRotationFilter = enabled; }
  Rank max_rank() const;
  File max_file() const;
  int ranks() const;
  int files() const;
  bool two_boards() const;
  Bitboard board_bb() const;
  Bitboard dead_squares() const;
  Bitboard hole_squares() const;
  Bitboard board_bb(Color c, PieceType pt) const;
  PieceSet piece_types() const;
  const std::string& piece_to_char() const;
  const std::string& piece_to_char_synonyms() const;
  const std::string& piece_symbol(Piece pc) const;
  const std::string& piece_symbol_synonym(Piece pc) const;
  Piece piece_from_symbol(const std::string& token) const;
  PieceType piece_type_from_symbol(const std::string& token) const;
  Bitboard promotion_zone(Color c) const;
  Bitboard promotion_zone(Color c, PieceType pt) const;
  Bitboard promotion_result_zone(Color c, PieceType pt) const;
  Bitboard promotion_zone(Piece p) const;
  Bitboard mandatory_promotion_zone(Color c) const;
  Bitboard mandatory_promotion_zone(Color c, PieceType pt) const;
  Bitboard mandatory_promotion_zone(Piece p) const;
  // Shared move promotion eligibility for generation and legality checks.
  struct PromotionStatus {
      bool allowed = false;
      bool mandatory = false;
  };
  PromotionStatus move_promotion_status(Piece mover, Square from, Square to, bool isCapture) const;
  PieceType effective_piece_type(PieceType pt) const { return pt == KING ? king_type() : pt; }
  Square promotion_square(Color c, Square s) const;
  PieceType main_promotion_pawn_type(Color c) const;
  PieceSet promotion_piece_types(Color c) const;
  PieceSet promotion_piece_types(Color c, Square s) const;
  bool sittuyin_promotion() const;
  bool laser_game() const;
  bool is_oriented(PieceType pt) const;
  int orientation_on(Square s) const;
  int promotion_limit(PieceType pt) const;
  bool promotion_allowed(Color c, PieceType pt) const;
  bool promotion_allowed(Color c, PieceType pt, Square s) const;
  PieceType promoted_piece_type(PieceType pt) const;
  bool piece_promotion_on_capture() const;
  bool mandatory_pawn_promotion() const;
  bool mandatory_piece_promotion() const;
  bool piece_demotion() const;
  PieceType capture_demoted_piece_type(PieceType pt) const;
  bool capture_demotion() const;
  bool blast_on_capture() const;
  bool blast_on_capture(Piece mover, Piece captured) const;
  bool blast_on_capture(Move m) const;
  bool blast_on_capture_mover_center() const;
  bool blast_on_move() const;
  bool blast_on_self_destruct() const;
  bool blast_promotion() const;
  bool blast_center() const;
  bool blast_has_noncenter() const;
  PieceSet blast_immune_types() const;
  PieceSet death_on_capture_types() const;
  Bitboard blast_immune_bb() const;
  Bitboard blast_pattern(Square to) const;
  Bitboard blast_squares(Square to) const;
  int remove_connect_n() const;
  bool remove_connect_n_by_type() const;
  int crush_turns() const;
  int crush_limit() const;
  bool crush_enabled() const;
  static bool crush_active_at(int ply, int crushTurns, int crushLimit);
  bool crush_active() const;
  bool crush_due_at(int ply) const;
  bool crush_due_now() const;
  bool crush_due_next() const;
  PieceSet mutually_immune_types() const;
  bool surround_capture_opposite() const;
  bool surround_capture_intervene() const;
  bool surround_capture_edge() const;
  Bitboard surround_capture_max_region() const;
  Bitboard surround_capture_hostile_region() const;
  Bitboard compute_surround_capture_mask(Square moverSq, Bitboard usPieces, Bitboard themPieces, Bitboard occupied) const;
  Bitboard compute_liberty_capture_mask(Square placed, Color us, Bitboard occupied) const;
  Bitboard compute_liberty_group(Square root, Bitboard groupPieces, Bitboard occupied, bool& hasLiberty) const;
  bool liberty_drop_legal(Move m, Color us) const;
  bool placement_rules_legal(Move m, Color us) const;
  Bitboard compute_remove_connect_n_mask(const std::vector<Bitboard>& baseLines, Bitboard alreadyRemoved, Bitboard blastMask, Bitboard& connectMask, const SimulatedMoveInfo* simulated = nullptr) const;
  EndgameEval endgame_eval() const;
  Bitboard double_step_region(Color c) const;
  Bitboard double_step_region(Color c, PieceType pt) const;
  Bitboard double_step_region(Piece p) const;
  Bitboard triple_step_region(Color c) const;
  Bitboard triple_step_region(Color c, PieceType pt) const;
  Bitboard triple_step_region(Piece p) const;
  bool castling_enabled() const;
  bool castling_dropped_piece() const;
  File castling_kingside_file() const;
  File castling_queenside_file() const;
  Rank castling_rank(Color c) const;
  void castling_destinations(Color us, Square kingFrom, Square rookFrom, Square& kingTo, Square& rookTo) const;
  File castling_king_file() const;
  PieceType castling_king_piece(Color c) const;
  PieceSet castling_rook_pieces(Color c) const;
  PieceType king_type() const;
  PieceType royal_piece_type(Color c) const;
  bool is_actual_runtime_royal(Color c, PieceType pt) const;
  bool is_uncapturable_royal_square(Color c, Square s) const;
  Square royal_square(Color c) const;
  PieceType nnue_king() const;
  Square nnue_king_square(Color c) const;
  bool nnue_use_pockets() const;
  bool nnue_applicable() const;
  int nnue_piece_square_index(Color perspective, Piece pc) const;
  int nnue_piece_hand_index(Color perspective, Piece pc) const;
  int nnue_king_square_index(Square ksq) const;
  int nnue_wall_index_base() const;
  int nnue_points_index_base() const;
  int nnue_points_score_planes() const;
  int nnue_points_check_planes() const;
  int nnue_potion_zone_index_base() const;
  int nnue_potion_cooldown_index_base() const;
  bool free_drops() const;
  bool fast_attacks() const;
  bool fast_attacks2() const;
  bool wraps_files() const;
  bool wraps_ranks() const;
  bool topology_wraps() const;
  bool is_hex_board() const;
  bool checking_permitted() const;
  bool mate_only_checks() const;
  bool allow_checks() const;
  bool castling_ignore_check() const;
  bool drop_checks() const;
  bool drop_mates() const;
  PieceSet drop_no_checkmate_types() const;
  PieceSet drop_no_checkmate_types(Color c) const;
  bool self_capture() const;
  bool self_capture(PieceType pt) const;
  bool rifle_capture() const;
  bool rifle_capture(Piece pc) const;
  bool rifle_capture(Move m) const;
  int pushing_strength(PieceType pt) const;
  bool has_pushing() const;
  int pulling_strength(PieceType pt) const;
  bool has_pulling() const;
  PieceSet adjacent_swap_move_types() const;
  bool has_adjacent_swapping() const;
  bool adjacent_swap_requires_empty_neighbor() const;
  bool swap_no_immediate_return() const;
  int swap_forbidden_plies() const;
  PushFirstColor push_first_color() const;
  PushRemoval pushing_removes() const;
  bool push_chain_enemy_only() const;
  bool push_capture_against_friendly_blocker() const;
  bool push_no_immediate_return() const;
  PieceSet edge_insert_types() const;
  bool edge_insert_only() const;
  bool edge_insert_opponent_ejection_lock() const;
  Bitboard edge_insert_locks(Color c) const;
  Bitboard edge_insert_lock_entries(Color c, Square ejected) const;
  Bitboard edge_insert_region(Color c) const;
  bool edge_insert_from_top(Color c) const;
  bool edge_insert_from_bottom(Color c) const;
  bool edge_insert_from_left(Color c) const;
  bool edge_insert_from_right(Color c) const;
  bool edge_insert_direction_ok(Color us, Square from, Square to) const;
  bool capture_morph() const;
  bool rex_exclusive_morph() const;
  bool must_capture() const;
  bool must_capture_en_passant() const;
  bool has_capture() const;
  bool has_en_passant_capture() const;
  bool must_drop() const;
  PieceType must_drop_type() const;
  bool opening_self_removal() const;
  bool in_opening_self_removal_phase() const;
  Bitboard opening_self_removal_targets(Color c) const;
  bool opening_swap_drop() const;
  Bitboard opening_swap_drop_targets(Color c, PieceType pt) const;
  bool is_opening_self_removal_move(Move m) const;
  bool piece_drops() const;
  Color drop_hand_color(Color c, PieceType pt) const;
  bool drop_loop() const;
  bool captures_to_hand() const;
  PieceSet capture_to_hand_types() const;
  bool has_two_leg_moves() const;
  PieceSet two_leg_piece_types() const;
  // Bent hook/two-step checks cannot be blocked geometrically like riders;
  // callers must generate NON_EVASIONS and let legal() filter them (same
  // conservative pattern as wrapped boards).
  // Single owner for the "generate NON_EVASIONS and filter with legal()"
  // fallback: wrapped boards and bent two-leg checks. Used by
  // generate<LEGAL>, MovePicker evasion staging, and pseudo_legal special-move
  // validation so the three paths cannot disagree.
  bool requires_full_evasion_generation() const;
  PieceSet self_destruct_types() const;
  Bitboard self_destruct_region(Color c) const;
  GravityRule gravity() const;
  PieceSet clone_move_types() const;
  bool can_clone(Piece p) const;
  Bitboard clone_targets_from(Color c, Square from) const;
  Bitboard pull_sources_from(Color c, Square from) const;
  Bitboard pull_targets_from(Color c, Square from, Square pullFrom) const;
  Bitboard adjacent_swap_targets_from(Color c, Square from) const;
  PieceType first_move_piece_type(PieceType pt) const;
  bool first_move_lose_on_check() const;
  HoleRule hole_rule() const;
  bool first_rank_pawn_drops() const;
  bool can_drop(Color c, PieceType pt) const;
  bool has_exchange() const;
  PieceSet rescueFor(PieceType pt) const;
  CapturingRule capture_type() const;
  bool forced_jump_continuation() const;
  bool forced_jump_same_direction() const;
  EnclosingRule enclosing_drop() const;
  Bitboard drop_region(Color c) const;
  Bitboard drop_region(Color c, PieceType pt) const;
  bool sittuyin_rook_drop() const;
  PieceSet drop_opposite_color_types() const;
  PieceSet drop_opposite_color_types(Color c) const;
  bool drop_promoted() const;
  PieceSet drop_piece_types(PieceType pt) const;
  PieceSet symmetric_drop_types() const;
  PieceSet capture_drop_types() const;
  PieceSet drop_no_doubled() const;
  PieceSet drop_no_doubled(Color c) const;
  PieceSet promotion_pawn_types(Color c) const;
  PieceSet pawn_like_types(Color c) const;
  PieceSet en_passant_types(Color c) const;
  bool immobility_illegal() const;
  bool potions_enabled() const;
  PieceType potion_piece(Variant::PotionType type) const;
  bool can_cast_potion(Color c, Variant::PotionType type) const;
  Bitboard potion_zone(Color c, Variant::PotionType type) const;
  int potion_cooldown(Color c, Variant::PotionType type) const;
  Bitboard freeze_squares_from_freezers(Color c) const;
  Bitboard freeze_squares_from_freezers(Color c, const SimulatedMoveInfo* simulated) const;
  bool gating_move_blocks_occupancy(Move m) const;
  Bitboard freeze_squares() const;
  Bitboard freeze_squares(Color c) const;
  Bitboard freeze_squares(Color c, const SimulatedMoveInfo* simulated) const;
  Bitboard jump_squares(Color c) const;
  Bitboard freeze_zone_from_square(Square s) const;
  bool gating() const;
  bool gating_from_hand() const;
  PieceType gating_piece_after(Color c, PieceType pt) const;
  PieceType forced_gating_type(Color c, PieceType pt) const;
  bool walling() const;
  bool walling(Color c) const;
  WallingRule walling_rule() const;
  bool wall_or_move() const;
  Bitboard walling_region(Color c) const;
  Bitboard wall_target_mask(Color c, Square from, Square effectiveTo, Square blockedWallSq, Bitboard occupancyAfter) const;
  bool seirawan_gating() const;
  PotionContext setup_potion_context(Move m, Color us) const;
  bool analyze_push(Move m, PushInfo& info) const;
  bool commit_gates() const;
  bool cambodian_moves() const;
  Bitboard diagonal_lines() const;
  Square pawn_step(Square s, Color us, int steps) const;
  bool pass(Color c) const;
  bool has_setup_drop(Color c) const;
  bool pass_until_setup() const;
  bool pass_on_stalemate(Color c) const;
  bool multimove_pass(int ply) const;
  bool has_forced_jump_followup() const;
  Square forced_jump_square() const;
  bool has_auto_move() const;
  bool auto_move_turn(Color us) const;
  bool auto_move_active() const;
  Move forced_auto_move() const;
  Bitboard promoted_soldiers(Color c) const;
  bool makpong() const;
  EnclosingRule flip_enclosed_pieces() const;
  // winning conditions
  int n_move_rule() const;
  int n_move_rule_immediate() const;
  int n_move_hard_limit_rule() const;
  Value n_move_hard_limit_rule_value() const;
  int n_fold_rule() const;
  int n_fold_rule_immediate() const;
  Value stalemate_value(int ply = 0) const;
  Value stalemate_value_without_material_counting(int ply = 0) const;
  Value checkmate_value(int ply = 0) const;
  Value extinction_value(int ply = 0) const;
  Value extinction_value(Color c, int ply = 0) const;
  Value extinction_simul_value() const;
  bool extinction_claim() const;
  PieceSet extinction_piece_types() const;
  PieceSet extinction_piece_types(Color c) const;
  PieceSet extinction_must_appear() const;
  bool extinction_all_piece_types(Color c) const;
  bool extinction_single_piece() const;
  int extinction_piece_count() const;
  int extinction_piece_count(Color c) const;
  int extinction_opponent_piece_count() const;
  int extinction_opponent_piece_count(Color c) const;
  PieceSet pseudo_royal_types() const;
  int pseudo_royal_count() const;
  Value pseudo_royal_value(int ply = 0) const;
  PieceSet anti_royal_types() const;
  int anti_royal_count() const;
  bool anti_royal_self_capture_only() const;
  bool anti_royal_king_mutually_immune() const;
  bool extinction_pseudo_royal() const;
  PieceSet flag_piece_types(Color c) const;
  PieceType flag_piece(Color c) const;
  Bitboard flag_region(Color c) const;
  bool flag_move() const;
  bool flag_reached(Color c) const;
  bool check_counting() const;
  int connect_n() const;
  PieceSet connect_piece_types() const;
  bool connect_goal_by_type() const;
  const std::vector<PieceType>& connect_piece_goal_types(Color c) const;
  bool weak_diagonal_connect() const;
  const std::vector<Direction>& getConnectDirections() const;
  int connect_nxn() const;
  int collinear_n() const;
  int connect_group() const;
  Value connect_value() const;
  bool points_counting() const;
  bool pay_points_to_drop() const;
  PointsRule points_rule_captures() const;
  int points_goal() const;
  int points_count(Color c) const;
  int points_score_clamped(Color c) const;
  Value points_goal_value() const;
  Value points_goal_simul_value_by_most_points() const;
  Value points_goal_simul_value_by_mover() const;
  Value connect_goal_simul_value_by_mover() const;

  CheckCount checks_remaining(Color c) const;
  MaterialCounting material_counting() const;

  const MagicGeometry* magic_geometry() const {
    const Variant& v = var_ref();
    return v.magicGeometry ? v.magicGeometry.get() : current_magic_geometry;
  }

  template<PieceType Pt>
  Bitboard attacks_bb(Square s, Bitboard occupied = 0) const {
    return Stockfish::attacks_bb<Pt>(s, occupied, magic_geometry());
  }

  template<RiderType R>
  Bitboard rider_attacks_bb(Square s, Bitboard occupied = 0) const {
    return Stockfish::rider_attacks_bb<R>(s, occupied, magic_geometry());
  }

  Bitboard rider_attacks_bb(RiderType R, Square s, Bitboard occupied = 0) const {
    return Stockfish::rider_attacks_bb(R, s, occupied, magic_geometry(), var->potions);
  }

  Bitboard janggi_cannon_diagonal_targets(Square s, Bitboard occupied) const {
    return janggi_cannon_diagonal_targets(s, occupied, pieces(JANGGI_CANNON));
  }

  Bitboard janggi_cannon_diagonal_targets(Square s, Bitboard occupied, Bitboard janggiCannons) const {
    return rider_attacks_bb<RIDER_CANNON_DIAG>(s, occupied)
         & rider_attacks_bb<RIDER_CANNON_DIAG>(s, occupied & ~janggiCannons);
  }

  Bitboard attacks_bb(Color c, PieceType pt, Square s, Bitboard occupied) const {
    return Stockfish::attacks_bb(c, pt, s, occupied, magic_geometry(), var->potions);
  }

  template <bool Initial=false>
  Bitboard moves_bb(Color c, PieceType pt, Square s, Bitboard occupied) const {
    return Stockfish::moves_bb<Initial>(c, pt, s, occupied, magic_geometry(), var->potions);
  }

  Bitboard checker_evasion_targets(Color us, Square royalSq, Square checksq) const;

  CountingRule counting_rule() const;

  // Variant-specific properties
  int count_in_hand(PieceType pt) const;
  int count_in_hand(Color c, PieceType pt) const;
  int count_with_hand(Color c, PieceType pt) const;
  int count_in_prison(Color c, PieceType pt) const;
  bool prison_pawn_promotion() const;
  bool bikjang() const;
  bool virtual_drops() const;
  bool allow_virtual_drop(Color c, PieceType pt) const;

  // Position representation
  Bitboard pieces(PieceType pt = ALL_PIECES) const;
  Bitboard pieces_oriented_group(PieceType pt) const;
  Bitboard pieces(PieceType pt1, PieceType pt2) const;
  Bitboard pieces(Color c) const;
  Bitboard pieces(Color c, PieceType pt) const;
  Bitboard pieces(Color c, PieceSet pts) const;
  Bitboard pieces_oriented_group(Color c, PieceType pt) const;
  Bitboard pieces(Color c, PieceType pt1, PieceType pt2) const;
  Bitboard pieces(Color c, PieceType pt1, PieceType pt2, PieceType pt3) const;
  Bitboard major_pieces(Color c) const;
  Bitboard non_sliding_riders() const;
  Bitboard between_bb(Square s1, Square s2, PieceType pt = NO_PIECE_TYPE,
                      MoveModality modality = MODALITY_CAPTURE, bool initial = false) const;
  bool violates_mutual_hop_restriction(Square from, Square to, PieceType movePt) const;
  Color color_of_piece_at(Square s1, Square s2, PieceType pt) const;
  Piece piece_on(Square s) const;
  Piece piece_at(Square sq, Bitboard occupied) const;
  Piece unpromoted_piece_on(Square s) const;
  Bitboard ep_squares() const;
  Square castling_king_square(Color c) const;
  Bitboard gates(Color c) const;
  Square gate_square(Move m) const;
  bool empty(Square s) const;
  int count(Color c, PieceType pt) const;
  template<PieceType Pt> int count(Color c) const;
  template<PieceType Pt> int count() const;
  template<PieceType Pt> Square square(Color c) const;
  Square square(Color c, PieceType pt) const;
  bool is_on_semiopen_file(Color c, Square s) const;

  // Castling
  CastlingRights castling_rights(Color c) const;
  bool can_castle(CastlingRights cr) const;
  bool castling_impeded(CastlingRights cr) const;
  Square castling_rook_square(CastlingRights cr) const;

  // Checking
  Bitboard checkers() const;
  Bitboard evasion_checkers() const;
  Bitboard blockers_for_king(Color c) const;
  Bitboard check_squares(PieceType pt) const;
  Bitboard pinners(Color c) const;
  Bitboard checked_pseudo_royals(Color c) const;
  Bitboard checked_anti_royals(Color c) const;

  // Attacks to/from a given square
  Bitboard attackers_to(Square s) const;
  Bitboard attackers_to(Square s, Color c) const;
  Bitboard attackers_to(Square s, Bitboard occupied) const;
  Bitboard attackers_to(Square s, Bitboard occupied, Color c) const;
  Bitboard attackers_to(Square s, Bitboard occupied, Color c, Bitboard janggiCannons) const;
  Bitboard attackers_to(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                        const SimulatedMoveInfo* simulated) const;
  Bitboard attackers_to_king_without_freeze(Square s, Bitboard occupied, Color c,
                                            Bitboard janggiCannons,
                                            PieceType pt = NO_PIECE_TYPE) const;
  Bitboard attackers_to_king_without_freeze(Square s, Bitboard occupied, Color c,
                                            Bitboard janggiCannons, PieceType pt,
                                            const SimulatedMoveInfo* simulated) const;
  Bitboard attackers_to_king(Square s, Color c) const;
  Bitboard attackers_to_king(Square s, Bitboard occupied, Color c) const;
  Bitboard attackers_to_king(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                             PieceType pt = NO_PIECE_TYPE) const;
  Bitboard attackers_to_king(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                             PieceType pt, const SimulatedMoveInfo* simulated) const;
  Bitboard janggi_cannon_attackers_to_king(Square s, Bitboard occupied, Color c,
                                           Bitboard janggiCannons) const;
  Bitboard janggi_cannon_attackers_to_king(Square s, Bitboard occupied, Color c,
                                           Bitboard janggiCannons,
                                           const SimulatedMoveInfo* simulated) const;
  template <bool Initial=false, bool FilterMobility=true>
  Bitboard attacks_from(Color c, PieceType pt, Square s) const;
  template <bool Initial=false, bool FilterMobility=true>
  Bitboard attacks_from(Color c, PieceType pt, Square s, Bitboard occupancy) const;
  template <bool Initial=false>
  Bitboard moves_from(Color c, PieceType pt, Square s) const;
  template <bool Initial=false>
  Bitboard moves_from(Color c, PieceType pt, Square s, Bitboard occupancy) const;
  template <bool Initial=false>
  bool initial_attack_enabled(Color c, PieceType pt, Square s) const;
  template <bool Initial=false>
  bool initial_move_enabled(Color c, PieceType pt, Square s) const;
  template <MoveModality Modality, int Phase>
  Bitboard configured_wrapped_targets(const PieceInfo* pi, Color c, Square s, Bitboard occ, Bitboard occupiedAll, bool wrapFile, bool wrapRank) const;
  template <MoveModality Modality, int Phase>
  Bitboard configured_ordinary_targets(const PieceInfo* pi, Color c, Square s, Bitboard occ, Bitboard occupiedAll, PieceType movePt) const;
  Bitboard universal_hopper_potential_bb(PieceType pt, Square s) const;
  Bitboard push_targets_from(Color c, PieceType pt, Square s) const;
  Bitboard slider_blockers(Bitboard sliders, Square s, Bitboard& pinners, Color c) const;

  // Properties of moves
  bool legal(Move m) const;
  bool pseudo_legal(const Move m) const;
  SimulatedMoveInfo simulated_move_info(Move m, bool withEffects = true) const;
  bool virtual_drop(Move m) const;
  bool paired_drop(Move m) const;
  bool push_move(Move m) const;
  bool stepwise_pushing() const;
  bool capture(Move m) const;
  bool capture_or_promotion(Move m) const;
  bool is_jump_capture(Move m) const;
  Square capture_square(Square to) const;
  Square capture_square(Move m) const;
  Bitboard capture_squares(Move m) const;
  // For generated or otherwise validated moves; two-leg paths need no re-walk.
  Bitboard capture_squares_unchecked(Move m) const;
  bool matches_recapture_square(Move m, Square s) const;
  // Generic capture summary for move ordering: Position owns victim
  // knowledge (ordinary, en passant, locust, two-leg, effects) and reports
  // raw material value plus raw signed variant-points. MovePicker owns all
  // ordering weights (including the points multiplier).
  struct CaptureSummary {
      int value = 0;
      PieceType highestType = NO_PIECE_TYPE;
      int points = 0;
      int count = 0;
  };
  CaptureSummary capture_summary(Move m) const;
  // Direct victim squares: ordinary and jump captures follow capture_square(),
  // while two-leg moves may report both the bend and destination victims.
  Square secondary_drop_square(Move m) const;
  Square mirrored_pair_drop_square(Square s) const;
  Bitboard jump_capture_mask(Square from, Square to, Bitboard occupied) const;
  Bitboard jump_capture_mask(Square from, Square to) const;
  JumpCaptureInfo jump_capture_info(Square from, Square to) const;
  Square jump_capture_square(Square from, Square to, Bitboard occupied) const;
  Square jump_capture_square(Square from, Square to) const;
  bool gives_check(Move m) const;
  bool gives_check_impl(Move m) const;
  Piece moved_piece(Move m) const;
  bool is_clone_move(Move m) const;
  bool is_pull_move(Move m) const;
  bool is_swap_move(Move m) const;
  Piece captured_piece() const;
  Piece captured_piece(Move m) const;
  std::string piece_to_partner() const;
  PieceType committed_piece_type(Move m, bool castlingRook) const;

  // Piece specific
  bool pawn_passed(Color c, Square s) const;
  bool opposite_bishops() const;
  bool is_promoted(Square s) const;
  int  pawns_on_same_color_squares(Color c, Square s) const;

  // Doing and undoing moves
  void do_move(Move m, StateInfo& newSt, bool countNode = true);
  void undo_move(Move m);
  void fire_laser(Color us, Key& k, Square selectedEmitter = SQ_NONE);
  Bitboard laser_rotation_candidates(Color us) const;
  bool laser_portal_exit(Square entrance, Square& exit, Direction& direction) const;
  Direction orientation_to_direction(int orientation, bool diagonal) const;
  bool add_capture_transfer(StateInfo* state, Piece transferPiece, Key* k = nullptr);
  bool undo_capture_transfer(StateInfo* state, Piece transferPiece, Key* k = nullptr);
  bool simulate_capture_transfer(Key& k, Piece transferPiece, bool suppressedCaptureTransfer = false) const;
  CaptureTransferTarget capture_transfer_target(Piece transferPiece, bool suppressedCaptureTransfer) const;
  void apply_drop_hash_delta(Key& k, Move m, Piece pc, Color dropColor, PieceType exchanged,
                             Key* reserveKey = nullptr) const;
  void add_capture_points(StateInfo* state, Color us, Piece captured) const;
  void do_null_move(StateInfo& newSt);
  void undo_null_move();

  // Static Exchange Evaluation
  Value blast_see(Move m) const;
  bool see_ge(Move m, Value threshold = VALUE_ZERO) const;

  // Accessing hash keys
  Key key() const;
  Key material_key(EndgameEval e = EG_EVAL_CHESS) const;
  Key pawn_key() const;

  // Other properties of the position
  Color side_to_move() const;
  int game_ply() const;
  bool is_chess960() const;
  Thread* this_thread() const;
  bool is_immediate_game_end() const;
  bool is_immediate_game_end(Value& result, int ply = 0) const;
  bool has_legal_move() const;
  bool has_legal_move_ignoring_immediate_end() const;
  bool is_optional_game_end() const;
  bool is_optional_game_end(Value& result, int ply = 0, int countStarted = 0) const;
  bool is_game_end(Value& result, int ply = 0) const;
  Value material_counting_result() const;
  int connect_line_count(Color c) const;
  bool is_draw(int ply) const;
  bool has_game_cycle(int ply) const;
  bool has_repeated() const;
  bool see_pruning_unreliable() const;
  bool see_pruning_unreliable(Move m) const;
  bool see_pruning_unreliable(Move m, bool givesCheck) const;
  Bitboard chased() const;
  int count_limit(Color sideToCount) const;
  int board_honor_counting_ply(int countStarted) const;
  bool board_honor_counting_shorter(int countStarted) const;
  int counting_limit(int countStarted) const;
  int counting_ply(int countStarted) const;
  int rule50_count() const;
  Score psq_score() const;
  Value non_pawn_material(Color c) const;
  Value non_pawn_material() const;
  Bitboard not_moved_pieces(Color c) const;
  Bitboard wall_squares() const;
  Bitboard fog_area() const;

  // Position consistency check, for debugging
  bool pos_is_ok() const;
  bool material_key_is_ok() const;
  void refresh_state_derived(StateInfo* si) const;
  void flip();

  // Used by NNUE
  StateInfo* state() const;

  void put_piece(Piece pc, Square s, bool isPromoted = false, Piece unpromotedPc = NO_PIECE, bool markNotMoved = false);
  void remove_piece(Square s);

private:
  // detail::TwoLegPath appears here only in private helpers. The public
  // surface exposes stable semantics (capture_squares(), capture_summary(),
  // matches_recapture_square()). The two_leg.h include stays because hot-path
  // inline helpers (capture_square/capture_squares) need the complete walker
  // result type; the walker implementation itself lives in two_leg_impl.h and
  // is only included by position.cpp/movegen.cpp.
  detail::TwoLegPath resolve_two_leg_move(Move m) const;
  bool legal_without_mate_only_probe(Move m) const;
  Square auto_move_piece_square(Color us) const;
  Move forced_auto_move_for(Color us) const;
  bool sole_pseudo_royal_mated() const;
  void revalidate_ep_squares(Key& k, Color stm, Square to, Piece pc);
  bool extinction_met(Color c, Color claimSide, Bitboard removed = Bitboard(0)) const;
  bool lion_capture_legal(Move m, const detail::TwoLegPath& twoLegInfo, bool isCapture) const;
  Bitboard attackers_to_base(Square s, Bitboard occupied, Color c, Bitboard janggiCannons) const;
  Bitboard attackers_to_base(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                             const SimulatedMoveInfo* simulated) const;
  bool two_leg_promotion_zone(Color c, PieceType pt, Square from, Square to) const;
  bool two_leg_attacks_square(Color us, PieceType pt, Square from, Square target,
                               Bitboard occupied, Bitboard friendly) const;
  Bitboard two_leg_attackers_to(Square s, Bitboard occupied, Color c,
                                 const SimulatedMoveInfo* simulated = nullptr) const;
  // Initialization helpers (used while setting up a position)
  void set_castling_right(Color c, Square rfrom, bool saveUndo = false);
  void set_state(StateInfo* si) const;
  void recompute_state_hashes_and_material(StateInfo* si) const;
  Key compute_material_key() const;
  Key compute_piece_state_key() const;
  Bitboard compute_checkers_bb(Color side) const;
  Bitboard compute_checkers_bb(Color side, Bitboard evasionCheckers) const;
  Bitboard compute_evasion_checkers_bb(Color side) const;
  void set_check_info(StateInfo* si) const;
  bool compute_forced_jump_followup(Square s, int step = 0) const;
  // Exact witness check for the pseudo-legal continuation cache above: with
  // the restriction active, any non-pass legal move is a legal continuation.
  bool has_legal_jump_continuation() const;
  Key layout_key() const;
  bool violates_same_player_board_repetition(Move m) const;
  Key reserve_key() const;
  std::array<Bitboard, COLOR_NB> passive_blast_burners(Bitboard occupied) const;
  Bitboard passive_blast_removal_mask(const std::array<Bitboard, COLOR_NB>& burners, Bitboard occupied) const;
  Bitboard passive_blast_checkers(Color victim, Bitboard occupied) const;
  const Variant& var_ref() const;

  bool n_fold_game_end(Value& result, int ply, int target) const;
  Value stalemate_value_impl(int ply, bool apply_material_counting) const;

  // Other helpers
  void move_piece(Square from, Square to);
  void set_orientation(Square s, int orientation);
  Key piece_state_key(Square s) const;
  inline void update_piece_state_key(Square s) {
      if (st->move != MOVE_NONE && var->orientedPieceTypes)
          st->pieceStateKey ^= piece_state_key(s);
  }
  void apply_gravity(Key& k);
  Bitboard crush_ring_mask(int depth) const;
  bool apply_crush(Key& k);
  template<bool Do>
  void do_castling(Color us, Square from, Square& to, Square& rfrom, Square& rto);
  static Bitboard dynamic_slider_bb(const std::map<Direction,int>& directions,
                                    Square sq, Bitboard blockers,
                                    Bitboard occupiedAll, Color c,
                                    Bitboard ownPieces = 0,
                                    bool captureMode = true,
                                    bool includeOwnBlockedAttacks = true);
  static Bitboard max_slider_bb(const std::map<Direction, int>& directions,
                                Square sq, Bitboard occupied,
                                Bitboard boardMask,
                                Bitboard ownPieces, Color c,
                                bool captureMode,
                                bool includeOwnBlockedAttacks);
  static Bitboard wrapped_step_targets(const std::map<Direction, int>& directions,
                                       Color c, Square sq, Bitboard occupied,
                                       File maxFile, Rank maxRank,
                                       bool wrapFile, bool wrapRank,
                                       bool requireEmpty);
  static Bitboard wrapped_tuple_targets(const std::vector<std::pair<int, int>>& steps,
                                        Color c, Square sq, Bitboard occupied,
                                        File maxFile, Rank maxRank,
                                        bool wrapFile, bool wrapRank,
                                        bool requireEmpty);
  static Bitboard wrapped_tuple_rider_targets(const std::vector<PieceInfo::TupleRay>& rays,
                                              Color c, Square sq, Bitboard occupied,
                                              File maxFile, Rank maxRank,
                                              bool wrapFile, bool wrapRank,
                                              bool quietMode);
  static Bitboard wrapped_slider_targets(const std::map<Direction, int>& directions,
                                         Color c, Square sq, Bitboard occupied,
                                         File maxFile, Rank maxRank,
                                         bool wrapFile, bool wrapRank,
                                         bool quietMode);
  static Bitboard wrapped_dynamic_slider_targets(const std::map<Direction, int>& directions,
                                                 Color c, Square sq, Bitboard occupied,
                                                 Bitboard occupiedAll,
                                                 Bitboard ownPieces,
                                                 File maxFile, Rank maxRank,
                                                 bool wrapFile, bool wrapRank,
                                                 bool captureMode,
                                                 bool includeOwnBlockedAttacks);
  static Bitboard wrapped_max_slider_targets(const std::map<Direction, int>& directions,
                                             Color c, Square sq, Bitboard occupied,
                                             Bitboard ownPieces,
                                             File maxFile, Rank maxRank,
                                             bool wrapFile, bool wrapRank,
                                             bool captureMode,
                                             bool includeOwnBlockedAttacks);
  static Bitboard wrapped_hopper_targets(const std::map<Direction, int>& directions,
                                         Color c, Square sq, Bitboard occupied,
                                         File maxFile, Rank maxRank,
                                         bool wrapFile, bool wrapRank,
                                         bool quietMode);
  Bitboard hopper_targets(const std::map<Direction, int>& directions,
                          Color c, Square sq, Bitboard occupied,
                          bool quietMode) const;
  Bitboard hopper_immobility_potential(Color c, PieceType pt, Square sq) const;
  Bitboard wrapped_universal_hopper_targets(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                           Color c, Square sq, Bitboard occupied, Bitboard ownPieces,
                                           File maxFile, Rank maxRank,
                                           bool wrapFile, bool wrapRank,
                                           bool captureMode,
                                           bool includeOwnBlockedAttacks) const;
  bool is_lame_blocked(Square from, Square to, const PieceInfo::LameProfile& profile,
                       Bitboard occupied) const;
  Bitboard lame_leaper_bb(const std::map<Direction, PieceInfo::LameProfile>& profiles,
                          Square sq, Bitboard occupied, Color c, bool quietMode) const;
  static Bitboard wrapped_bent_rider_targets(bool griffon, Square sq, Bitboard occupied,
                                             File maxFile, Rank maxRank,
                                             bool wrapFile, bool wrapRank,
                                             bool quietMode);
  static Bitboard wrapped_leap_rider_targets(const std::map<Direction, int>& directions,
                                             Color c, Square sq, Bitboard occupied,
                                             File maxFile, Rank maxRank,
                                             bool wrapFile, bool wrapRank,
                                             bool quietMode);
  static Bitboard wrapped_rose_targets(Square sq, Bitboard occupied,
                                       File maxFile, Rank maxRank,
                                       bool wrapFile, bool wrapRank,
                                       bool quietMode);
  template<typename AdvanceFn, typename MidpointFn>
  Bitboard universal_hopper_targets_impl(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                         Square sq, Bitboard occupied,
                                         Bitboard ownPieces, Color c,
                                         bool captureMode,
                                         bool includeOwnBlockedAttacks,
                                         AdvanceFn advance,
                                         MidpointFn midpoint) const;
  template <bool Initial=false>
  Bitboard special_rider_bb(const PieceInfo* pi, MoveModality modality,
                            Square sq, Bitboard occupied, Bitboard occupiedAll,
                            Bitboard boardMask, Bitboard ownPieces,
                            Color c, bool captureMode,
                            bool includeOwnBlockedAttacks = false) const;
  Bitboard universal_hopper_bb(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                               Square sq, Bitboard occupied,
                               Bitboard ownPieces, Color c,
                               bool captureMode,
                               bool includeOwnBlockedAttacks = false) const;

  struct HopperSquareProps {
      bool isOccupied;
      bool isWall;
      bool isDead;
      bool isFriendly;
      bool isEnemy;
      PieceSet pcSet;
      uint8_t special;
  };

  struct HopperMoveDetails {
      Square primaryCaptureSq;
      Bitboard locustAllMask;
      bool isValid;
  };

  inline HopperSquareProps get_hopper_square_props(Square s, Bitboard occupied, Color friendlyColor, Piece pc) const;

  inline HopperMoveDetails resolve_hopper_move_details(Square from, Square to, Bitboard occupied) const;

  inline Bitboard capture_mask_from_hopper_details(const HopperMoveDetails& details,
                                                   Bitboard occupied) const;

  inline bool is_valid_hopper_destination(const PieceInfo::HopperProfile& profile, int hurdlesHit, int distToFirstHurdle, int distFromLastHurdle) const;

  // Data members
  Piece board[SQUARE_NB];
  Piece unpromotedBoard[SQUARE_NB];
  Bitboard byTypeBB[PIECE_TYPE_NB];
  Bitboard byColorBB[COLOR_NB];
  int pieceCount[PIECE_NB];
  int castlingRightsMask[SQUARE_NB];
  Square castlingRookSquare[CASTLING_RIGHT_NB];
  Bitboard castlingPath[CASTLING_RIGHT_NB];
  Thread* thisThread;
  StateInfo* st;
  int gamePly;
  Color sideToMove;
  Score psq;
  mutable Move simulatedMove = MOVE_NONE;
  mutable const SimulatedMoveInfo* simulatedInfo = nullptr;
  mutable bool checkingForcedAutoMoveLegality = false;
  mutable Move simulatedFreezeCacheMove = MOVE_NONE;
  mutable const StateInfo* simulatedFreezeCacheState = nullptr;
  mutable std::array<Bitboard, COLOR_NB> simulatedFreezeCacheFreezers = {};
  mutable std::array<Bitboard, COLOR_NB> simulatedFreezeCacheTargets = {};

  // variant-specific
  const Variant* var;
  bool searchLaserRotationFilter = false;
  bool tsumeMode;
  bool chess960;
  int pieceCountInHand[COLOR_NB][PIECE_TYPE_NB];
  int pieceCountInPrison[COLOR_NB][PIECE_TYPE_NB];
  Bitboard pawnCannotCheckZone[COLOR_NB];
  PieceType committedGates[COLOR_NB][FILE_NB];
  int priorityDropCountInHand[COLOR_NB];
  int virtualPieces;
  Bitboard promotedPieces;
  void add_to_hand(Piece pc);
  void remove_from_hand(Piece pc);
  int add_to_prison(Piece pc);
  int remove_from_prison(Piece pc);
  void updatePawnCheckZone();
  void drop_piece(Piece pc_hand, Piece pc_drop, Square s, PieceType exchange);
  void undrop_piece(Piece pc_hand, Square s, PieceType exchange);
  void commit_piece(Piece pc, File fl);
  PieceType uncommit_piece(Color cl, File fl);
  PieceType committed_piece_type(Color cl, File fl) const;
  bool has_committed_piece(Color cl, File fl) const;
  PieceType drop_committed_piece(Color cl, File fl);
  void swap_piece(Square from, Square to);
};

#ifndef _MSC_VER
static_assert(std::is_trivially_copyable_v<Position>);
#endif

extern std::ostream& operator<<(std::ostream& os, const Position& pos);

inline const Variant& Position::var_ref() const {
  assert(var != nullptr);
  return *var;
}

inline const Variant* Position::variant() const {
  return &var_ref();
}

inline Rank Position::max_rank() const {
  return var_ref().maxRank;
}

inline File Position::max_file() const {
  return var_ref().maxFile;
}

inline int Position::ranks() const {
  return var_ref().maxRank + 1;
}

inline int Position::files() const {
  return var_ref().maxFile + 1;
}

inline bool Position::two_boards() const {
  return var_ref().twoBoards;
}

inline Bitboard Position::board_bb() const {
  return board_size_bb(var_ref().maxFile, var_ref().maxRank) & ~(st->wallSquares | st->holeSquares);
}

inline Bitboard Position::dead_squares() const {
  return st->deadSquares;
}

inline Bitboard Position::hole_squares() const {
  return st->holeSquares;
}

inline Bitboard Position::board_bb(Color c, PieceType pt) const {
  return var_ref().mobilityRegion[c][pt] ? var_ref().mobilityRegion[c][pt] & board_bb() : board_bb();
}

inline PieceSet Position::piece_types() const {
  return var_ref().pieceTypes;
}

inline const std::string& Position::piece_to_char() const {
  return var_ref().pieceToChar;
}

inline const std::string& Position::piece_to_char_synonyms() const {
  return var_ref().pieceToCharSynonyms;
}

inline const std::string& Position::piece_symbol(Piece pc) const {
  return var_ref().piece_symbol(pc);
}

inline const std::string& Position::piece_symbol_synonym(Piece pc) const {
  return var_ref().piece_symbol_synonym(pc);
}

inline Piece Position::piece_from_symbol(const std::string& token) const {
  return var_ref().piece_from_symbol(token);
}

inline PieceType Position::piece_type_from_symbol(const std::string& token) const {
  return var_ref().piece_type_from_symbol(token);
}

inline Bitboard Position::promotion_zone(Color c) const {
  const auto& region = var_ref().promotionRegion.get(c);
  if (!region.anySet())
      return region.fallback;

  Bitboard zone = 0;
  for (PieceSet ps = promotion_piece_types(c); ps; )
  {
      PieceType pt = pop_lsb(ps);
      zone |= promotion_result_zone(c, pt);
  }
  for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
      if (PieceType promoted = promoted_piece_type(pt); promoted != NO_PIECE_TYPE)
          zone |= promotion_result_zone(c, promoted);
  return zone;
}

inline Bitboard Position::promotion_zone(Color c, PieceType pt) const {
  assert(pt != NO_PIECE_TYPE);
  if (promotion_pawn_types(c) & piece_set(pt))
      return promotion_zone(c);
  if (PieceType promoted = promoted_piece_type(pt); promoted != NO_PIECE_TYPE)
      return promotion_result_zone(c, promoted);
  return var_ref().promotionRegion.get(c).hasFallback()
       ? var_ref().promotionRegion.get(c).fallback
       : Bitboard(0);
}

inline Bitboard Position::promotion_result_zone(Color c, PieceType pt) const {
  assert(pt != NO_PIECE_TYPE);
  const auto& region = var_ref().promotionRegion.get(c);
  const char pieceChar = piece_to_char()[pt];
  return region.hasExplicitPiece(pieceChar) ? region.explicitBoardOfPiece(pieceChar)
                                            : region.hasFallback() ? region.fallback : Bitboard(0);
}

inline Bitboard Position::promotion_zone(Piece p) const {
  assert(p != NO_PIECE);
  return promotion_zone(color_of(p), type_of(p));
}

inline Bitboard Position::mandatory_promotion_zone(Color c) const {
  return var_ref().mandatoryPromotionRegion[c];
}

inline Bitboard Position::mandatory_promotion_zone(Color c, PieceType pt) const {
  return mandatory_promotion_zone(c) & promotion_zone(c, pt);
}

inline Bitboard Position::mandatory_promotion_zone(Piece p) const {
  assert(p != NO_PIECE);
  return mandatory_promotion_zone(color_of(p), type_of(p));
}

inline Square Position::promotion_square(Color c, Square s) const {
  // Return the nearest promotion-zone square for the piece currently on `s`,
  // searching along color `c`'s forward file. Callers should pass a square
  // occupied by a piece of color `c`; empty or mismatched squares return SQ_NONE.
  Piece p = piece_on(s);
  if (p == NO_PIECE || color_of(p) != c) return SQ_NONE;
  Bitboard b = promotion_zone(p) & forward_file_bb(c, s) & board_bb();
  return !b ? SQ_NONE : c == WHITE ? lsb(b) : msb(b);
}

inline PieceType Position::main_promotion_pawn_type(Color c) const {
  return var_ref().mainPromotionPawnType[c];
}

inline PieceSet Position::promotion_piece_types(Color c) const {
  return var_ref().promotionPieceTypes.get(c);
}

inline PieceSet Position::promotion_piece_types(Color c, Square s) const {
  if (s == SQ_NONE)
      return promotion_piece_types(c);

  PieceSet result = promotion_piece_types(c);
  const auto& region = var_ref().promotionRegion.get(c);
  if (!region.anySet())
      return result;

  for (PieceSet ps = result; ps; )
  {
      PieceType pt = pop_lsb(ps);
      if (!(promotion_result_zone(c, pt) & s))
          result &= ~piece_set(pt);
  }
  return result;
}

inline bool Position::sittuyin_promotion() const {
  return var_ref().sittuyinPromotion;
}

inline bool Position::laser_game() const {
  return var_ref().laserGame;
}

inline bool Position::is_oriented(PieceType pt) const {
  return var_ref().is_oriented(pt);
}

inline int Position::orientation_on(Square s) const {
  assert(is_ok(s));
  return int(bool(st->orientationBB[0] & s))
       | (int(bool(st->orientationBB[1] & s)) << 1);
}

inline int Position::promotion_limit(PieceType pt) const {
  return var_ref().promotionLimit[pt];
}

inline bool Position::promotion_allowed(Color c, PieceType pt) const {
  if (promotion_limit(pt) && promotion_limit(pt) <= count(c, pt))
      return false;
  if (var->promotionSteal && count(~c, pt) == 0)
      return false;
  if ((var->promotionRequireInHand || var->promotionConsumeInHand) && count_in_hand(c, pt) <= 0)
      return false;
  // Single-royal policy (mirrors the startFen check): outside extinction or
  // pseudo-royal coverage, a promotion must not field two actual royals.
  // Board counts only; no shipped path accumulates pocket royals mid-game.
  if (var->extinctionValue.get(c) == VALUE_NONE && !var->pseudoRoyalTypes)
  {
      const bool distinctKingType = var->kingType != NO_PIECE_TYPE && var->kingType != KING;
      const int kingsAfter = count(c, KING) + (pt == KING ? 1 : 0);
      const int kingTypesAfter = !distinctKingType ? kingsAfter
                               : count(c, var->kingType) + (pt == var->kingType ? 1 : 0);
      if (kingsAfter > 1 || (kingsAfter == 0 && kingTypesAfter > 1))
          return false;
  }
  return true;
}

inline bool Position::promotion_allowed(Color c, PieceType pt, Square s) const {
  return ((pt == promoted_piece_type(PAWN))
          ? bool(promotion_zone(c, PAWN) & s)
          : bool(promotion_piece_types(c, s) & piece_set(pt)))
      && promotion_allowed(c, pt);
}

inline PieceType Position::promoted_piece_type(PieceType pt) const {
  return var_ref().promotedPieceType[pt];
}

inline bool Position::piece_promotion_on_capture() const {
  return var_ref().piecePromotionOnCapture;
}

inline bool Position::mandatory_pawn_promotion() const {
  return var_ref().mandatoryPawnPromotion.get(side_to_move());
}

inline bool Position::mandatory_piece_promotion() const {
  assert(var != nullptr);
  return var->mandatoryPiecePromotion.get(side_to_move());
}

inline bool Position::piece_demotion() const {
  assert(var != nullptr);
  return var->pieceDemotion;
}

inline PieceType Position::capture_demoted_piece_type(PieceType pt) const {
  return var_ref().captureDemotedPieceType[pt];
}

inline bool Position::capture_demotion() const {
  assert(var != nullptr);
  return var->captureDemotion;
}

inline bool Position::blast_on_capture() const {
  assert(var != nullptr);
  return var->blastOnCapture;
}

inline bool Position::blast_on_capture(Move m) const {
  return blast_on_capture(moved_piece(m), captured_piece(m));
}

inline bool Position::blast_on_capture(Piece mover, Piece captured) const {
  assert(var != nullptr);
  if (var->blastOnCapture)
      return true;
  if (!var->blastOnSameTypeCapture || mover == NO_PIECE || captured == NO_PIECE)
      return false;
  return type_of(captured) == type_of(mover);
}

inline bool Position::blast_on_move() const {
  assert(var != nullptr);
  return var->blastOnMove;
}

inline bool Position::blast_on_self_destruct() const {
  assert(var != nullptr);
  return var->blastOnSelfDestruct;
}

inline bool Position::blast_promotion() const {
  assert(var != nullptr);
  return var->blastPromotion;
}

inline bool Position::blast_center() const {
  assert(var != nullptr);
  return var->blastPatternCenter;
}

inline bool Position::blast_has_noncenter() const {
  assert(var != nullptr);
  return var->blastPatternHasNonCenter;
}

inline bool Position::blast_on_capture_mover_center() const {
  assert(var != nullptr);
  return var->blastOnCaptureMoverCenter;
}

inline PieceSet Position::blast_immune_types() const {
  assert(var != nullptr);
  return var->blastImmuneTypes;
}

inline PieceSet Position::death_on_capture_types() const {
  assert(var != nullptr);
  return var->deathOnCaptureTypes;
}

inline Bitboard Position::blast_immune_bb() const {
    Bitboard blastImmune = 0;
    for (PieceSet ps = blast_immune_types(); ps;) {
        PieceType pt = pop_lsb(ps);
        blastImmune |= pieces(pt);
    }
    return blastImmune;
}

inline Bitboard Position::blast_pattern(Square to) const {
    return var->blastPatternMask[to];
}

inline Bitboard Position::blast_squares(Square to) const {
    Bitboard blastImmune = blast_immune_bb();
    Bitboard blastPattern = blast_pattern(to);
    Bitboard relevantPieces = (pieces(WHITE) | pieces(BLACK)) ^ pieces(PAWN);
    Bitboard blastArea = (blastPattern & relevantPieces) | (blast_center() ? square_bb(to) : Bitboard(0));

    return blastArea & (pieces() ^ blastImmune);
}

inline int Position::remove_connect_n() const {
  assert(var != nullptr);
  return var->removeConnectN;
}

inline bool Position::remove_connect_n_by_type() const {
  assert(var != nullptr);
  return var->removeConnectNByType;
}

inline int Position::crush_turns() const {
  assert(var != nullptr);
  return var->crushTurns;
}

inline int Position::crush_limit() const {
  assert(var != nullptr);
  return var->crushLimit;
}

inline bool Position::crush_enabled() const {
  return crush_turns() > 0;
}

inline bool Position::crush_active_at(int ply, int crushTurns, int crushLimit) {
  return crushTurns > 0
      && (crushLimit <= 0 || ply / (2 * crushTurns) < crushLimit);
}

inline bool Position::crush_active() const {
  return crush_active_at(gamePly, crush_turns(), crush_limit());
}

inline bool Position::crush_due_at(int ply) const {
  const int turns = crush_turns();
  if (turns <= 0 || ply <= 0)
      return false;
  const int period = 2 * turns;
  if (ply % period != 0)
      return false;
  const int limit = crush_limit();
  // <= lets the final allowed collapse fire at ply == period * limit, while
  // crush_active_at() uses < so phase-key mixing stops at that same ply.
  return limit <= 0 || ply / period <= limit;
}

inline bool Position::crush_due_now() const {
  return crush_due_at(gamePly);
}

inline bool Position::crush_due_next() const {
  return crush_due_at(gamePly + 1);
}

inline PieceSet Position::mutually_immune_types() const {
  assert(var != nullptr);
  return var->mutuallyImmuneTypes;
}

inline bool Position::surround_capture_opposite() const {
  assert(var != nullptr);
  return var->surroundCaptureOpposite;
}

inline bool Position::surround_capture_intervene() const {
  assert(var != nullptr);
  return var->surroundCaptureIntervene;
}

inline bool Position::surround_capture_edge() const {
  assert(var != nullptr);
  return var->surroundCaptureEdge;
}

inline Bitboard Position::surround_capture_max_region() const {
  assert(var != nullptr);
  return var->surroundCaptureMaxRegion;
}

inline Bitboard Position::surround_capture_hostile_region() const {
  assert(var != nullptr);
  return var->surroundCaptureHostileRegion;
}

inline EndgameEval Position::endgame_eval() const {
  assert(var != nullptr);
  return !count_in_hand(ALL_PIECES) && (var->endgameEval != EG_EVAL_CHESS || (count<KING>(WHITE) == 1 && count<KING>(BLACK) == 1)) ? var->endgameEval : NO_EG_EVAL;
}

inline Bitboard Position::double_step_region(Color c) const {
  assert(var != nullptr);
  return var->doubleStepRegion.get(c).fallback;
}

inline Bitboard Position::double_step_region(Color c, PieceType pt) const {
    assert(var != nullptr);
    assert(pt != NO_PIECE_TYPE);
    return var->doubleStepRegion.get(c).boardOfPiece(piece_to_char()[pt]);
}

inline Bitboard Position::double_step_region(Piece p) const {
    assert(var != nullptr);
    assert(p != NO_PIECE);
    return double_step_region(color_of(p), type_of(p));
}

inline Bitboard Position::triple_step_region(Color c) const {
  assert(var != nullptr);
  return var->tripleStepRegion.get(c).fallback;
}

inline Bitboard Position::triple_step_region(Color c, PieceType pt) const {
    assert(var != nullptr);
    assert(pt != NO_PIECE_TYPE);
    return var->tripleStepRegion.get(c).boardOfPiece(piece_to_char()[pt]);
}

inline Bitboard Position::triple_step_region(Piece p) const {
    assert(var != nullptr);
    assert(p != NO_PIECE);
    return triple_step_region(color_of(p), type_of(p));
}

template <bool Initial>
inline bool Position::initial_attack_enabled(Color c, PieceType pt, Square s) const {
    const bool usesGenericPawnLikeInitialAttackHelper =
           pt == PAWN || (pawn_like_types(c) & piece_set(pt));
    const Bitboard initialAttackRegion = usesGenericPawnLikeInitialAttackHelper
                                       ? double_step_region(c, pt)
                                       : var->doubleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    return (initialAttackRegion & s) && (Initial || (initialAttackRegion == AllSquares) || (not_moved_pieces(c) & s));
}

template <bool Initial>
inline bool Position::initial_move_enabled(Color c, PieceType pt, Square s) const {
    const Bitboard explicitTripleStepRegion = var->tripleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    const Bitboard explicitDoubleStepRegion = var->doubleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    const bool usesGenericPawnLikeInitialMoveHelper =
           (pt == PAWN || (pawn_like_types(c) & piece_set(pt)))
        && !explicitTripleStepRegion
        && !explicitDoubleStepRegion;
    const Bitboard initialMoveRegion = usesGenericPawnLikeInitialMoveHelper
                                     ? double_step_region(c, pt)
                                     : var->doubleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    return (initialMoveRegion & s) && (Initial || (initialMoveRegion == AllSquares) || (this->not_moved_pieces(c) & s));
}

template <MoveModality Modality, int Phase>
inline Bitboard Position::configured_wrapped_targets(const PieceInfo* pi, Color c, Square s, Bitboard occ, Bitboard occupiedAll, bool wrapFile, bool wrapRank) const {
    Bitboard b = 0;
    constexpr bool quietMode = Modality == MODALITY_QUIET;

    b |= wrapped_step_targets(pi->steps[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    b |= wrapped_tuple_targets(pi->tupleSteps[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    b |= wrapped_tuple_rider_targets(pi->tupleSlider[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    b |= wrapped_slider_targets(pi->slider[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    if (pi->has_runtime_rider_augment())
    {
        b |= wrapped_dynamic_slider_targets(pi->slider[Phase][Modality], c, s, occ, occupiedAll, pieces(c), max_file(), max_rank(), wrapFile, wrapRank, !quietMode, !quietMode);
        b |= wrapped_max_slider_targets(pi->slider[Phase][Modality], c, s, occ, pieces(c), max_file(), max_rank(), wrapFile, wrapRank, !quietMode, !quietMode);
    }
    b |= wrapped_hopper_targets(pi->hopper[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    b |= wrapped_universal_hopper_targets(pi->universalHopper[Phase][Modality], c, s, occ, pieces(c), max_file(), max_rank(), wrapFile, wrapRank, !quietMode, !quietMode);
    b |= lame_leaper_bb(pi->stepsLame[Phase][Modality], s, occ, c, quietMode);

    if (pi->griffon[Phase][Modality])
        b |= wrapped_bent_rider_targets(true, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    if (pi->manticore[Phase][Modality])
        b |= wrapped_bent_rider_targets(false, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    b |= wrapped_leap_rider_targets(pi->leapRider[Phase][Modality], c, s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);
    if (pi->rose[Phase][Modality])
        b |= wrapped_rose_targets(s, occ, max_file(), max_rank(), wrapFile, wrapRank, quietMode);

    return b;
}

template <MoveModality Modality, int Phase>
inline Bitboard Position::configured_ordinary_targets(const PieceInfo* pi, Color c, Square s, Bitboard occ, Bitboard occupiedAll, PieceType movePt) const {
    Bitboard b = 0;
    constexpr bool quietMode = Modality == MODALITY_QUIET;

    if constexpr (Phase == 1 && quietMode)
    {
        b |= moves_bb<true>(c, movePt, s, occ);
    }

    b |= special_rider_bb<Phase == 1>(pi, Modality, s, occ, occupiedAll, board_bb(), pieces(c), c, !quietMode, !quietMode);
    if constexpr (Phase == 0 || quietMode)
    {
        b |= hopper_targets(pi->hopper[Phase][Modality], c, s, occ, quietMode);
    }
    if (pi->has_custom_lame(Phase, Modality))
        b |= lame_leaper_bb(pi->stepsLame[Phase][Modality], s, occ, c, quietMode);

    return b;
}

inline bool Position::castling_enabled() const {
  assert(var != nullptr);
  return var->castling;
}

inline bool Position::castling_dropped_piece() const {
  assert(var != nullptr);
  return var->castlingDroppedPiece;
}

inline File Position::castling_kingside_file() const {
  assert(var != nullptr);
  return var->castlingKingsideFile;
}

inline File Position::castling_queenside_file() const {
  assert(var != nullptr);
  return var->castlingQueensideFile;
}

inline Rank Position::castling_rank(Color c) const {
  assert(var != nullptr);
  return relative_rank(c, var->castlingRank, max_rank());
}

inline void Position::castling_destinations(Color us, Square kingFrom, Square rookFrom, Square& kingTo, Square& rookTo) const {
  bool kingSide = rookFrom > kingFrom;
  kingTo = make_square(kingSide ? castling_kingside_file() : castling_queenside_file(), castling_rank(us));
  rookTo = kingTo + (kingSide ? WEST : EAST);
}

inline File Position::castling_king_file() const {
  assert(var != nullptr);
  return var->castlingKingFile;
}

inline PieceType Position::castling_king_piece(Color c) const {
  assert(var != nullptr);
  return var->castlingKingPiece[c];
}

inline PieceSet Position::castling_rook_pieces(Color c) const {
  assert(var != nullptr);
  return var->castlingRookPieces[c];
}

inline PieceType Position::king_type() const {
  assert(var != nullptr);
  return var->kingType;
}

inline PieceType Position::royal_piece_type(Color c) const {
  // Prefer a physical KING when present. Variants like Xiangqi/Janggi often
  // keep a physical KING on board while kingType() encodes movement semantics.
  if (count(c, KING) == 1)
      return KING;
  PieceType pt = king_type();
  if (pt != NO_PIECE_TYPE && count(c, pt) == 1)
      return pt;
  // Fallback: no uniquely identifiable royal found for this side.
  return NO_PIECE_TYPE;
}

inline bool Position::is_actual_runtime_royal(Color c, PieceType pt) const {
  const Variant& v = var_ref();
  if (pt == NO_PIECE_TYPE || !(v.pieceTypes & piece_set(pt)))
      return false;
  if (pt == royal_piece_type(c))
      return true;
  return (flag_piece_types(c) & pt) && v.flagPieceSafe;
}

inline bool Position::is_uncapturable_royal_square(Color c, Square s) const {
  Square rs = royal_square(c);
  return rs != SQ_NONE && rs == s;
}

inline Square Position::royal_square(Color c) const {
  PieceType pt = royal_piece_type(c);
  return pt != NO_PIECE_TYPE ? square(c, pt) : SQ_NONE;
}

inline PieceType Position::nnue_king() const {
  assert(var != nullptr);
  return var->nnueKing;
}

inline Square Position::nnue_king_square(Color c) const {
  return nnue_king() ? square(c, nnue_king()) : SQ_NONE;
}

inline bool Position::nnue_use_pockets() const {
  assert(var != nullptr);
  return var->nnueUsePockets;
}

inline bool Position::nnue_applicable() const {
  // Do not use NNUE during setup phases (placement, sittuyin)
  return (!count_in_hand(ALL_PIECES) || nnue_use_pockets() || !must_drop())
         && !virtualPieces
         && capture_type() != PRISON
         && (!nnue_king() || (count(WHITE, nnue_king()) == 1 && count(BLACK, nnue_king()) == 1));
}

inline int Position::nnue_piece_square_index(Color perspective, Piece pc) const {
  assert(var != nullptr);
  return var->pieceSquareIndex[perspective][pc];
}

inline int Position::nnue_piece_hand_index(Color perspective, Piece pc) const {
  assert(var != nullptr);
  return var->pieceHandIndex[perspective][pc];
}

inline int Position::nnue_king_square_index(Square ksq) const {
  assert(var != nullptr);
  return var->kingSquareIndex[ksq];
}

inline int Position::nnue_wall_index_base() const {
  assert(var != nullptr);
  return var->nnueWallIndexBase;
}

inline int Position::nnue_points_index_base() const {
  assert(var != nullptr);
  return var->nnuePointsIndexBase;
}

inline int Position::nnue_points_score_planes() const {
  assert(var != nullptr);
  return var->nnuePointsScorePlanes;
}

inline int Position::nnue_points_check_planes() const {
  assert(var != nullptr);
  return var->nnuePointsCheckPlanes;
}

inline int Position::nnue_potion_zone_index_base() const {
  assert(var != nullptr);
  return var->nnuePotionZoneIndexBase;
}

inline int Position::nnue_potion_cooldown_index_base() const {
  assert(var != nullptr);
  return var->nnuePotionCooldownIndexBase;
}

inline bool Position::checking_permitted() const {
  assert(var != nullptr);
  return var->checking != CheckingRule::FORBIDDEN;
}

inline bool Position::mate_only_checks() const {
  assert(var != nullptr);
  return var->checking == CheckingRule::MATE_ONLY;
}

inline bool Position::allow_checks() const {
  assert(var != nullptr);
  return var->allowChecks;
}

inline bool Position::castling_ignore_check() const {
  assert(var != nullptr);
  return var->castlingIgnoreCheck;
}

inline bool Position::free_drops() const {
  assert(var != nullptr);
  return var->freeDrops;
}

inline bool Position::fast_attacks() const {
  assert(var != nullptr);
  return var->fastAttacks && !topology_wraps();
}

inline bool Position::fast_attacks2() const {
  assert(var != nullptr);
  return var->fastAttacks2 && !topology_wraps();
}

inline bool Position::wraps_files() const {
  assert(var != nullptr);
  return var->cylindrical || var->toroidal;
}

inline bool Position::wraps_ranks() const {
  assert(var != nullptr);
  return var->toroidal;
}

inline bool Position::topology_wraps() const {
  return wraps_files() || wraps_ranks();
}

inline bool Position::is_hex_board() const {
  assert(var != nullptr);
  return var->hexBoard;
}

inline bool Position::drop_checks() const {
  assert(var != nullptr);
  return var->dropChecks.get(side_to_move());
}

inline bool Position::drop_mates() const {
  assert(var != nullptr);
  return var->dropMates.get(side_to_move());
}

inline PieceSet Position::drop_no_checkmate_types() const {
  return drop_no_checkmate_types(side_to_move());
}

inline PieceSet Position::drop_no_checkmate_types(Color c) const {
  assert(var != nullptr);
  return var->dropNoCheckmate.get(c);
}

inline bool Position::self_capture() const {
  assert(var != nullptr);
  Color us = side_to_move();
  if (var->selfCaptureTypes.has_override(us))
      return var->selfCaptureTypes.get(us) != NO_PIECE_SET;
  if (var->selfCapture.has_override(us))
      return var->selfCapture.get(us);
  if (var->selfCaptureTypes.global_value() != NO_PIECE_SET)
      return var->selfCaptureTypes.get(us) != NO_PIECE_SET;
  return var->selfCapture.global_value();
}

inline bool Position::self_capture(PieceType pt) const {
  assert(var != nullptr);
  Color us = side_to_move();
  if (var->selfCaptureTypes.has_override(us))
      return bool(var->selfCaptureTypes.get(us) & piece_set(pt));
  if (var->selfCapture.has_override(us))
      return var->selfCapture.get(us);
  if (var->selfCaptureTypes.global_value() != NO_PIECE_SET)
      return bool(var->selfCaptureTypes.get(us) & piece_set(pt));
  return self_capture();
}

inline bool Position::rifle_capture() const {
  assert(var != nullptr);
  return var->rifleCapture;
}

inline bool Position::rifle_capture(Piece pc) const {
  if (pc == NO_PIECE)
      return false;

  const PieceInfo* info = pieceMap.get(type_of(pc));
  return rifle_capture() || (info && info->rifleCapture);
}

inline bool Position::rifle_capture(Move m) const {
  return rifle_capture(moved_piece(m));
}

inline int Position::pushing_strength(PieceType pt) const {
  assert(var != nullptr);
  return var->pushingStrength[pt];
}

inline bool Position::has_pushing() const {
  assert(var != nullptr);
  for (PieceSet ps = piece_types(); ps; )
      if (pushing_strength(pop_lsb(ps)) > 0)
          return true;
  return false;
}

inline int Position::pulling_strength(PieceType pt) const {
  assert(var != nullptr);
  return var->pullingStrength[pt];
}

inline bool Position::has_pulling() const {
  assert(var != nullptr);
  for (PieceSet ps = piece_types(); ps; )
      if (pulling_strength(pop_lsb(ps)) > 0)
          return true;
  return false;
}

inline PieceSet Position::adjacent_swap_move_types() const {
  assert(var != nullptr);
  return var->adjacentSwapMoveTypes;
}

inline bool Position::has_adjacent_swapping() const {
  return adjacent_swap_move_types() != NO_PIECE_SET;
}

inline bool Position::adjacent_swap_requires_empty_neighbor() const {
  assert(var != nullptr);
  return var->adjacentSwapRequiresEmptyNeighbor;
}

inline bool Position::swap_no_immediate_return() const {
  assert(var != nullptr);
  return var->swapNoImmediateReturn;
}

inline int Position::swap_forbidden_plies() const {
  assert(var != nullptr);
  return var->swapForbiddenPlies;
}

inline PushFirstColor Position::push_first_color() const {
  assert(var != nullptr);
  return var->pushFirstColor;
}

inline PushRemoval Position::pushing_removes() const {
  assert(var != nullptr);
  return var->pushingRemoves;
}

inline bool Position::push_chain_enemy_only() const {
  assert(var != nullptr);
  return var->pushChainEnemyOnly;
}

inline bool Position::push_capture_against_friendly_blocker() const {
  assert(var != nullptr);
  return var->pushCaptureAgainstFriendlyBlocker;
}

inline bool Position::push_no_immediate_return() const {
  assert(var != nullptr);
  return var->pushNoImmediateReturn;
}

inline bool Position::stepwise_pushing() const {
  assert(var != nullptr);
  return var->stepwisePushing;
}

inline PieceSet Position::edge_insert_types() const {
  assert(var != nullptr);
  return var->edgeInsertTypes;
}

inline bool Position::edge_insert_only() const {
  assert(var != nullptr);
  return var->edgeInsertOnly;
}

inline bool Position::edge_insert_opponent_ejection_lock() const {
  assert(var != nullptr);
  return var->edgeInsertOpponentEjectionLock;
}

inline Bitboard Position::edge_insert_locks(Color c) const {
  assert(var != nullptr);
  return st->edgeInsertLocks[c];
}

inline Bitboard Position::edge_insert_lock_entries(Color c, Square ejected) const {
  if (!is_ok(ejected))
      return Bitboard(0);

  Bitboard entries = edge_insert_region(c) & board_bb();
  Bitboard locks = 0;
  if (edge_insert_from_top(c) || edge_insert_from_bottom(c))
      locks |= entries & file_bb(file_of(ejected));
  if (edge_insert_from_left(c) || edge_insert_from_right(c))
      locks |= entries & rank_bb(rank_of(ejected));
  return locks;
}

inline Bitboard Position::edge_insert_region(Color c) const {
  assert(var != nullptr);
  return var->edgeInsertRegion.get(c);
}

inline bool Position::edge_insert_from_top(Color c) const {
  assert(var != nullptr);
  return var->edgeInsertFromTop.get(c);
}

inline bool Position::edge_insert_from_bottom(Color c) const {
  assert(var != nullptr);
  return var->edgeInsertFromBottom.get(c);
}

inline bool Position::edge_insert_from_left(Color c) const {
  assert(var != nullptr);
  return var->edgeInsertFromLeft.get(c);
}

inline bool Position::edge_insert_from_right(Color c) const {
  return var_ref().edgeInsertFromRight.get(c);
}

inline bool Position::edge_insert_direction_ok(Color us, Square from, Square to) const {
  if (!is_ok(from) || !is_ok(to))
      return false;

  int df = int(file_of(from)) - int(file_of(to));
  int dr = int(rank_of(from)) - int(rank_of(to));
  if (std::abs(df) + std::abs(dr) != 1)
      return false;

  if (df == 0 && dr == -1)
      return edge_insert_from_top(us) && rank_of(to) == max_rank();
  if (df == 0 && dr == 1)
      return edge_insert_from_bottom(us) && rank_of(to) == RANK_1;
  if (df == 1 && dr == 0)
      return edge_insert_from_left(us) && file_of(to) == FILE_A;
  if (df == -1 && dr == 0)
      return edge_insert_from_right(us) && file_of(to) == max_file();

  return false;
}

inline bool Position::capture_morph() const {
  assert(var != nullptr);
  return var->captureMorph;
}

inline bool Position::rex_exclusive_morph() const {
  assert(var != nullptr);
  return var->rexExclusiveMorph;
}

inline bool Position::must_capture() const {
  assert(var != nullptr);
  return var->mustCapture.get(side_to_move());
}

inline bool Position::must_capture_en_passant() const {
  assert(var != nullptr);
  return var->mustCaptureEnPassant.get(side_to_move());
}

inline bool Position::has_capture() const {
  // Check for cached value
  if (st->legalCapture != NO_VALUE)
      return st->legalCapture == VALUE_TRUE;
  if (evasion_checkers())
  {
      for (const auto& m : MoveList<EVASION_CANDIDATES>(*this))
          if (capture(m) && legal(m))
          {
              st->legalCapture = VALUE_TRUE;
              return true;
          }
  }
  else
  {
      for (const auto& mcap : MoveList<CAPTURES>(*this))
          if (capture(mcap) && legal(mcap))
          {
              st->legalCapture = VALUE_TRUE;
              return true;
          }
  }
  st->legalCapture = VALUE_FALSE;
  return false;
}

inline bool Position::has_en_passant_capture() const {
  if (st->legalEnPassant != NO_VALUE)
      return st->legalEnPassant == VALUE_TRUE;
  if (evasion_checkers())
  {
      for (const auto& m : MoveList<EVASION_CANDIDATES>(*this))
          if (type_of(m) == EN_PASSANT && legal(m))
          {
              st->legalEnPassant = VALUE_TRUE;
              return true;
          }
  }
  else
  {
      for (const auto& mcap : MoveList<CAPTURES>(*this))
          if (type_of(mcap) == EN_PASSANT && legal(mcap))
          {
              st->legalEnPassant = VALUE_TRUE;
              return true;
          }
  }
  st->legalEnPassant = VALUE_FALSE;
  return false;
}

inline bool Position::must_drop() const {
  assert(var != nullptr);
  return var->mustDrop.get(side_to_move());
}

inline PieceType Position::must_drop_type() const {
  assert(var != nullptr);
  return var->mustDropType.get(side_to_move());
}

inline bool Position::opening_self_removal() const {
  assert(var != nullptr);
  return var->openingSelfRemoval;
}

inline bool Position::in_opening_self_removal_phase() const {
  return opening_self_removal() && gamePly < 2;
}

inline Bitboard Position::opening_self_removal_targets(Color c) const {
  if (!opening_self_removal() || gamePly >= 2)
      return Bitboard(0);

  Bitboard targets = pieces(c) & var->openingSelfRemovalRegion.get(c);
  if (gamePly == 1 && var->openingSelfRemovalAdjacentToLast)
  {
      Move lastMove = st->move;
      Square lastSq = is_ok(lastMove) ? from_sq(lastMove) : SQ_NONE;
      if (lastSq == SQ_NONE)
          return Bitboard(0);
      targets &= PseudoAttacks[WHITE][WAZIR][lastSq];
  }
  return targets;
}

inline bool Position::opening_swap_drop() const {
  assert(var != nullptr);
  return var->openingSwapDrop;
}

inline Bitboard Position::opening_swap_drop_targets(Color c, PieceType pt) const {
  if (!opening_swap_drop()
      || !st
      || !st->previous
      || st->previous->previous
      || !piece_drops()
      || !must_drop()
      || capture_type() != MOVE_OUT
      || self_capture()
      || capture_drop_types()
      || symmetric_drop_types()
      || two_boards()
      || edge_insert_types())
      return Bitboard(0);

  if (pieces(c))
      return Bitboard(0);

  Bitboard enemy = pieces(~c);
  if (popcount(enemy) != 1)
      return Bitboard(0);

  if (!(drop_piece_types(pt) & piece_set(pt)))
      return Bitboard(0);

  if (!var->openingSwapMirrorMainDiagonal)
      return drop_region(c, pt) & enemy;

  Square enemySq = lsb(enemy);
  Square mirrorSq = make_square(File(int(rank_of(enemySq))), Rank(int(file_of(enemySq))));
  return drop_region(c, pt) & square_bb(mirrorSq);
}

inline bool Position::is_opening_self_removal_move(Move m) const {
  return is_plain_special(m)
      && from_sq(m) == to_sq(m)
      && (opening_self_removal_targets(side_to_move()) & from_sq(m));
}

inline bool Position::piece_drops() const {
  assert(var != nullptr);
  return var->pieceDrops;
}

inline Color Position::drop_hand_color(Color c, PieceType pt) const {
  assert(var != nullptr);
  if (   var->borrowOpponentDropsWhenEmpty
      && !var->freeDrops
      && pt != ALL_PIECES
      && count_in_hand(c, ALL_PIECES) == 0
      && count_in_hand(~c, pt) > 0)
      return ~c;
  return c;
}

inline bool Position::drop_loop() const {
  assert(var != nullptr);
  return var->dropLoop;
}

inline CapturingRule Position::capture_type() const {
  assert(var != nullptr);
  return var->captureType;
}

inline bool Position::forced_jump_continuation() const {
  assert(var != nullptr);
  return var->forcedJumpContinuation;
}

inline bool Position::forced_jump_same_direction() const {
  assert(var != nullptr);
  return var->forcedJumpSameDirection;
}

inline Square Position::forced_jump_square() const {
  return st->forcedJumpSquare;
}

inline bool Position::has_auto_move() const {
  assert(var != nullptr);
  return bool(var->autoMoveTypes);
}

inline bool Position::auto_move_turn(Color us) const {
  return has_auto_move() && st->autoMoveCount[us] == var->autoMoveN;
}

inline bool Position::auto_move_active() const {
  return auto_move_turn(sideToMove) && forced_auto_move() != MOVE_NONE;
}

inline Square Position::auto_move_piece_square(Color us) const {
  if (!has_auto_move())
      return SQ_NONE;
  for (PieceSet ps = var->autoMoveTypes; ps;)
  {
      PieceType apt = pop_lsb(ps);
      if (Bitboard b = pieces(us, apt))
          return lsb(b);
  }
  return SQ_NONE;
}

inline bool Position::captures_to_hand() const {
  assert(var != nullptr);
  return var->captureType != MOVE_OUT;
}

inline PieceSet Position::capture_to_hand_types() const {
  assert(var != nullptr);
  return var->captureToHandTypes;
}

inline bool Position::has_two_leg_moves() const {
  assert(var != nullptr);
  return var->twoStepPieceTypes || var->hookPieceTypes;
}

inline PieceSet Position::two_leg_piece_types() const {
  assert(var != nullptr);
  return var->twoStepPieceTypes | var->hookPieceTypes;
}

inline PieceSet Position::self_destruct_types() const {
  assert(var != nullptr);
  return var->selfDestructTypes;
}

inline Bitboard Position::self_destruct_region(Color c) const {
  assert(var != nullptr);
  return var->selfDestructRegion.get(c);
}

inline GravityRule Position::gravity() const {
  assert(var != nullptr);
  return var->gravity;
}

inline PieceSet Position::clone_move_types() const {
  assert(var != nullptr);
  return var->cloneMoveTypes;
}

inline bool Position::can_clone(Piece p) const {
  return p != NO_PIECE && (clone_move_types() & piece_set(type_of(p)));
}

inline bool Position::first_rank_pawn_drops() const {
  assert(var != nullptr);
  return var->firstRankPawnDrops;
}

inline EnclosingRule Position::enclosing_drop() const {
  assert(var != nullptr);
  return var->enclosingDrop;
}

inline Bitboard Position::drop_region(Color c) const {
  assert(var != nullptr);
  return var->dropRegion.get(c).fallback;
}

inline Bitboard Position::drop_region(Color c, PieceType pt) const {
  assert(var != nullptr);
  assert(pt != NO_PIECE_TYPE);
  Bitboard b = var->dropRegion.get(c).boardOfPiece(piece_to_char()[pt])
             & board_bb(c, pt);

  // Pawns on back ranks
  if (pt == PAWN)
  {
      if (!var->promotionZonePawnDrops)
          b &= ~promotion_zone(c, pt);
      if (!first_rank_pawn_drops())
          b &= ~rank_bb(relative_rank(c, RANK_1, max_rank()));
  }
  // Doubled shogi pawns
  if (piece_set(pt) & drop_no_doubled(c))
      for (File f = FILE_A; f <= max_file(); ++f)
          if (popcount(file_bb(f) & pieces(c, pt)) >= var->dropNoDoubledCount.get(c))
              b &= ~file_bb(f);
  // Sittuyin rook drops
  if (pt == ROOK && sittuyin_rook_drop())
      b &= rank_bb(relative_rank(c, RANK_1, max_rank()));

  if (enclosing_drop())
  {
      // Reversi start
      if (var->enclosingDropStart & ~pieces())
          b &= var->enclosingDropStart;
      else
      {
          // Filter out squares where the drop does not enclose at least one opponent's piece
          if (enclosing_drop() == REVERSI)
          {
              Bitboard theirs = pieces(~c);
              b &=  shift<NORTH     >(theirs) | shift<SOUTH     >(theirs)
                  | shift<NORTH_EAST>(theirs) | shift<SOUTH_WEST>(theirs)
                  | shift<EAST      >(theirs) | shift<WEST      >(theirs)
                  | shift<SOUTH_EAST>(theirs) | shift<NORTH_WEST>(theirs);
              Bitboard b2 = b;
              while (b2)
              {
                  Square s = pop_lsb(b2);
                  if (!(attacks_bb(c, QUEEN, s, board_bb() & ~pieces(~c)) & ~PseudoAttacks[c][KING][s] & pieces(c)))
                      b ^= s;
              }
          }
          else if (enclosing_drop() == SNORT)
          {
              Bitboard theirs = pieces(~c);
              b &=   ~(shift<NORTH     >(theirs) | shift<SOUTH     >(theirs)
                  | shift<EAST      >(theirs) | shift<WEST      >(theirs));
          }
          else if (enclosing_drop() == ANYSIDE)
          {
              Bitboard occupied = pieces();
              // Keep the previously computed drop region and piece filters;
              // the computed insertion targets are landing squares, so they
              // still have to be legal drop squares.
              Bitboard allowed = b;
              b = 0ULL;
              Bitboard candidates = (shift<WEST>(occupied) | file_bb(max_file())) & ~occupied;

              for (Rank r = RANK_1; r <= max_rank(); ++r) {
                  if (!(occupied & make_square(FILE_A, r))) {
                      b |= lsb(candidates & rank_bb(r));
                  }
              }
              candidates = (shift<SOUTH>(occupied) | rank_bb(max_rank())) & ~occupied;
              for (File f = FILE_A; f <= max_file(); ++f) {
                  if (!(occupied & make_square(f, RANK_1))) {
                      b |= lsb(candidates & file_bb(f));
                  }
              }
              candidates = (shift<NORTH>(occupied) | rank_bb(RANK_1)) & ~occupied;
              for (File f = FILE_A; f <= max_file(); ++f) {
                  if (!(occupied & make_square(f, max_rank()))) {
                      b |= msb(candidates & file_bb(f));
                  }
              }
              candidates = (shift<EAST>(occupied) | file_bb(FILE_A)) & ~occupied;
              for (Rank r = RANK_1; r <= max_rank(); ++r) {
                  if (!(occupied & make_square(max_file(), r))) {
                      b |= msb(candidates & rank_bb(r));
                  }
              }
              b &= allowed;
          }
          else if (enclosing_drop() == TOP)
          {
              b &= shift<NORTH>(pieces()) | Rank1BB;
          }
          else if (enclosing_drop() == NEAREST_EDGE)
          {
              Bitboard candidates = b;
              b = Bitboard(0);
              auto settle = [&](Square start, int df, int dr) {
                  Square dest = start;
                  while (true)
                  {
                      int f = int(file_of(dest)) + df;
                      int r = int(rank_of(dest)) + dr;
                      if (f < int(FILE_A) || f > int(max_file())
                          || r < int(RANK_1) || r > int(max_rank()))
                          break;
                      Square next = make_square(File(f), Rank(r));
                      if (!(board_bb() & next) || (pieces() & next))
                          break;
                      dest = next;
                  }
                  b |= square_bb(dest);
              };

              while (candidates)
              {
                  Square start = pop_lsb(candidates);
                  int south = int(rank_of(start));
                  int north = int(max_rank()) - int(rank_of(start));
                  int west = int(file_of(start));
                  int east = int(max_file()) - int(file_of(start));
                  int nearest = std::min({south, north, west, east});
                  bool vertical = south == nearest || north == nearest;
                  bool horizontal = west == nearest || east == nearest;

                  if (vertical && horizontal)
                  {
                      if (south == nearest && west == nearest) settle(start, -1, -1);
                      if (south == nearest && east == nearest) settle(start, 1, -1);
                      if (north == nearest && west == nearest) settle(start, -1, 1);
                      if (north == nearest && east == nearest) settle(start, 1, 1);
                  }
                  else if (vertical)
                  {
                      if (south == nearest) settle(start, 0, -1);
                      if (north == nearest) settle(start, 0, 1);
                  }
                  else
                  {
                      if (west == nearest) settle(start, -1, 0);
                      if (east == nearest) settle(start, 1, 0);
                  }
              }
          }
          else if (enclosing_drop() == HORIZONTAL_CENTER)
          {
              Bitboard candidates = b;
              b = Bitboard(0);
              const int lowerCenter = int(max_rank()) / 2;
              const int upperCenter = (int(max_rank()) + 1) / 2;
              while (candidates)
              {
                  Square start = pop_lsb(candidates);
                  int r = int(rank_of(start));
                  int dr = r <= lowerCenter ? 1 : -1;
                  int stop = dr > 0 ? lowerCenter : upperCenter;
                  if (lowerCenter == upperCenter && r == lowerCenter)
                  {
                      b |= square_bb(start);
                      continue;
                  }

                  Square dest = start;
                  while (true)
                  {
                      int nextRank = int(rank_of(dest)) + dr;
                      if ((dr > 0 && nextRank > stop) || (dr < 0 && nextRank < stop))
                          break;
                      Square next = make_square(file_of(dest), Rank(nextRank));
                      if (!(board_bb() & next) || (pieces() & next))
                          break;
                      dest = next;
                  }
                  b |= square_bb(dest);
              }
          }
          else
          {
              assert(enclosing_drop() == ATAXX);
              Bitboard ours = pieces(c);
              b &=  shift<NORTH     >(ours) | shift<SOUTH     >(ours)
                  | shift<NORTH_EAST>(ours) | shift<SOUTH_WEST>(ours)
                  | shift<EAST      >(ours) | shift<WEST      >(ours)
                  | shift<SOUTH_EAST>(ours) | shift<NORTH_WEST>(ours);
          }
      }
  }

  return b;
}

inline bool Position::sittuyin_rook_drop() const {
  assert(var != nullptr);
  return var->sittuyinRookDrop;
}

inline PieceSet Position::drop_opposite_color_types() const {
  assert(var != nullptr);
  return var->dropOnOppositeColors.get(side_to_move());
}

inline PieceSet Position::drop_opposite_color_types(Color c) const {
  assert(var != nullptr);
  return var->dropOnOppositeColors.get(c);
}

inline bool Position::drop_promoted() const {
  assert(var != nullptr);
  return var->dropPromoted;
}

inline PieceSet Position::drop_piece_types(PieceType pt) const {
  assert(var != nullptr);
  PieceSet forms = var->dropPieceTypes[pt];
  if (forms)
      return forms;
  forms = piece_set(pt);
  if (drop_promoted() && promoted_piece_type(pt))
      forms |= promoted_piece_type(pt);
  return forms;
}

inline PieceSet Position::symmetric_drop_types() const {
  assert(var != nullptr);
  return var->symmetricDropTypes;
}

inline PieceSet Position::capture_drop_types() const {
  assert(var != nullptr);
  return var->captureDrops;
}

inline PieceSet Position::drop_no_doubled() const {
  assert(var != nullptr);
  return var->dropNoDoubled.get(side_to_move());
}

inline PieceSet Position::drop_no_doubled(Color c) const {
  assert(var != nullptr);
  return var->dropNoDoubled.get(c);
}

inline PieceSet Position::promotion_pawn_types(Color c) const {
  assert(var != nullptr);
  return var->promotionPawnTypes[c];
}

inline PieceSet Position::pawn_like_types(Color c) const {
  assert(var != nullptr);
  return var->promotionPawnTypes[c]
       | var->nMoveRuleTypes.get(c)
       | piece_set(var->mainPromotionPawnType[c]);
}

inline PieceSet Position::en_passant_types(Color c) const {
  assert(var != nullptr);
  return var->enPassantTypes.get(c);
}

inline bool Position::immobility_illegal() const {
  assert(var != nullptr);
  return var->immobilityIllegal;
}

inline bool Position::potions_enabled() const {
  assert(var != nullptr);
  return var->potions;
}

inline PieceType Position::potion_piece(Variant::PotionType type) const {
  return var->potionPiece[type];
}

inline Bitboard Position::potion_zone(Color c, Variant::PotionType type) const {
  return st->potionZones[c][type];
}

inline int Position::potion_cooldown(Color c, Variant::PotionType type) const {
  return st->potionCooldown[c][type];
}

inline bool Position::can_cast_potion(Color c, Variant::PotionType type) const {
  if (!potions_enabled() || potion_piece(type) == NO_PIECE_TYPE)
      return false;
  if (potion_cooldown(c, type) > 0)
      return false;
  return count_in_hand(c, potion_piece(type)) > 0;
}

inline Bitboard Position::freeze_squares(Color c) const {
  return freeze_squares(c, nullptr);
}

inline Bitboard Position::freeze_squares(Color c, const SimulatedMoveInfo* simulated) const {
  if (!potions_enabled() && !var->freezePieceTypes)
      return Bitboard(0);
  SimulatedMoveInfoGuard simulatedView(*this);
  if (simulated)
      simulatedView.set(*simulated);
  Bitboard mask = freeze_squares_from_freezers(c, simulated);
  if (potions_enabled())
  {
      // Potion zones are stored under the caster's color, so the squares of
      // c's pieces frozen by a zone are those of ~c's zone.  In a simulated
      // post-move view, pre-existing zones have expired (do_move clears both
      // sides' prior zones) and only a newly cast spellCtx->freezeExtra
      // remains active against ~sideToMove.
      if (!simulated)
          mask |= st->potionZones[~c][Variant::POTION_FREEZE];
      if (const SpellContext* spellCtx = current_spell_context(); spellCtx && c == ~sideToMove)
          mask |= spellCtx->freezeExtra;
  }
  if (var->checkedRoyalsIgnoreFreeze)
      for (Color royalColor : {WHITE, BLACK})
      {
          const PieceType royalType = castling_king_piece(royalColor);
          if (royalType == NO_PIECE_TYPE)
              continue;

          Bitboard royalPieces = pieces(royalColor, royalType);
          if (simulated)
          {
              if (!simulated->typeOccupancy.empty())
                  royalPieces = simulated->type_pieces(royalColor, royalType);
              else
              {
                  royalPieces = 0;
                  Bitboard occupied = simulated->occupiedAfterEffects;
                  while (occupied)
                  {
                      Square sq = pop_lsb(occupied);
                      if (piece_at(sq, simulated->occupiedAfterEffects)
                          == make_piece(royalColor, royalType))
                          royalPieces |= square_bb(sq);
                  }
              }
          }
          if (popcount(royalPieces) != 1)
              continue;
          const Square royalSquare = lsb(royalPieces);
          if (!(mask & royalSquare))
              continue;

          // Spell Chess represents its capturable king as a COMMONER, so it
          // has no normal checkersBB entry. Use the raw attack map here rather
          // than attackers_to_king(), which asks freeze_squares() again.
          // Only a Freeze zone cast by the royal's owner can make an
          // attacking piece frozen for Sacred Royal purposes.  A zone cast
          // by the attacker cannot make its own checking piece disappear
          // from the attack map.  During a compound move, include the
          // temporary zone only when that move is being cast by the royal's
          // owner as well.
          Bitboard frozenAttackers = (!simulated ? st->potionZones[royalColor][Variant::POTION_FREEZE] : Bitboard(0))
                                   | freeze_squares_from_freezers(~royalColor, simulated);
          if (const SpellContext* spellCtx = current_spell_context();
              spellCtx && sideToMove == royalColor)
              frozenAttackers |= spellCtx->freezeExtra;
          Bitboard occupied = simulated ? simulated->occupiedAfterEffects : byTypeBB[ALL_PIECES];
          Bitboard janggiCannons = simulated && !simulated->typeOccupancy.empty()
                                 ? simulated->type_pieces(WHITE, JANGGI_CANNON)
                                 | simulated->type_pieces(BLACK, JANGGI_CANNON)
                                 : byTypeBB[JANGGI_CANNON];
          if (attackers_to_king_without_freeze(royalSquare, occupied, ~royalColor,
                                               janggiCannons, royalType, simulated)
              & ~frozenAttackers)
              mask &= ~square_bb(royalSquare);
      }
  return mask;
}

inline Bitboard Position::freeze_squares() const {
  return freeze_squares(WHITE) | freeze_squares(BLACK);
}

inline Bitboard Position::jump_squares(Color c) const {
  if (!potions_enabled())
      return Bitboard(0);
  Bitboard mask = st->potionZones[c][Variant::POTION_JUMP];
  if (const SpellContext* spellCtx = current_spell_context(); spellCtx && c == sideToMove)
      mask |= spellCtx->jumpRemoved;
  return mask;
}

inline Bitboard Position::freeze_zone_from_square(Square s) const {
  // Implicit legacy gating moves may not carry an explicit gate square.
  if (s == SQ_NONE)
      return Bitboard(0);
  return (PseudoAttacks[WHITE][KING][s] | square_bb(s)) & board_bb();
}

inline bool Position::gating() const {
  assert(var != nullptr);
  return var->gating;
}

inline bool Position::gating_from_hand() const {
  assert(var != nullptr);
  return var->gatingFromHand;
}

inline PieceType Position::gating_piece_after(Color c, PieceType pt) const {
  assert(var != nullptr);
  return var->gatingPieceAfter.get(c)[pt];
}

inline PieceType Position::forced_gating_type(Color c, PieceType pt) const {
  PieceType next = gating_piece_after(c, pt);
  if (next == NO_PIECE_TYPE)
      return NO_PIECE_TYPE;
  if (next == KING && count<KING>(c))
      return NO_PIECE_TYPE;
  return next;
}

inline bool Position::walling() const {
  assert(var != nullptr);
  return var->wallingRule != NO_WALLING && (var->wallingSide[WHITE] || var->wallingSide[BLACK]);
}

inline bool Position::walling(Color c) const {
  assert(var != nullptr);
  return var->wallingRule != NO_WALLING && var->wallingSide[c];
}

inline WallingRule Position::walling_rule() const {
  assert(var != nullptr);
  return var->wallingRule;
}

inline bool Position::commit_gates() const {
  assert(var != nullptr);
  return var->commitGates;
}

inline bool Position::wall_or_move() const {
  assert(var != nullptr);
  return var->wallOrMove;
}

inline Bitboard Position::walling_region(Color c) const {
  assert(var != nullptr);
  return var->wallingRegion[c];
}

inline Bitboard Position::wall_target_mask(Color c, Square from, Square effectiveTo, Square blockedWallSq, Bitboard occupancyAfter) const {
  Bitboard b = board_bb() & ~occupancyAfter;
  if (blockedWallSq != SQ_NONE)
      b &= ~square_bb(blockedWallSq);

  // Arrow walling needs a real move vector; pure wall-or-move placements use
  // from/to only as an encoding anchor.
  if (walling_rule() == ARROW)
  {
      if (from == effectiveTo)
          return 0;
      b &= moves_bb(c, type_of(piece_on(from)), effectiveTo, occupancyAfter ^ square_bb(effectiveTo));
  }

  b &= walling_region(c) & ~st->wallSquares;

  if (walling_rule() == PAST)
      b &= square_bb(from);
  if (walling_rule() == EDGE)
  {
      Bitboard wallsquares = st->wallSquares;
      b &= (FileABB | file_bb(max_file()) | Rank1BB | rank_bb(max_rank())) |
           ( shift<NORTH     >(wallsquares) | shift<SOUTH     >(wallsquares)
           | shift<EAST      >(wallsquares) | shift<WEST      >(wallsquares));
  }

  return b;
}

inline bool Position::seirawan_gating() const {
  assert(var != nullptr);
  return var->seirawanGating;
}

inline bool Position::cambodian_moves() const {
  assert(var != nullptr);
  return var->cambodianMoves;
}

inline Bitboard Position::diagonal_lines() const {
  assert(var != nullptr);
  return var->diagonalLines;
}

inline Square Position::pawn_step(Square s, Color us, int steps) const {
  if (s == SQ_NONE)
      return SQ_NONE;
  if (topology_wraps()) {
      const int forward = us == WHITE ? 1 : -1;
      Square out = SQ_NONE;
      if (!wrapped_destination_square(s, 0, steps * forward, max_file(), max_rank(), wraps_files(), wraps_ranks(), out))
          return SQ_NONE;
      return out;
  } else {
      int destRank = int(rank_of(s)) + steps * (us == WHITE ? 1 : -1);
      if (destRank < 0 || destRank > int(max_rank()))
          return SQ_NONE;
      return s + Direction(steps * int(pawn_push(us)));
  }
}

inline bool Position::pass(Color c) const {
  assert(var != nullptr);
  if (st->pendingClaimPass && c == sideToMove)
      return true;
  // Safety valve: a scheduled snail turn with no resolvable step passes
  // instead of playing a normal move.
  if (c == sideToMove && has_auto_move() && auto_move_turn(c))
  {
      Move forced = forced_auto_move();
      // Move generation during this legality probe may ask whether a pass is
      // available. Suppress that nested probe to avoid checking the same step
      // recursively through has_capture().
      if (forced == MOVE_NONE)
          return true;
      if (checkingForcedAutoMoveLegality)
          return false;
      checkingForcedAutoMoveLegality = true;
      const bool forcedLegal = legal(forced);
      checkingForcedAutoMoveLegality = false;
      return !forcedLegal;
  }
  if (forced_jump_continuation() && st->forcedJumpSquare != SQ_NONE && st->forcedJumpHasFollowup)
  {
      Piece fp = piece_on(st->forcedJumpSquare);
      if (fp != NO_PIECE && color_of(fp) != c)
          return true;
  }
  if (pass_until_setup() && must_drop()
      && !has_setup_drop(c)
      && has_setup_drop(~c))
      return true;
  return var->pass.get(c) || var->passOnStalemate.get(c)
      || ((var->multimoveOffset || var->progressiveMultimove) && multimove_pass(gamePly));
}

inline bool Position::has_setup_drop(Color c) const {
  assert(var != nullptr);

  PieceType requiredDropType = var->mustDropType.get(c);

  auto canDropNow = [&](PieceType pt) {
      return can_drop(c, pt)
          && (!pay_points_to_drop() || st->pointsCount[c] >= var->piecePoints[pt]);
  };

  if (requiredDropType != ALL_PIECES)
      return canDropNow(requiredDropType);

  for (PieceSet ps = var->pieceTypes; ps;)
      if (canDropNow(pop_lsb(ps)))
          return true;

  return false;
}

inline bool Position::pass_until_setup() const {
  assert(var != nullptr);
  return var->passUntilSetup;
}

inline bool Position::pass_on_stalemate(Color c) const {
  assert(var != nullptr);
  return var->passOnStalemate.get(c);
}

// Returns whether current move is a mandatory pass to simulate multimoves
inline bool Position::multimove_pass(int ply) const {
  assert(var != nullptr);
  if (var->progressiveMultimove)
  {
      // Progressive chess turn lengths are 1,2,3,... plies per turn.
      // With mandatory pass plies this maps to odd/even offsets inside
      // segments [n^2, (n+1)^2), n starting at 0.
      int turn = int(std::sqrt(double(ply))) + 1;
      int start = (turn - 1) * (turn - 1);
      return (ply - start) & 1;
  }
  int phase = (ply - var->multimoveOffset) % var->multimoveCycle;
  return ply < var->multimoveOffset ? var->multimovePass.test(ply) : (phase + (phase >= var->multimoveCycleShift)) % 2;
}

inline Bitboard Position::promoted_soldiers(Color c) const {
  assert(var != nullptr);
  return pieces(c, SOLDIER) & zone_bb(c, var->soldierPromotionRank, max_rank());
}

inline bool Position::makpong() const {
  assert(var != nullptr);
  return var->makpongRule;
}

inline int Position::n_move_rule() const {
  assert(var != nullptr);
  return var->nMoveRule;
}

inline int Position::n_move_rule_immediate() const {
  assert(var != nullptr);
  return var->nMoveRuleImmediate;
}

inline int Position::n_move_hard_limit_rule() const {
  assert(var != nullptr);
  return var->nMoveHardLimitRule;
}

inline Value Position::n_move_hard_limit_rule_value() const {
  assert(var != nullptr);
  return var->nMoveHardLimitRuleValue;
}

inline int Position::n_fold_rule() const {
  assert(var != nullptr);
  return var->nFoldRule;
}

inline int Position::n_fold_rule_immediate() const {
  assert(var != nullptr);
  return var->nFoldRuleImmediate;
}

inline EnclosingRule Position::flip_enclosed_pieces() const {
  assert(var != nullptr);
  return var->flipEnclosedPieces;
}

inline Value Position::stalemate_value(int ply) const {
  return stalemate_value_impl(ply, true);
}

inline Value Position::stalemate_value_without_material_counting(int ply) const {
  return stalemate_value_impl(ply, false);
}

inline Value Position::stalemate_value_impl(int ply, bool apply_material_counting) const {
  assert(var != nullptr);
  // No-check royal games (Chu/Dai Shogi) have no stalemate draws: a mated
  // sole royal ends the game via is_immediate_game_end(), and any other
  // position with no legal moves is a loss for the stalemated player.
  if (allow_checks() && pseudo_royal_types() && pseudo_royal_value() != VALUE_NONE)
      return pseudo_royal_value(ply);
  // Check for checkmate of pseudo-royal pieces
  if (pseudo_royal_types() && !allow_checks())
  {
      Bitboard pseudoRoyals = st->pseudoRoyals & pieces(sideToMove);
      Bitboard pseudoRoyalsTheirs = st->pseudoRoyals & pieces(~sideToMove);
      Bitboard blastImmune = blast_on_capture() ? blast_immune_bb() : Bitboard(0);
      while (pseudoRoyals)
      {
          Square sr = pop_lsb(pseudoRoyals);
          if (  !(blast_on_capture() && (pseudoRoyalsTheirs & blast_pattern(sr) & ~blastImmune))
              && attackers_to(sr, ~sideToMove))
              return convert_mate_value(var->checkmateValue.get(sideToMove), ply);
      }
      // Look for duple check
      if (var->dupleCheck)
      {
          Bitboard pseudoRoyalCandidates = st->pseudoRoyalCandidates & pieces(sideToMove);
          bool allCheck = bool(pseudoRoyalCandidates);
          while (allCheck && pseudoRoyalCandidates)
          {
              Square sr = pop_lsb(pseudoRoyalCandidates);
              // Touching pseudo-royal pieces are immune
              if (!(  !(blast_on_capture() && (pseudoRoyalsTheirs & blast_pattern(sr) & ~blastImmune))
                    && attackers_to(sr, ~sideToMove)))
                  allCheck = false;
          }
          if (allCheck)
              return convert_mate_value(var->checkmateValue.get(sideToMove), ply);
      }
  }
  if (anti_royal_types())
  {
      if (checked_anti_royals(sideToMove))
          return convert_mate_value(var->checkmateValue.get(sideToMove), ply);
  }
  Value result = var->stalemateValue.get(sideToMove);
  // Is piece count used to determine stalemate result?
  if (var->stalematePieceCount)
  {
      int c = count<ALL_PIECES>(sideToMove) - count<ALL_PIECES>(~sideToMove);
      result = c == 0 ? VALUE_DRAW : c < 0 ? var->stalemateValue.get(sideToMove) : -var->stalemateValue.get(~sideToMove);
  }
  // Apply material counting
  if (result == VALUE_DRAW && apply_material_counting && var->materialCounting)
      result = material_counting_result();
  return convert_mate_value(result, ply);
}

inline Value Position::checkmate_value(int ply) const {
  assert(var != nullptr);
  // Check for illegal mate by a banned drop type (e.g. shogi pawn-drop mate):
  // the delivering side fouls, so the mated side wins. Test the delivering
  // move directly: non-capturing promotions/gating also change materialKey.
  Color deliverer = ~side_to_move();
  bool delivererDrop = st->pliesFromNull > 0 && is_drop_move(st->move);
  if (delivererDrop && !st->captured.piece)
  {
      // Blanket dropMates=false bans all mating drops.
      if (!var->dropMates.get(deliverer))
          return mate_in(ply);
      PieceSet noMateDrops = drop_no_checkmate_types(deliverer);
      if (noMateDrops != NO_PIECE_SET)
      {
          Bitboard bannedCheckers = 0;
          for (PieceSet ps = noMateDrops; ps; )
              bannedCheckers |= pieces(deliverer, pop_lsb(ps));
          if (!(evasion_checkers() & ~bannedCheckers))
              return mate_in(ply);
      }
  }
  // Check for shatar mate rule
  if (var->shatarMateRule)
  {
      // Mate by knight is illegal
      if (!(evasion_checkers() & ~pieces(KNIGHT)))
          return mate_in(ply);

      StateInfo* stp = st;
      while (stp->evasionCheckersBB)
      {
          // Return mate score if there is at least one shak in series of checks
          if (stp->shak)
              return convert_mate_value(var->checkmateValue.get(sideToMove), ply);

          if (stp->pliesFromNull < 2)
              break;

          stp = stp->previous->previous;
      }
      // Niol
      return VALUE_DRAW;
  }
  // Checkmate using virtual pieces
  if (two_boards() && var->checkmateValue.get(sideToMove) < VALUE_ZERO)
  {
      Value virtualMaterial = VALUE_ZERO;
      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          virtualMaterial += std::max(-count_in_hand(~sideToMove, pt), 0) * PieceValue[MG][pt];
      }

      if (virtualMaterial > 0)
          return -VALUE_VIRTUAL_MATE + virtualMaterial / 20 + ply;
  }
  // Return mate value
  return convert_mate_value(var->checkmateValue.get(sideToMove), ply);
}

inline Value Position::extinction_value(int ply) const {
  return extinction_value(sideToMove, ply);
}

inline Value Position::extinction_value(Color c, int ply) const {
  assert(var != nullptr);
  return convert_mate_value(var->extinctionValue.get(c), ply);
}

inline Value Position::extinction_simul_value() const {
  assert(var != nullptr);
  return var->extinctionSimulValue;
}

inline bool Position::extinction_claim() const {
  assert(var != nullptr);
  return var->extinctionClaim;
}

inline PieceSet Position::extinction_piece_types() const {
  assert(var != nullptr);
  return var->extinctionPieceTypes.global_value();
}

inline PieceSet Position::extinction_piece_types(Color c) const {
  assert(var != nullptr);
  return var->extinctionPieceTypes.get(c);
}

inline PieceSet Position::extinction_must_appear() const {
  assert(var != nullptr);
  return var->extinctionMustAppear;
}

inline bool Position::extinction_all_piece_types(Color c) const {
  assert(var != nullptr);
  return var->extinctionAllPieceTypes.get(c);
}

inline bool Position::extinction_single_piece() const {
  assert(var != nullptr);
  return   var->extinctionValue.get(sideToMove) == -VALUE_MATE
        && (var->extinctionPieceTypes.global_value() & ~piece_set(ALL_PIECES));
}

inline int Position::extinction_piece_count() const {
  assert(var != nullptr);
  return var->extinctionPieceCount.global_value();
}

inline int Position::extinction_piece_count(Color c) const {
  assert(var != nullptr);
  return var->extinctionPieceCount.get(c);
}

inline int Position::extinction_opponent_piece_count() const {
  assert(var != nullptr);
  return var->extinctionOpponentPieceCount.global_value();
}

inline int Position::extinction_opponent_piece_count(Color c) const {
  assert(var != nullptr);
  return var->extinctionOpponentPieceCount.get(c);
}

inline PieceSet Position::pseudo_royal_types() const {
  assert(var != nullptr);
  return var->pseudoRoyalTypes;
}

inline int Position::pseudo_royal_count() const {
  assert(var != nullptr);
  return var->pseudoRoyalCount;
}

inline Value Position::pseudo_royal_value(int ply) const {
  assert(var != nullptr);
  return convert_mate_value(var->pseudoRoyalValue, ply);
}

inline PieceSet Position::anti_royal_types() const {
  assert(var != nullptr);
  return var->antiRoyalTypes;
}

inline int Position::anti_royal_count() const {
  assert(var != nullptr);
  return var->antiRoyalCount;
}

inline bool Position::anti_royal_self_capture_only() const {
  assert(var != nullptr);
  return var->antiRoyalSelfCaptureOnly;
}

inline bool Position::anti_royal_king_mutually_immune() const {
  assert(var != nullptr);
  return var->antiRoyalKingMutuallyImmune;
}

inline bool Position::extinction_pseudo_royal() const {
  return pseudo_royal_types() != NO_PIECE_SET;
}

inline PieceSet Position::flag_piece_types(Color c) const {
  assert(var != nullptr);
  return var->flagPieceTypes.get(c);
}

inline PieceType Position::flag_piece(Color c) const {
  PieceSet pts = flag_piece_types(c);
  if (pts & ALL_PIECES)
      return ALL_PIECES;
  for (PieceType pt = NO_PIECE_TYPE; pt < PIECE_TYPE_NB; ++pt)
      if (pts & pt)
          return pt;
  return NO_PIECE_TYPE;
}

inline Bitboard Position::flag_region(Color c) const {
  assert(var != nullptr);
  return var->flagRegion.get(c);
}

inline bool Position::flag_move() const {
  assert(var != nullptr);
  return var->flagMove;
}

inline bool Position::flag_reached(Color c) const {
  assert(var != nullptr);
  bool simpleResult = 
        (flag_region(c) & pieces(c, flag_piece_types(c)))
        && (   popcount(flag_region(c) & pieces(c, flag_piece_types(c))) >= var->flagPieceCount
            || (var->flagPieceBlockedWin && !(flag_region(c) & ~pieces())));
      
  if (simpleResult&&var->flagPieceSafe)
  {
      Bitboard piecesInFlagZone = flag_region(c) & pieces(c, flag_piece_types(c));
      int potentialPieces = (popcount(piecesInFlagZone));
      // Safety applies to each piece counted toward flagPieceCount: surplus
      // unsafe pieces do not invalidate a win, but cannot satisfy the count.
      while (piecesInFlagZone)
      {
          Square sr = pop_lsb(piecesInFlagZone);
          Bitboard flagAttackers = attackers_to(sr, ~c);
          while (flagAttackers)
          {
              Square currentAttack = pop_lsb(flagAttackers);
              bool isLegal;
              if (c == sideToMove)
              {
                  Position& pos = const_cast<Position&>(*this);
                  pos.sideToMove = ~c;
                  isLegal = pos.legal(make_move(currentAttack, sr));
                  pos.sideToMove = c;
              }
              else
                  isLegal = legal(make_move(currentAttack, sr));

              if (isLegal)
              {
                  potentialPieces--;
                  break;
              }
          }
          if (potentialPieces < var->flagPieceCount)
              return false;
      }
      return true;
  }
  return simpleResult;
}

inline bool Position::check_counting() const {
  assert(var != nullptr);
  return var->checkCounting;
}

inline int Position::connect_n() const {
  assert(var != nullptr);
  return var->connectN;
}

inline PieceSet Position::connect_piece_types() const {
  assert(var != nullptr);
  return var->connectPieceTypesTrimmed;
}

inline bool Position::connect_goal_by_type() const {
  assert(var != nullptr);
  return var->connectGoalByType;
}

inline const std::vector<PieceType>& Position::connect_piece_goal_types(Color c) const {
  assert(var != nullptr);
  return var->connectPieceGoalTypes[c];
}

inline bool Position::weak_diagonal_connect() const {
  assert(var != nullptr);
  return var->weakDiagonalConnect;
}

inline const std::vector<Direction>& Position::getConnectDirections() const {
    assert(var != nullptr);
    return var->connectDirections;
}

inline int Position::connect_nxn() const {
  assert(var != nullptr);
  return var->connectNxN;
}

inline int Position::collinear_n() const {
  assert(var != nullptr);
  return var->collinearN;
}

inline int Position::connect_group() const {
  assert(var != nullptr);
  return var->connectGroup;
}

inline Value Position::connect_value() const {
  assert(var != nullptr);
  return var->connectValue;
}

inline CheckCount Position::checks_remaining(Color c) const {
  return st->checksRemaining[c];
}

inline MaterialCounting Position::material_counting() const {
  assert(var != nullptr);
  return var->materialCounting;
}

inline CountingRule Position::counting_rule() const {
  assert(var != nullptr);
  return var->countingRule;
}

inline bool Position::points_counting() const {
  assert(var != nullptr);
  return var->pointsCounting;
}

inline bool Position::pay_points_to_drop() const {
  assert(var != nullptr);
  return var->payPointsToDrop;
}

inline PointsRule Position::points_rule_captures() const {
  assert(var != nullptr);
  return var->pointsRuleCaptures;
}

inline int Position::points_goal() const {
  assert(var != nullptr);
  return var->pointsGoal;
}

inline int Position::points_count(Color c) const {
  return st->pointsCount[c];
}

inline int Position::points_score_clamped(Color c) const {
  return std::max(0, std::min(points_count(c), POINTS_SCORE_MAX));
}

inline Value Position::points_goal_value() const {
  assert(var != nullptr);
  return var->pointsGoalValue;
}

inline Value Position::points_goal_simul_value_by_most_points() const {
  assert(var != nullptr);
  return var->pointsGoalSimulValueByMostPoints;
}

inline Value Position::points_goal_simul_value_by_mover() const {
  assert(var != nullptr);
  return var->pointsGoalSimulValueByMover;
}

inline Value Position::connect_goal_simul_value_by_mover() const {
  assert(var != nullptr);
  return var->connectGoalSimulValueByMover;
}


inline bool Position::is_immediate_game_end() const {
  Value result;
  return is_immediate_game_end(result);
}

inline bool Position::is_optional_game_end() const {
  Value result;
  return is_optional_game_end(result);
}

inline bool Position::is_draw(int ply) const {
  Value result;
  return is_optional_game_end(result, ply);
}

inline bool Position::is_game_end(Value& result, int ply) const {
  return is_immediate_game_end(result, ply) || is_optional_game_end(result, ply);
}

inline Color Position::side_to_move() const {
  return sideToMove;
}

inline Piece Position::piece_on(Square s) const {
  assert(is_ok(s));
  return board[s];
}

inline bool Position::empty(Square s) const {
  return piece_on(s) == NO_PIECE;
}

inline Piece Position::unpromoted_piece_on(Square s) const {
  return unpromotedBoard[s];
}

inline Piece Position::moved_piece(Move m) const {
  if (is_drop_move(m))
      return make_piece(drop_hand_color(sideToMove, in_hand_piece_type(m)), dropped_piece_type(m));
  return piece_on(from_sq(m));
}

inline bool Position::is_clone_move(Move m) const {
  if (!is_plain_special(m) || is_gating(m) || from_sq(m) == to_sq(m) || is_first_move_special(m))
      return false;

  return can_clone(moved_piece(m));
}

inline bool Position::is_pull_move(Move m) const {
  return type_of(m) == PULL && pull_square(m) != SQ_NONE;
}

inline bool Position::is_swap_move(Move m) const {
  return type_of(m) == SWAP && from_sq(m) != to_sq(m);
}

inline PieceType Position::first_move_piece_type(PieceType pt) const {
  assert(var != nullptr);
  return var->firstMovePieceType[pt];
}

inline bool Position::first_move_lose_on_check() const {
  assert(var != nullptr);
  return var->firstMoveLoseOnCheck;
}

inline HoleRule Position::hole_rule() const {
  assert(var != nullptr);
  return var->holeRule;
}

inline Bitboard Position::clone_targets_from(Color c, Square from) const {
  Piece mover = piece_on(from);
  if (mover == NO_PIECE || color_of(mover) != c || !can_clone(mover))
      return 0;

  PieceType pt = type_of(mover);
  return (moves_from(c, pt, from) & ~pieces()) | (attacks_from(c, pt, from) & pieces(~c));
}

inline Bitboard Position::pull_sources_from(Color c, Square from) const {
  Piece mover = piece_on(from);
  if (mover == NO_PIECE || color_of(mover) != c)
      return 0;

  int moverStrength = pulling_strength(type_of(mover));
  if (moverStrength <= 0)
      return 0;

  Bitboard sources = PseudoAttacks[WHITE][WAZIR][from] & pieces(~c);
  Bitboard valid = 0;
  while (sources)
  {
      Square sq = pop_lsb(sources);
      Piece pulled = piece_on(sq);
      if (pulled != NO_PIECE && moverStrength > pulling_strength(type_of(pulled)))
          valid |= sq;
  }
  return valid;
}

inline Bitboard Position::pull_targets_from(Color c, Square from, Square pullFrom) const {
  if (!(pull_sources_from(c, from) & pullFrom))
      return 0;

  Piece mover = piece_on(from);
  PieceType pt = type_of(mover);
  return moves_from(c, pt, from) & ~pieces();
}

inline Bitboard Position::adjacent_swap_targets_from(Color c, Square from) const {
  Piece mover = piece_on(from);
  if (mover == NO_PIECE || color_of(mover) != c)
      return 0;
  PieceType moverType = type_of(mover);
  if (!(adjacent_swap_move_types() & piece_set(moverType)))
      return 0;
  Bitboard neighbors = var->adjacentSwapDiagonal ? PseudoAttacks[WHITE][KING][from]
                                                  : PseudoAttacks[WHITE][WAZIR][from];
  if (adjacent_swap_requires_empty_neighbor() && !(neighbors & ~pieces()))
      return 0;
  Bitboard colors = pieces(~c) | (var->adjacentSwapFriendly ? pieces(c) : Bitboard(0));
  Bitboard targets = 0;
  Bitboard occupied = neighbors & colors;
  while (occupied)
  {
      Square to = pop_lsb(occupied);
      if (var->adjacentSwapTargetTypes & piece_set(type_of(piece_on(to))))
          targets |= to;
  }
  return targets;
}

inline Bitboard Position::pieces(PieceType pt) const {
  return byTypeBB[pt];
}

inline Bitboard Position::pieces_oriented_group(PieceType pt) const {
  return byTypeBB[pt];
}

inline Bitboard Position::pieces(PieceType pt1, PieceType pt2) const {
  return pieces(pt1) | pieces(pt2);
}

inline Bitboard Position::pieces(Color c) const {
  return byColorBB[c];
}

inline Bitboard Position::pieces(Color c, PieceType pt) const {
  return pieces(c) & pieces(pt);
}

inline Bitboard Position::pieces(Color c, PieceSet pts) const {
  if (pts & ALL_PIECES)
      return pieces(c);
  Bitboard b = 0;
  for (PieceSet ps = pts; ps;)
      b |= pieces(c, pop_lsb(ps));
  return b;
}

inline Bitboard Position::pieces_oriented_group(Color c, PieceType pt) const {
  return pieces(c) & pieces_oriented_group(pt);
}

inline Bitboard Position::pieces(Color c, PieceType pt1, PieceType pt2) const {
  return pieces(c) & (pieces(pt1) | pieces(pt2));
}

inline Bitboard Position::pieces(Color c, PieceType pt1, PieceType pt2, PieceType pt3) const {
  return pieces(c) & (pieces(pt1) | pieces(pt2) | pieces(pt3));
}

inline Bitboard Position::major_pieces(Color c) const {
  return pieces(c) & (pieces(QUEEN) | pieces(AIWOK) | pieces(ARCHBISHOP) | pieces(CHANCELLOR) | pieces(AMAZON));
}

inline Bitboard Position::non_sliding_riders() const {
  return st->nonSlidingRiders;
}

inline Bitboard Position::between_bb(Square s1, Square s2, PieceType pt, MoveModality modality, bool initial) const {
  return pt == NO_PIECE_TYPE ? Stockfish::between_bb(s1, s2)
                             : Stockfish::between_bb(s1, s2, pt, modality, initial, color_of_piece_at(s1, s2, pt));
}

inline Color Position::color_of_piece_at(Square s1, Square s2, PieceType pt) const {
  if (is_ok(s2) && type_of(piece_on(s2)) == pt)
      return color_of(piece_on(s2));
  if (is_ok(s1) && type_of(piece_on(s1)) == pt)
      return color_of(piece_on(s1));
  return sideToMove;
}

inline int Position::count(Color c, PieceType pt) const {
  return pieceCount[make_piece(c, pt)];
}

template<PieceType Pt> inline int Position::count(Color c) const {
  return pieceCount[make_piece(c, Pt)];
}

template<PieceType Pt> inline int Position::count() const {
  return count<Pt>(WHITE) + count<Pt>(BLACK);
}

template<PieceType Pt> inline Square Position::square(Color c) const {
  assert(count<Pt>(c) == 1);
  return lsb(pieces(c, Pt));
}

inline Square Position::square(Color c, PieceType pt) const {
  assert(count(c, pt) == 1);
  return lsb(pieces(c, pt));
}

inline Bitboard Position::ep_squares() const {
  return st->epSquares;
}

inline Square Position::castling_king_square(Color c) const {
  return st->castlingKingSquare[c];
}

inline Bitboard Position::gates(Color c) const {
  assert(var != nullptr);
  return st->gatesBB[c];
}

inline Square Position::gate_square(Move m) const {
  if (seirawan_gating() && is_gating(m))
  {
      Square from = from_sq(m);
      if (type_of(m) != CASTLING)
          return from;
      Square to = to_sq(m);
      Square gate = gating_square(m);
      if (gate == from || gate == to)
          return gate;
      return from;
  }
  return gating_square(m);
}

inline bool Position::is_on_semiopen_file(Color c, Square s) const {
  return !((pieces(c, PAWN) | pieces(c, SHOGI_PAWN, SOLDIER)) & Stockfish::file_bb(file_of(s)));
}

inline bool Position::can_castle(CastlingRights cr) const {
  return st->castlingRights & cr;
}

inline CastlingRights Position::castling_rights(Color c) const {
  return c & CastlingRights(st->castlingRights);
}

inline bool Position::castling_impeded(CastlingRights cr) const {
  assert(cr == WHITE_OO || cr == WHITE_OOO || cr == BLACK_OO || cr == BLACK_OOO);

  return pieces() & castlingPath[cr];
}

inline Square Position::castling_rook_square(CastlingRights cr) const {
  assert(cr == WHITE_OO || cr == WHITE_OOO || cr == BLACK_OO || cr == BLACK_OOO);

  return castlingRookSquare[cr];
}

// LOA-specific helper – completely private to Position
inline Bitboard Position::dynamic_slider_bb(const std::map<Direction,int>& directions,
                                            Square  sq,
                                            Bitboard blockers,     // pieces that stop us
                                            Bitboard occupiedAll,  // for distance count
                                            Color   c,
                                            Bitboard ownPieces,
                                            bool   captureMode,
                                            bool   includeOwnBlockedAttacks)
{
  Bitboard out = 0;
  for (auto const& [d, limit] : directions)
  {
    if (limit != DYNAMIC_SLIDER_LIMIT) continue;      // not an "x" slider

    Direction step = c == WHITE ?  d : Direction(-d);
    Square    nxt  = sq + step;
    if (!is_ok(nxt) || distance(nxt, nxt - step) > 2) continue; // only rook/bishop steps

    Bitboard line = Stockfish::line_bb(sq, nxt);                 // through board edge
    if (!line) continue;

    int dist = popcount(line & occupiedAll);          // how far to travel
    if (dist <= 0) continue;

    Square dest = sq;
    bool   ok   = true;
    for (int i = 0; i < dist; ++i)
    {
      dest += step;
      if (!is_ok(dest) || distance(dest, dest - step) > 2) { ok = false; break; }
      if (i < dist - 1 && (blockers & dest))       // hit enemy before end
      { ok = false; break; }
    }
    if (ok && dest != sq)
    {
      if (!captureMode && (occupiedAll & square_bb(dest)))
          continue;
      if (captureMode && !includeOwnBlockedAttacks && (ownPieces & square_bb(dest)))
          continue;
      out |= square_bb(dest);
    }
  }
  return out;
}

inline Bitboard Position::max_slider_bb(const std::map<Direction,int>& directions,
                                        Square sq,
                                        Bitboard occupied,
                                        Bitboard boardMask,
                                        Bitboard ownPieces,
                                        Color c,
                                        bool captureMode,
                                        bool includeOwnBlockedAttacks)
{
  Bitboard out = 0;
  for (auto const& [d, limit] : directions)
  {
    if (limit != MAX_SLIDER_LIMIT)
      continue;

    Direction step = c == WHITE ? d : Direction(-d);
    Square dest = SQ_NONE;

    for (Square s2 = sq + step;
         is_ok(s2) && distance(s2, s2 - step) <= 2 && (boardMask & s2);
         s2 += step)
    {
      if (occupied & s2)
      {
        if (captureMode && (includeOwnBlockedAttacks || !(ownPieces & s2)))
          dest = s2;
        break;
      }
      dest = s2;
    }
    if (dest != SQ_NONE)
      out |= square_bb(dest);
  }
  return out;
}

inline Bitboard Position::wrapped_step_targets(const std::map<Direction, int>& directions,
                                               Color c, Square sq, Bitboard occupied,
                                               File maxFile, Rank maxRank,
                                               bool wrapFile, bool wrapRank,
                                               bool requireEmpty) {
  Bitboard out = 0;
  for (const auto& [d, _] : directions)
  {
      auto [dr, df] = decode_direction(c == WHITE ? d : Direction(-d));
      Square to = SQ_NONE;
      if (!wrapped_destination_square(sq, df, dr, maxFile, maxRank, wrapFile, wrapRank, to))
          continue;
      if (to == sq)
          continue;
      if (requireEmpty && (occupied & to))
          continue;
      out |= to;
  }
  return out;
}

inline Bitboard Position::wrapped_tuple_targets(const std::vector<std::pair<int, int>>& steps,
                                                Color c, Square sq, Bitboard occupied,
                                                File maxFile, Rank maxRank,
                                                bool wrapFile, bool wrapRank,
                                                bool requireEmpty) {
  Bitboard out = 0;
  for (const auto& [dr, df] : steps)
  {
      const int stepR = c == WHITE ? dr : -dr;
      const int stepF = c == WHITE ? df : -df;
      Square to = SQ_NONE;
      if (!wrapped_destination_square(sq, stepF, stepR, maxFile, maxRank, wrapFile, wrapRank, to))
          continue;
      if (to == sq)
          continue;
      if (requireEmpty && (occupied & to))
          continue;
      out |= to;
  }
  return out;
}

template <typename WalkPolicy>
static inline Bitboard wrapped_ray_walk(Square sq, Bitboard occupied, File maxFile, Rank maxRank, bool wrapFile, bool wrapRank, int stepF, int stepR, WalkPolicy&& policy) {
  Square current = sq;
  Bitboard out = 0;
  int count = 0;
  for (;;) {
      Square next = SQ_NONE;
      if (!wrapped_destination_square(current, stepF, stepR, maxFile, maxRank, wrapFile, wrapRank, next))
          break;
      if (next == sq)
          break;
      const bool blocked = bool(occupied & square_bb(next));
      if (policy(next, blocked, ++count, out))
          break;
      current = next;
  }
  return out;
}

inline Bitboard Position::wrapped_tuple_rider_targets(const std::vector<PieceInfo::TupleRay>& rays,
                                                      Color c, Square sq, Bitboard occupied,
                                                      File maxFile, Rank maxRank,
                                                      bool wrapFile, bool wrapRank,
                                                      bool quietMode) {
  Bitboard out = 0;
  for (const auto& ray : rays)
  {
      const int stepR = c == WHITE ? ray.dr : -ray.dr;
      const int stepF = c == WHITE ? ray.df : -ray.df;
      out |= wrapped_ray_walk(sq, occupied, maxFile, maxRank, wrapFile, wrapRank, stepF, stepR,
          [&](Square next, bool blocked, int count, Bitboard& out_bb) {
              if (!quietMode || !blocked)
                  out_bb |= square_bb(next);
              return blocked || (ray.limit > 0 && count >= ray.limit);
          });
  }
  return out;
}

inline Bitboard Position::wrapped_slider_targets(const std::map<Direction, int>& directions,
                                                 Color c, Square sq, Bitboard occupied,
                                                 File maxFile, Rank maxRank,
                                                 bool wrapFile, bool wrapRank,
                                                 bool quietMode) {
  Bitboard out = 0;
  for (const auto& [d, limit] : directions)
  {
      if (limit == DYNAMIC_SLIDER_LIMIT || limit == MAX_SLIDER_LIMIT)
          continue;
      auto [dr, df] = decode_direction(c == WHITE ? d : Direction(-d));
      if (!dr && !df)
          continue;

      const int minDistance = slider_min_distance(limit);
      const int maxDistance = slider_max_distance(limit);
      out |= wrapped_ray_walk(sq, occupied, maxFile, maxRank, wrapFile, wrapRank, df, dr,
          [&](Square next, bool blocked, int count, Bitboard& out_bb) {
              const bool beyondMin = count >= minDistance;
              const bool beyondMax = maxDistance > 0 && count >= maxDistance;
              if (beyondMin) {
                  if (!quietMode || !blocked)
                      out_bb |= square_bb(next);
              }
              return blocked || beyondMax;
          });
  }
  return out;
}

inline Bitboard Position::wrapped_dynamic_slider_targets(const std::map<Direction, int>& directions,
                                                         Color c, Square sq, Bitboard occupied,
                                                         Bitboard occupiedAll,
                                                         Bitboard ownPieces,
                                                         File maxFile, Rank maxRank,
                                                         bool wrapFile, bool wrapRank,
                                                         bool captureMode,
                                                         bool includeOwnBlockedAttacks) {
  Bitboard out = 0;
  const int boardSquares = (int(maxFile) + 1) * (int(maxRank) + 1);
  for (const auto& [d, limit] : directions)
  {
      if (limit != DYNAMIC_SLIDER_LIMIT)
          continue;

      auto [dr, df] = decode_direction(c == WHITE ? d : Direction(-d));
      if (!dr && !df)
          continue;

      int dist = 1;
      Square current = sq;
      for (int steps = 0; steps < boardSquares; ++steps)
      {
          Square next = SQ_NONE;
          if (!wrapped_destination_square(current, df, dr, maxFile, maxRank, wrapFile, wrapRank, next) || next == sq)
              break;
          if (occupiedAll & square_bb(next))
              ++dist;
          current = next;
      }

      Square dest = sq;
      current = sq;
      bool ok = true;
      for (int i = 0; i < dist; ++i)
      {
          Square next = SQ_NONE;
          if (!wrapped_destination_square(current, df, dr, maxFile, maxRank, wrapFile, wrapRank, next) || next == sq)
          {
              ok = false;
              break;
          }
          if (i + 1 < dist && (occupied & square_bb(next)))
          {
              ok = false;
              break;
          }
          dest = next;
          current = next;
      }

      if (!ok)
          continue;
      if (!captureMode && (occupiedAll & square_bb(dest)))
          continue;
      if (captureMode && !includeOwnBlockedAttacks && (ownPieces & square_bb(dest)))
          continue;
      if (dest != sq)
          out |= square_bb(dest);
  }
  return out;
}

inline Bitboard Position::wrapped_max_slider_targets(const std::map<Direction, int>& directions,
                                                     Color c, Square sq, Bitboard occupied,
                                                     Bitboard ownPieces,
                                                     File maxFile, Rank maxRank,
                                                     bool wrapFile, bool wrapRank,
                                                     bool captureMode,
                                                     bool includeOwnBlockedAttacks) {
  Bitboard out = 0;
  const int boardSquares = (int(maxFile) + 1) * (int(maxRank) + 1);
  for (const auto& [d, limit] : directions)
  {
      if (limit != MAX_SLIDER_LIMIT)
          continue;

      auto [dr, df] = decode_direction(c == WHITE ? d : Direction(-d));
      if (!dr && !df)
          continue;

      Square current = sq;
      Square dest = SQ_NONE;
      for (int steps = 0; steps < boardSquares; ++steps)
      {
          Square next = SQ_NONE;
          if (!wrapped_destination_square(current, df, dr, maxFile, maxRank, wrapFile, wrapRank, next) || next == sq)
              break;

          if (occupied & square_bb(next))
          {
              if (captureMode && (includeOwnBlockedAttacks || !(ownPieces & square_bb(next))))
                  dest = next;
              break;
          }

          dest = next;
          current = next;
      }

      if (dest != SQ_NONE)
          out |= square_bb(dest);
  }
  return out;
}

inline Bitboard wrapped_slider_direction_targets(Direction d, Square sq, Bitboard occupied,
                                                 File maxFile, Rank maxRank,
                                                 bool wrapFile, bool wrapRank,
                                                 bool quietMode) {
  auto [dr, df] = decode_direction(d);
  if (!dr && !df)
      return Bitboard(0);

  return wrapped_ray_walk(sq, occupied, maxFile, maxRank, wrapFile, wrapRank, df, dr,
      [&](Square next, bool blocked, int /*count*/, Bitboard& out_bb) {
          if (!quietMode || !blocked)
              out_bb |= square_bb(next);
      return blocked;
  });
}

template<typename AdvanceFn>
inline Bitboard hopper_targets_impl(const std::map<Direction, int>& directions,
                                    Color c, Square sq, Bitboard occupied,
                                    bool quietMode, AdvanceFn advance) {
  Bitboard out = 0;

  for (const auto& [d, limit] : directions)
  {
      Direction dir = (c == WHITE ? d : -d);
      auto [stepR, stepF] = decode_direction(dir);
      if (!stepR && !stepF)
          continue;

      const int minDistance = slider_min_distance(limit);
      const int maxDistance = slider_max_distance(limit);
      bool hurdleSeen = false;
      int postHurdleCount = 0;
      int totalCount = 0;
      Square current = sq;

      for (;;)
      {
          Square next = SQ_NONE;
          if (!advance(current, dir, stepR, stepF, next) || next == sq)
              break;

          current = next;
          ++totalCount;
          const Bitboard nextBB = square_bb(current);
          const bool blocked = bool(occupied & nextBB);

          if (hurdleSeen)
          {
              ++postHurdleCount;
              const int distanceCount = maxDistance == 1 ? postHurdleCount : totalCount;
              if (distanceCount >= minDistance)
              {
                  if (!quietMode || !blocked)
                      out |= nextBB;
              }
              if (maxDistance > 0 && distanceCount >= maxDistance)
                  break;
          }
          else if (maxDistance > 1 && totalCount >= maxDistance)
              break;

          if (blocked)
          {
              if (!hurdleSeen)
              {
                  hurdleSeen = true;
                  postHurdleCount = 0;
              }
              else
                  break;
          }
      }
  }

  return out;
}

inline Bitboard Position::wrapped_hopper_targets(const std::map<Direction, int>& directions,
                                                 Color c, Square sq, Bitboard occupied,
                                                 File maxFile, Rank maxRank,
                                                 bool wrapFile, bool wrapRank,
                                                 bool quietMode) {
  auto advance = [&](Square current, Direction dir, int stepR, int stepF, Square& next) -> bool {
      (void)dir;
      return wrapped_destination_square(current, stepF, stepR, maxFile, maxRank, wrapFile, wrapRank, next);
  };
  return hopper_targets_impl(directions, c, sq, occupied, quietMode, advance);
}

inline Bitboard Position::hopper_targets(const std::map<Direction, int>& directions,
                                         Color c, Square sq, Bitboard occupied,
                                         bool quietMode) const {
  auto advance = [&](Square current, Direction dir, int stepR, int stepF, Square& next) -> bool {
      next = current + dir;
      if (!is_ok(next))
          return false;
      return int(file_of(next)) - int(file_of(current)) == stepF
          && int(rank_of(next)) - int(rank_of(current)) == stepR;
  };
  return hopper_targets_impl(directions, c, sq, occupied, quietMode, advance);
}

inline Bitboard Position::wrapped_bent_rider_targets(bool griffon, Square sq, Bitboard occupied,
                                                     File maxFile, Rank maxRank,
                                                     bool wrapFile, bool wrapRank,
                                                     bool quietMode) {
  Bitboard out = 0;
  auto add_from_pivot = [&](Square pivot, std::initializer_list<Direction> dirs) {
      for (Direction d : dirs)
          out |= wrapped_slider_direction_targets(d, pivot, occupied, maxFile, maxRank, wrapFile, wrapRank, quietMode);
  };

  struct BentRiderData {
      int df;
      int dr;
      Direction dir1;
      Direction dir2;
  };

  const BentRiderData griffonData[] = {
      { 1,  1, EAST, NORTH},
      {-1,  1, WEST, NORTH},
      { 1, -1, EAST, SOUTH},
      {-1, -1, WEST, SOUTH}
  };

  const BentRiderData manticoreData[] = {
      { 0,  1, NORTH_EAST, NORTH_WEST},
      {-1,  0, NORTH_WEST, SOUTH_WEST},
      { 1,  0, NORTH_EAST, SOUTH_EAST},
      { 0, -1, SOUTH_EAST, SOUTH_WEST}
  };

  const BentRiderData* dataPtr = griffon ? griffonData : manticoreData;

  for (int i = 0; i < 4; ++i)
  {
      const auto& data = dataPtr[i];
      Square dest = SQ_NONE;
      if (wrapped_destination_square(sq, data.df, data.dr, maxFile, maxRank, wrapFile, wrapRank, dest) && dest != sq)
      {
          if (!quietMode || !(occupied & dest))
              out |= dest;
          if (!(occupied & dest))
              add_from_pivot(dest, {data.dir1, data.dir2});
      }
  }

  return out;
}

inline Bitboard Position::wrapped_leap_rider_targets(const std::map<Direction, int>& directions,
                                                     Color c, Square sq, Bitboard occupied,
                                                     File maxFile, Rank maxRank,
                                                     bool wrapFile, bool wrapRank,
                                                     bool quietMode) {
  Bitboard out = 0;
  for (const auto& [d, limit] : directions)
  {
      int currentLimit = limit;
      auto [dr, df] = decode_direction(c == WHITE ? d : Direction(-d));
      if (!dr && !df)
          continue;

      out |= wrapped_ray_walk(sq, occupied, maxFile, maxRank, wrapFile, wrapRank, df, dr,
          [&](Square next, bool blocked, int count, Bitboard& out_bb) {
              if (!quietMode || !blocked)
                  out_bb |= square_bb(next);
              return blocked || (currentLimit > 0 && count >= currentLimit);
          });
  }
  return out;
}

inline Bitboard Position::wrapped_rose_targets(Square from, Bitboard occupied,
                                               File maxFile, Rank maxRank,
                                               bool wrapFile, bool wrapRank,
                                               bool quietMode) {
  Bitboard attack = 0;

  for (int start = 0; start < 8; ++start)
      for (int turn : {-1, 1})
      {
          Square current = from;
          int index = start;
          for (int leg = 0; leg < 7; ++leg)
          {
              Square to = SQ_NONE;
              if (!wrapped_destination_square(current,
                                              RoseSteps[index].second,
                                              RoseSteps[index].first,
                                              maxFile, maxRank, wrapFile, wrapRank, to))
                  break;
              if (to == from)
                  break;
              if (!quietMode || !(occupied & to))
                  attack |= to;
              if (occupied & to)
                  break;
              current = to;
              index = (index + turn + 8) % 8;
          }
      }

  return attack;
}

inline Piece Position::piece_at(Square sq, Bitboard occupied) const {
  if (!(occupied & sq))
      return NO_PIECE;

  if ((st->wallSquares | st->deadSquares) & sq)
      return NO_PIECE;

  if (simulatedInfo)
  {
      const SimulatedMoveInfo& info = *simulatedInfo;
      if (info.addedDeadSquares & sq)
          return NO_PIECE;
      if (!info.typeOccupancy.empty())
          return info.piece_on(sq);

      if (info.castling)
      {
          Square kto, rto;
          castling_destinations(sideToMove, info.from, info.to, kto, rto);
          if (sq == kto)
              return info.castlingKingPiece;
          if (sq == rto)
              return info.castlingRookPiece;
          if (sq == info.from || sq == info.to)
              return NO_PIECE;
      }

      if (sq == info.from && info.sourcePiece != NO_PIECE)
          return info.sourcePiece;
      if (sq == info.effectiveTo && info.placedPiece != NO_PIECE)
          return info.placedPiece;
      if (sq == info.gatingSquare && info.gatingPiece != NO_PIECE)
          return info.gatingPiece;
      if (sq == info.secondarySquare && info.secondaryPiece != NO_PIECE)
          return info.secondaryPiece;
  }

  if (simulatedMove != MOVE_NONE)
  {
      Square from = from_sq(simulatedMove);
      Square to = to_sq(simulatedMove);
      Color us = sideToMove;

      if (type_of(simulatedMove) == CASTLING)
      {
          Square kto, rto;
          castling_destinations(us, from, to, kto, rto);
          if (sq == kto)
              return moved_piece(simulatedMove);
          if (sq == rto)
          {
              Piece rook = piece_on(to);
              return rook == NO_PIECE ? make_piece(us, ROOK) : rook;
          }
      }

      if (sq == to)
      {
          if (is_promotion_move(simulatedMove))
              return make_piece(us, promotion_type(simulatedMove));
          return moved_piece(simulatedMove);
      }

      if (sq == secondary_drop_square(simulatedMove))
      {
          return make_piece(us, dropped_piece_type(simulatedMove));
      }

      return piece_on(sq);
  }

  Bitboard vacated = pieces() & ~occupied;
  if (!vacated)
  {
      if (pieces() & sq)
          return piece_on(sq);
      return NO_PIECE;
  }

  if (more_than_one(vacated)) {
      // Guard the castling interpretation: kingless or multi-king positions
      // must not reach the single-king lookup below.
      Square fromK = count<KING>(sideToMove) == 1 ? square<KING>(sideToMove) : SQ_NONE;
      if (is_ok(fromK) && (vacated & fromK)) {
          Square fromR = lsb(vacated & ~square_bb(fromK));
          Square toK, toR;
          castling_destinations(sideToMove, fromK, fromR, toK, toR);
          if (sq == toK)
              return piece_on(fromK);
          if (sq == toR)
              return piece_on(fromR);
      }
      return piece_on(sq);
  }

  Square from = lsb(vacated);
  Piece mover = piece_on(from);

  if (!(pieces() & sq))
      return mover;

  return piece_on(sq);
}

inline Position::HopperSquareProps Position::get_hopper_square_props(Square s, Bitboard occupied, Color friendlyColor, Piece pc) const {
    HopperSquareProps props;
    Bitboard sBB = square_bb(s);
    props.isOccupied = (occupied & sBB);
    props.isWall = (st->wallSquares & sBB);
    props.isDead = (st->deadSquares & sBB)
                 || (simulatedInfo && (simulatedInfo->addedDeadSquares & sBB));

    PieceType pcPt = type_of(pc);
    props.pcSet = pcPt == NO_PIECE_TYPE ? NO_PIECE_SET : piece_set(pcPt);

    props.isFriendly = props.isOccupied && pc != NO_PIECE && color_of(pc) == friendlyColor;
    props.isEnemy = props.isOccupied && pc != NO_PIECE && !props.isFriendly;
    props.special = (props.isEnemy ? PieceInfo::HopperProfile::ENEMY : 0)
                  | (props.isFriendly ? PieceInfo::HopperProfile::FRIENDLY : 0)
                  | (props.isWall ? PieceInfo::HopperProfile::WALL : 0)
                  | (props.isDead ? PieceInfo::HopperProfile::DEAD : 0);
    return props;
}

inline bool Position::is_valid_hopper_destination(const PieceInfo::HopperProfile& profile, int hurdlesHit, int distToFirstHurdle, int distFromLastHurdle) const {
    return hurdlesHit >= profile.hurdlesMin && hurdlesHit <= profile.hurdlesMax
        && distToFirstHurdle >= profile.preMin && distToFirstHurdle <= profile.preMax
        && distFromLastHurdle >= profile.postMin && distFromLastHurdle <= profile.postMax
        && (profile.equiRule != PieceInfo::EQUI_HOPPER || distFromLastHurdle == distToFirstHurdle);
}

template <bool Initial>
inline Bitboard Position::special_rider_bb(const PieceInfo* pi, MoveModality modality,
                                           Square sq, Bitboard occupied,
                                           Bitboard occupiedAll, Bitboard boardMask, Bitboard ownPieces,
                                           Color c, bool captureMode,
                                           bool includeOwnBlockedAttacks) const
{
  const uint8_t augment = pi->riderAugmentMask;
  if (!augment && pi->universalHopper[Initial][modality].empty())
      return Bitboard(0);
  Bitboard b = 0;

  if (augment & PieceInfo::AUGMENT_DYNAMIC)
  {
      std::map<Direction, int> pureDynamicDirs;
      Bitboard combinedDynamicHopperAttacks = 0;

      for (auto const& [d, limit] : pi->slider[Initial][modality])
      {
          if (limit != DYNAMIC_SLIDER_LIMIT) continue;

          auto hopIt = pi->universalHopper[Initial][modality].find(d);
          if (hopIt != pi->universalHopper[Initial][modality].end())
          {
              std::map<Direction, int> singleDirSlider = {{d, DYNAMIC_SLIDER_LIMIT}};
              std::map<Direction, PieceInfo::HopperProfile> singleDirHopper = {{d, hopIt->second}};

              Bitboard transparentPieces = 0;
              Bitboard occ = occupied;
              while (occ)
              {
                  Square s = pop_lsb(occ);
                  HopperSquareProps props = get_hopper_square_props(s, occupied, c, piece_at(s, occupied));
                  if (((hopIt->second.transparentSpecialTypes & props.special) != 0) || bool(hopIt->second.transparentPieceTypes & props.pcSet))
                      transparentPieces |= square_bb(s);
              }

              Bitboard dynBlockers = occupied & ~transparentPieces;

              Bitboard b_dyn = Position::dynamic_slider_bb(singleDirSlider, sq, dynBlockers, occupiedAll, c, ownPieces, captureMode, includeOwnBlockedAttacks);
              Bitboard b_hop = hopIt->second.isHopper
                               ? universal_hopper_bb(singleDirHopper, sq, occupied, ownPieces, c, captureMode, includeOwnBlockedAttacks)
                               : ~Bitboard(0);

              combinedDynamicHopperAttacks |= (b_dyn & b_hop);
          }
          else
          {
              pureDynamicDirs[d] = DYNAMIC_SLIDER_LIMIT;
          }
      }

      if (!pureDynamicDirs.empty())
          b |= Position::dynamic_slider_bb(pureDynamicDirs, sq, occupied, occupiedAll, c, ownPieces, captureMode, includeOwnBlockedAttacks);

      b |= combinedDynamicHopperAttacks;
  }

  if (augment & PieceInfo::AUGMENT_MAX)
      b |= Position::max_slider_bb(pi->slider[Initial][modality], sq, occupied, boardMask, ownPieces, c, captureMode, includeOwnBlockedAttacks);

  if (!pi->universalHopper[Initial][modality].empty())
  {
      std::map<Direction, PieceInfo::HopperProfile> remainingHopperDirs;
      for (auto const& [d, profile] : pi->universalHopper[Initial][modality])
      {
          auto sliderIt = pi->slider[Initial][modality].find(d);
          if (sliderIt == pi->slider[Initial][modality].end() || sliderIt->second != DYNAMIC_SLIDER_LIMIT)
              remainingHopperDirs[d] = profile;
      }
      if (!remainingHopperDirs.empty())
          b |= universal_hopper_bb(remainingHopperDirs, sq, occupied, ownPieces, c, captureMode, includeOwnBlockedAttacks);
  }

  return b;
}

template<typename AdvanceFn, typename MidpointFn>
inline Bitboard Position::universal_hopper_targets_impl(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                                        Square sq, Bitboard occupied,
                                                        Bitboard ownPieces, Color c,
                                                        bool captureMode,
                                                        bool includeOwnBlockedAttacks,
                                                        AdvanceFn advance,
                                                        MidpointFn midpoint) const
{
    Bitboard b = 0;
    for (const auto& it : profiles) {
        Direction dir = (c == WHITE ? it.first : -it.first);
        const PieceInfo::HopperProfile& profile = it.second;
        auto [stepR, stepF] = decode_direction(dir);

        int hurdlesHit = 0;
        int dist = 0;
        int distToFirstHurdle = 0;
        int distFromLastHurdle = 0;
        Square current = sq;
        const int maxRaySteps = SQUARE_NB - 1;

        for (;;)
        {
            if (dist >= maxRaySteps)
                break;
            Square next;
            if (!advance(current, dir, stepR, stepF, next))
                break;
            if (next == sq)
                break;
            dist++;
            current = next;

            Bitboard sBB = square_bb(current);
            HopperSquareProps props = get_hopper_square_props(current, occupied, c, piece_at(current, occupied));

            bool isDestination = false;
            if (profile.equiRule != PieceInfo::EQUI_STOPPER && !props.isWall && !props.isDead) {
                // For CAPTURE_DEST, only treat occupied enemy squares as destinations
                // after at least one hurdle has already been crossed. Otherwise the
                // enemy square must still be processed as a hurdle/blocker.
                isDestination = (!captureMode && !props.isOccupied)
                             || (captureMode
                                 && profile.captureMode == PieceInfo::CAPTURE_DEST
                                 && props.isEnemy
                                 && hurdlesHit > 0);
            }

            if (isDestination) {
                if (is_valid_hopper_destination(profile, hurdlesHit, distToFirstHurdle, distFromLastHurdle + 1)) {
                    if (includeOwnBlockedAttacks || !(ownPieces & sBB))
                        b |= sBB;
                }
                distFromLastHurdle++;
                if (props.isOccupied)
                    break;
                continue;
            }

            if (props.isOccupied || props.isWall || props.isDead) {
                if (((profile.transparentSpecialTypes & props.special) != 0) || bool(profile.transparentPieceTypes & props.pcSet)) {
                    distFromLastHurdle++;
                    continue;
                }

                if (((profile.hurdleSpecialTypes & props.special) != 0) || bool(profile.hurdlePieceTypes & props.pcSet)) {
                    hurdlesHit++;
                    if (hurdlesHit == 1) distToFirstHurdle = dist;

                    if (profile.equiRule == PieceInfo::EQUI_STOPPER && hurdlesHit >= profile.hurdlesMin && hurdlesHit <= profile.hurdlesMax) {
                        if (dist % 2 == 0 && dist >= profile.preMin && dist <= profile.preMax) {
                            Square mid;
                            if (midpoint(sq, dir, dist, stepR, stepF, mid)) {
                                if (includeOwnBlockedAttacks || !(ownPieces & square_bb(mid)))
                                    b |= mid;
                            }
                        }
                    }

                    distFromLastHurdle = 0;
                    if (hurdlesHit > profile.hurdlesMax) break;
                    continue;
                } else break; // Blocked
            } else {
                distFromLastHurdle++;
            }

            // Validation
            if (profile.equiRule != PieceInfo::EQUI_STOPPER && is_valid_hopper_destination(profile, hurdlesHit, distToFirstHurdle, distFromLastHurdle)) {
                if (includeOwnBlockedAttacks || !(ownPieces & sBB))
                    b |= sBB;
            }
        }
    }
    return b;
}

inline Bitboard Position::universal_hopper_bb(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                              Square sq, Bitboard occupied,
                                              Bitboard ownPieces, Color c,
                                              bool captureMode,
                                              bool includeOwnBlockedAttacks) const
{
    auto advance = [&](Square current, Direction dir, int stepR, int stepF, Square& next) -> bool {
        next = current + dir;
        if (!is_ok(next))
            return false;
        return int(file_of(next)) - int(file_of(current)) == stepF
            && int(rank_of(next)) - int(rank_of(current)) == stepR;
    };
    auto midpoint = [&](Square origin, Direction dir, int dist, int stepR, int stepF, Square& mid) -> bool {
        (void)stepR;
        (void)stepF;
        mid = origin + (dir * (dist / 2));
        return true;
    };
    return universal_hopper_targets_impl(profiles, sq, occupied, ownPieces, c, captureMode, includeOwnBlockedAttacks, advance, midpoint);
}

inline Bitboard Position::wrapped_universal_hopper_targets(const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                                           Color c, Square sq, Bitboard occupied, Bitboard ownPieces,
                                                           File maxFile, Rank maxRank,
                                                           bool wrapFile, bool wrapRank,
                                                           bool captureMode,
                                                           bool includeOwnBlockedAttacks) const {
    auto advance = [&](Square current, Direction dir, int stepR, int stepF, Square& next) -> bool {
        (void)dir;
        return wrapped_destination_square(current, stepF, stepR, maxFile, maxRank, wrapFile, wrapRank, next);
    };
    auto midpoint = [&](Square origin, Direction dir, int dist, int stepR, int stepF, Square& mid) -> bool {
        (void)dir;
        return wrapped_destination_square(origin, (dist / 2) * stepF, (dist / 2) * stepR, maxFile, maxRank, wrapFile, wrapRank, mid);
    };
    return universal_hopper_targets_impl(profiles, sq, occupied, ownPieces, c, captureMode, includeOwnBlockedAttacks, advance, midpoint);
}

inline bool Position::is_lame_blocked(Square from, Square to, const PieceInfo::LameProfile& profile,
                                      Bitboard occupied) const
{
    auto adjust_delta = [](int delta, int size) {
        if (size <= 1)
            return delta;
        if (std::abs(delta + size) < std::abs(delta))
            delta += size;
        else if (std::abs(delta - size) < std::abs(delta))
            delta -= size;
        return delta;
    };

    auto advance = [&](Square cur, int stepF, int stepR, Square& next) -> bool {
        if (topology_wraps())
            return wrapped_destination_square(cur, stepF, stepR, max_file(), max_rank(), wraps_files(), wraps_ranks(), next);

        next = cur + Direction(stepR * FILE_NB + stepF);
        if (!is_ok(next))
            return false;

        return int(file_of(next)) - int(file_of(cur)) == stepF
            && int(rank_of(next)) - int(rank_of(cur)) == stepR;
    };

    struct PathBuffer {
        std::array<Square, SQUARE_NB> squares;
        size_t size = 0;
    };

    auto push_path = [](PathBuffer& path, Square sq) -> bool {
        if (path.size >= path.squares.size())
            return false;
        path.squares[path.size++] = sq;
        return true;
    };

    auto build_path = [&](PieceInfo::LameProfile::PathType pathType, PathBuffer& path) -> bool {
        path.size = 0;
        Square cur = from;
        while (cur != to)
        {
            int df = int(file_of(to)) - int(file_of(cur));
            int dr = int(rank_of(to)) - int(rank_of(cur));
            if (topology_wraps())
            {
                df = adjust_delta(df, int(max_file()) + 1);
                dr = adjust_delta(dr, int(max_rank()) + 1);
            }

            if (df == 0 && dr == 0)
                break;

            const int stepF = (df > 0) - (df < 0);
            const int stepR = (dr > 0) - (dr < 0);
            Square next = SQ_NONE;
            bool moved = false;

            switch (pathType)
            {
            case PieceInfo::LameProfile::ORTH_FIRST:
                if (df != 0 && dr != 0)
                {
                    if (std::abs(df) > std::abs(dr))
                        moved = advance(cur, stepF, 0, next);
                    else if (std::abs(df) < std::abs(dr))
                        moved = advance(cur, 0, stepR, next);
                    else
                        moved = advance(cur, stepF, stepR, next);
                }
                else if (df != 0)
                    moved = advance(cur, stepF, 0, next);
                else
                    moved = advance(cur, 0, stepR, next);
                break;
            case PieceInfo::LameProfile::DIAG_FIRST:
                if (df != 0 && dr != 0)
                    moved = advance(cur, stepF, stepR, next);
                else if (df != 0)
                    moved = advance(cur, stepF, 0, next);
                else
                    moved = advance(cur, 0, stepR, next);
                break;
            case PieceInfo::LameProfile::ANY_PATH:
                if (df != 0 && dr != 0)
                    moved = advance(cur, stepF, stepR, next);
                else if (df != 0)
                    moved = advance(cur, stepF, 0, next);
                else
                    moved = advance(cur, 0, stepR, next);
                break;
            case PieceInfo::LameProfile::MIDPOINT:
                if (std::abs(df) > std::abs(dr))
                    moved = advance(cur, stepF, 0, next);
                else if (std::abs(df) < std::abs(dr))
                    moved = advance(cur, 0, stepR, next);
                else if (df != 0 && dr != 0)
                    moved = advance(cur, stepF, stepR, next);
                else if (df != 0)
                    moved = advance(cur, stepF, 0, next);
                else
                    moved = advance(cur, 0, stepR, next);
                break;
            }

            if (!moved)
                return false;
            cur = next;
            if (cur != to)
                if (!push_path(path, cur))
                    return false;
        }
        return cur == to;
    };

    // A lame Ferz is the only verified special case outside the generic path
    // profiles: a one-step diagonal move is blocked only when both orthogonal
    // corner squares are occupied.
    auto lame_ferz_blocked = [&]() -> bool {
        if (profile.limit != -1)
            return false;

        int df = int(file_of(to)) - int(file_of(from));
        int dr = int(rank_of(to)) - int(rank_of(from));
        if (topology_wraps())
        {
            df = adjust_delta(df, int(max_file()) + 1);
            dr = adjust_delta(dr, int(max_rank()) + 1);
        }
        if (std::abs(df) != 1 || std::abs(dr) != 1)
            return false;

        const int stepF = (df > 0) - (df < 0);
        const int stepR = (dr > 0) - (dr < 0);
        Square orthFile = SQ_NONE;
        Square orthRank = SQ_NONE;
        if (!advance(from, stepF, 0, orthFile) || !advance(from, 0, stepR, orthRank))
            return true;
        return bool((occupied & square_bb(orthFile)) && (occupied & square_bb(orthRank)));
    };

    auto path_blocked = [&](const PathBuffer& path, bool midpointOnly) -> bool {
        if (!path.size)
            return false;

        if (!midpointOnly)
        {
            for (size_t i = 0; i < path.size; ++i)
                if (occupied & square_bb(path.squares[i]))
                    return true;
            return false;
        }

        if (path.size == 1)
            return bool(occupied & square_bb(path.squares[0]));
        if (path.size == 2)
            return bool(occupied & (square_bb(path.squares[0]) | square_bb(path.squares[1])));

        // path:mid is FSF midpoint compatibility extended to the central segment
        // for longer generated paths, not a single mathematical midpoint square.
        for (size_t i = 1; i + 1 < path.size; ++i)
            if (occupied & square_bb(path.squares[i]))
                return true;
        return false;
    };

    PathBuffer path;

    auto path_type_blocked = [&](PieceInfo::LameProfile::PathType pathType) -> bool {
        if (lame_ferz_blocked())
            return true;
        if (!build_path(pathType, path))
            return true;
        return path_blocked(path, pathType == PieceInfo::LameProfile::MIDPOINT);
    };

    auto any_shortest_path_blocked = [&]() -> bool {
        if (lame_ferz_blocked())
            return true;

        path.size = 0;

        int targetDf = int(file_of(to)) - int(file_of(from));
        int targetDr = int(rank_of(to)) - int(rank_of(from));
        if (topology_wraps())
        {
            targetDf = adjust_delta(targetDf, int(max_file()) + 1);
            targetDr = adjust_delta(targetDr, int(max_rank()) + 1);
        }

        const int minSteps = std::max(std::abs(targetDf), std::abs(targetDr));
        if (!minSteps)
            return false;

        auto search = [&](auto&& self, Square cur, int remaining) -> bool {
            if (!remaining)
                return cur == to && !path_blocked(path, false);

            int df = int(file_of(to)) - int(file_of(cur));
            int dr = int(rank_of(to)) - int(rank_of(cur));
            if (topology_wraps())
            {
                df = adjust_delta(df, int(max_file()) + 1);
                dr = adjust_delta(dr, int(max_rank()) + 1);
            }

            const int stepF = (df > 0) - (df < 0);
            const int stepR = (dr > 0) - (dr < 0);
            const std::array<std::pair<int, int>, 3> steps = {{
                {stepF, stepR},
                {stepF, 0},
                {0, stepR}
            }};

            for (const auto& [sf, sr] : steps)
            {
                if (!sf && !sr)
                    continue;

                Square next = SQ_NONE;
                if (!advance(cur, sf, sr, next))
                    continue;

                int nextDf = int(file_of(to)) - int(file_of(next));
                int nextDr = int(rank_of(to)) - int(rank_of(next));
                if (topology_wraps())
                {
                    nextDf = adjust_delta(nextDf, int(max_file()) + 1);
                    nextDr = adjust_delta(nextDr, int(max_rank()) + 1);
                }
                if (std::max(std::abs(nextDf), std::abs(nextDr)) != remaining - 1)
                    continue;

                if (next != to)
                    if (!push_path(path, next))
                        continue;
                const bool clear = self(self, next, remaining - 1);
                if (next != to)
                    --path.size;
                if (clear)
                    return true;
            }
            return false;
        };

        return !search(search, from, minSteps);
    };

    switch (profile.path)
    {
    case PieceInfo::LameProfile::ORTH_FIRST:
        return path_type_blocked(PieceInfo::LameProfile::ORTH_FIRST);
    case PieceInfo::LameProfile::DIAG_FIRST:
        return path_type_blocked(PieceInfo::LameProfile::DIAG_FIRST);
    case PieceInfo::LameProfile::ANY_PATH:
        return any_shortest_path_blocked();
    case PieceInfo::LameProfile::MIDPOINT:
        return path_type_blocked(PieceInfo::LameProfile::MIDPOINT);
    }
    return false;
}

inline Bitboard Position::lame_leaper_bb(const std::map<Direction, PieceInfo::LameProfile>& profiles,
                                         Square sq, Bitboard occupied, Color c, bool quietMode) const
{
    if (profiles.empty())
        return 0;

    Bitboard b = 0;
    // LameProfile::limit uses -1 for a single leap, 0 for an unlimited rider,
    // and positive values for a bounded rider hop count.
    const int maxSteps = topology_wraps() ? popcount(board_bb())
                                         : std::max(int(max_file()), int(max_rank())) + 1;
    for (const auto& it : profiles)
    {
        Direction dir = (c == WHITE ? it.first : -it.first);
        const PieceInfo::LameProfile& profile = it.second;
        auto delta = decode_direction(dir);
        int dr = delta.first;
        int df = delta.second;

        auto advance_once = [&](Square cur, Square& next) -> bool
        {
            if (topology_wraps())
                return wrapped_destination_square(cur, df, dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next);

            next = cur + dir;
            if (!is_ok(next))
                return false;

            return int(file_of(next)) - int(file_of(cur)) == df
                && int(rank_of(next)) - int(rank_of(cur)) == dr;
        };

        Square cur = sq;
        int steps = 0;
        while (steps < maxSteps)
        {
            if (profile.limit > 0 && steps >= profile.limit)
                break;

            Square to = SQ_NONE;
            if (!advance_once(cur, to))
                break;

            if (to == sq)
                break;

            Square from = cur;
            cur = to;
            ++steps;
            Bitboard toBB = square_bb(to);
            bool occupiedDestination = occupied & toBB;

            if (is_lame_blocked(from, to, profile, occupied))
                break;

            if (!quietMode || !occupiedDestination)
                b |= to;

            if (occupiedDestination)
                break;

            if (profile.limit < 0)
                break;
        }
    }
    return b;
}

template <bool Initial, bool FilterMobility>
inline Bitboard Position::attacks_from(Color c, PieceType pt, Square s) const {
  assert(pt != NO_PIECE_TYPE);
  Bitboard occupancy = byTypeBB[ALL_PIECES];
  if (const SpellContext* spellCtx = current_spell_context(); spellCtx && c == sideToMove)
      occupancy &= ~spellCtx->jumpRemoved;
  return attacks_from<Initial, FilterMobility>(c, pt, s, occupancy);
}


template <bool Initial, bool FilterMobility>
inline Bitboard Position::attacks_from(Color c, PieceType pt, Square s, Bitboard occupancy) const {
  assert(pt != NO_PIECE_TYPE);

  PieceType movePt = effective_piece_type(pt);
  const PieceInfo* pi = pieceMap.get(movePt);
  Bitboard occ = occupancy;
  if (pi && pi->friendlyJump)
      occ &= ~pieces(c);

  if (topology_wraps())
  {
      const bool wrapFile = wraps_files();
      const bool wrapRank = wraps_ranks();
      Bitboard b = 0;

      if (pt == PAWN)
      {
          const int forward = c == WHITE ? 1 : -1;
          Square to = SQ_NONE;
          if (wrapped_destination_square(s, -1, forward, max_file(), max_rank(), wrapFile, wrapRank, to) && to != s)
              b |= to;
          if (wrapped_destination_square(s, 1, forward, max_file(), max_rank(), wrapFile, wrapRank, to) && to != s)
              b |= to;
          return b & (FilterMobility ? board_bb(c, pt) : board_bb());
      }

      b |= configured_wrapped_targets<MODALITY_CAPTURE, 0>(pi, c, s, occ, occupancy, wrapFile, wrapRank);

      if (initial_attack_enabled<Initial>(c, pt, s))
      {
          b |= configured_wrapped_targets<MODALITY_CAPTURE, 1>(pi, c, s, occ, occupancy, wrapFile, wrapRank);
      }

      return b & (FilterMobility ? board_bb(c, pt) : board_bb());
  }

  const bool needsGenericAttackAssembly = bool(pieceMap.generic_attack_assembly_types() & piece_set(movePt));

  if (!needsGenericAttackAssembly && fast_attacks() && (pt != KING || king_type() == KING))
  {
      Bitboard b = 0;
      switch (pt)
      {
      case PAWN:
          b = pawn_attacks_bb(c, s);
          break;
      case KNIGHT:
          b = this->attacks_bb<KNIGHT>(s);
          break;
      case BISHOP:
          b = this->attacks_bb<BISHOP>(s, occ);
          break;
      case ROOK:
          b = this->attacks_bb<ROOK>(s, occ);
          break;
      case QUEEN:
          b = this->attacks_bb<BISHOP>(s, occ) | this->attacks_bb<ROOK>(s, occ);
          break;
      case KING:
      case COMMONER:
          b = this->attacks_bb<KING>(s);
          break;
      case ARCHBISHOP:
          b = this->attacks_bb<BISHOP>(s, occ) | this->attacks_bb<KNIGHT>(s);
          break;
      case CHANCELLOR:
          b = this->attacks_bb<ROOK>(s, occ) | this->attacks_bb<KNIGHT>(s);
          break;
      case IMMOBILE_PIECE:
          b = Bitboard(0);
          break;
      default:
          b = attacks_bb(c, pt, s, occ);
          break;
      }
      return b & (FilterMobility ? board_bb(c, pt) : board_bb());
  }

  if (!needsGenericAttackAssembly && fast_attacks2() && (pt != KING || king_type() == KING))
      return attacks_bb(c, pt, s, occ) & (FilterMobility ? board_bb(c, pt) : board_bb());

  if ((fast_attacks() || fast_attacks2()) && !needsGenericAttackAssembly)
      return attacks_bb(c, movePt, s, occ) & (FilterMobility ? board_bb(c, pt) : board_bb());

  Bitboard b = attacks_bb(c, movePt, s, occ);

  b |= configured_ordinary_targets<MODALITY_CAPTURE, 0>(pi, c, s, occ, occupancy, movePt);

  if (initial_attack_enabled<Initial>(c, pt, s))
  {
      b |= configured_ordinary_targets<MODALITY_CAPTURE, 1>(pi, c, s, occ, occupancy, movePt);
  }


  // Xiangqi soldier
  if (pt == SOLDIER && !(zone_bb(c, var->soldierPromotionRank, max_rank()) & s))
      b &= file_bb(file_of(s));
  // Janggi cannon restrictions
  if (pt == JANGGI_CANNON)
  {
      b &= ~pieces(pt);
      b &= attacks_bb(c, pt, s, (occ ^ pieces(pt)));
  }
  // Janggi palace moves
  if (diagonal_lines() & s)
  {
      PieceType diagType = movePt == WAZIR ? FERS : movePt == SOLDIER ? PAWN : movePt == ROOK ? BISHOP : NO_PIECE_TYPE;
      if (diagType)
          b |= attacks_from<Initial, FilterMobility>(c, diagType, s, occ) & diagonal_lines();
      else if (movePt == JANGGI_CANNON)
          b |= janggi_cannon_diagonal_targets(s, occ)
              & ~pieces(pt)
              & diagonal_lines();
  }
  return b & (FilterMobility ? board_bb(c, pt) : board_bb());
}

template <bool Initial>
inline Bitboard Position::moves_from(Color c, PieceType pt, Square s) const {
  assert(pt != NO_PIECE_TYPE);
  Bitboard occupancy = byTypeBB[ALL_PIECES];
  if (const SpellContext* spellCtx = current_spell_context(); spellCtx && c == sideToMove)
      occupancy &= ~spellCtx->jumpRemoved;
  return moves_from<Initial>(c, pt, s, occupancy);
}

template <bool Initial>
inline Bitboard Position::moves_from(Color c, PieceType pt, Square s, Bitboard occupancy) const {
    assert(pt != NO_PIECE_TYPE);

    PieceType movePt = effective_piece_type(pt);
    const PieceInfo* pi = pieceMap.get(movePt);
    Bitboard occ = occupancy;
    if (pi && pi->friendlyJump)
        occ &= ~pieces(c);

    Bitboard extraDestinations = 0x00;

    if (topology_wraps())
    {
        const bool wrapFile = wraps_files();
        const bool wrapRank = wraps_ranks();

        if (pt == PAWN)
        {
            Bitboard b = 0;
            const int forward = c == WHITE ? 1 : -1;
            Square to = SQ_NONE;
            if (wrapped_destination_square(s, 0, forward, max_file(), max_rank(), wrapFile, wrapRank, to) && to != s && !(occ & to))
            {
                b |= square_bb(to);
                if ((double_step_region(c, pt) & s)
                    && (Initial || (double_step_region(c, pt) == AllSquares) || (not_moved_pieces(c) & s))
                    && wrapped_destination_square(to, 0, forward, max_file(), max_rank(), wrapFile, wrapRank, to)
                    && !(occ & to))
                    b |= square_bb(to);
            }
            if ((triple_step_region(c, pt) & s) && (Initial || (triple_step_region(c, pt) == AllSquares) || (not_moved_pieces(c) & s)))
            {
                Square s1 = SQ_NONE, s2 = SQ_NONE, s3 = SQ_NONE;
                if (wrapped_destination_square(s, 0, forward, max_file(), max_rank(), wrapFile, wrapRank, s1)
                    && !(occ & s1)
                    && wrapped_destination_square(s1, 0, forward, max_file(), max_rank(), wrapFile, wrapRank, s2)
                    && !(occ & s2)
                    && wrapped_destination_square(s2, 0, forward, max_file(), max_rank(), wrapFile, wrapRank, s3)
                    && !(occ & s3))
                    b |= square_bb(s3);
            }
            return b & board_bb(c, pt);
        }

        Bitboard b = 0;
        b |= configured_wrapped_targets<MODALITY_QUIET, 0>(pi, c, s, occ, occupancy, wrapFile, wrapRank);

        if ((double_step_region(c, pt) & s) && (Initial || (double_step_region(c, pt) == AllSquares) || (not_moved_pieces(c) & s)))
        {
            b |= configured_wrapped_targets<MODALITY_QUIET, 1>(pi, c, s, occ, occupancy, wrapFile, wrapRank);
        }

        return b & board_bb(c, pt);
    }

    // Piece specific double/triple step region
    // It adds new moves to the pieces, enabling the piece to move 2 or 3 squares ahead
    // Since double step is introduced in variants where pawns cannot capture forward, capturing moves are not included here.
    // Double/Triple step cannot attack other pieces, so attacks_from(Color c, PieceType pt, Square s) is not changed
    // Use explicit shifts because the direction is selected at runtime by the piece color.
    const Bitboard explicitTripleStepRegion = var->tripleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    const Bitboard explicitDoubleStepRegion = var->doubleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[pt]);
    Bitboard piecePosition = square_bb(s);  //Bitboard where only the bit which refers to the square that the piece starts the move (original square) is 1
    const bool pawnLikeHasCustomNonStepQuietMovement =
           !pi->slider[0][MODALITY_QUIET].empty()
        || !pi->leapRider[0][MODALITY_QUIET].empty()
        || !pi->hopper[0][MODALITY_QUIET].empty()
        || !pi->tupleSlider[0][MODALITY_QUIET].empty()
        || !pi->tupleSteps[0][MODALITY_QUIET].empty()
        || !pi->stepsLame[0][MODALITY_QUIET].empty()
        || !pi->stepsLame[1][MODALITY_QUIET].empty()
        || !pi->universalHopper[0][MODALITY_QUIET].empty()
        || pi->griffon[0][MODALITY_QUIET]
        || pi->manticore[0][MODALITY_QUIET]
        || pi->rose[0][MODALITY_QUIET];
    const bool usesGenericPawnLikeStepHelper =
           (pt == PAWN || (pawn_like_types(c) & piece_set(pt)))
        && !pi->has_explicit_initial_moves()
        && !pawnLikeHasCustomNonStepQuietMovement
        && !explicitTripleStepRegion
        && !explicitDoubleStepRegion;
    const Bitboard tripleStepRegion = usesGenericPawnLikeStepHelper ? this->triple_step_region(c, pt)
                                                                    : explicitTripleStepRegion;
    if (tripleStepRegion & piecePosition)  //If the original square is in tripleStepRegion
    {
        Bitboard extraMultipleStepMoveDestinations = 0x00;  //Bitboard where extra legal multi-step destination square bits are 1
        Bitboard oneSquareAhead = (c == WHITE) ? piecePosition << NORTH : piecePosition >> NORTH;
        if (!(oneSquareAhead & occ))  //If the square which is 1 square ahead of original square is NOT blocked
        {
            extraMultipleStepMoveDestinations |= oneSquareAhead;  //Add the square which is 1 square ahead of original square to destination squares for triple step
            Bitboard twoSquareAhead = (c == WHITE) ? piecePosition << NORTH << NORTH : piecePosition >> NORTH >> NORTH;
            if (!(twoSquareAhead & occ))  //If the square which is 2 squares ahead of original square is NOT blocked
            {
                extraMultipleStepMoveDestinations |= twoSquareAhead;  //Add the square which is 2 squares ahead of original square to destination squares for triple step
                Bitboard threeSquareAhead = (c == WHITE) ? piecePosition << NORTH << NORTH << NORTH : piecePosition >> NORTH >> NORTH >> NORTH;
                if (!(threeSquareAhead & occ))  //If the square which is 3 squares ahead of original square is NOT blocked
                {
                    extraMultipleStepMoveDestinations |= threeSquareAhead;  //Add the square which is 3 squares ahead of original square to destination squares for triple step
                }
            }
        }
        extraDestinations |= extraMultipleStepMoveDestinations; //Add destination squares to base board
    }
    Bitboard doubleStepRegion = usesGenericPawnLikeStepHelper ? this->double_step_region(c, pt)
                                                              : explicitDoubleStepRegion;
    if (doubleStepRegion & piecePosition)  //If the original square is in doubleStepRegion
    {
        Bitboard extraMultipleStepMoveDestinations = 0x00;  //Bitboard where extra legal multi-step destination square bits are 1
        Bitboard oneSquareAhead = (c == WHITE) ? piecePosition << NORTH : piecePosition >> NORTH;
        if (!(oneSquareAhead & occ))  //If the square which is 1 square ahead of original square is NOT blocked
        {
            extraMultipleStepMoveDestinations |= oneSquareAhead;  //Add the square which is 1 square ahead of original square to destination squares for double step
            Bitboard twoSquareAhead = (c == WHITE) ? piecePosition << NORTH << NORTH : piecePosition >> NORTH >> NORTH;
            if (!(twoSquareAhead & occ))  //If the square which is 2 squares ahead of original square is NOT blocked
            {
                extraMultipleStepMoveDestinations |= twoSquareAhead;  //Add the square which is 2 squares ahead of original square to destination squares for double step
            }
        }
        extraDestinations |= extraMultipleStepMoveDestinations; //Add destination squares to base board
    }

  Bitboard b = (moves_bb<false>(c, movePt, s, occ) | extraDestinations);

  b |= configured_ordinary_targets<MODALITY_QUIET, 0>(pi, c, s, occ, occupancy, movePt);

  if (initial_move_enabled<Initial>(c, pt, s))
  {
      b |= configured_ordinary_targets<MODALITY_QUIET, 1>(pi, c, s, occ, occupancy, movePt);
  }
  // Xiangqi soldier
  if (pt == SOLDIER && !(zone_bb(c, var->soldierPromotionRank, max_rank()) & s))
      b &= file_bb(file_of(s));
  // Janggi cannon restrictions
  if (pt == JANGGI_CANNON)
  {
      b &= ~pieces(pt);
      b &= moves_bb<false>(c, pt, s, (occ ^ pieces(pt)));
  }
  // Janggi palace moves
  if (diagonal_lines() & s)
  {
      PieceType diagType = movePt == WAZIR ? FERS : movePt == SOLDIER ? PAWN : movePt == ROOK ? BISHOP : NO_PIECE_TYPE;
      if (diagType)
          b |= attacks_bb(c, diagType, s, occ) & diagonal_lines();
      else if (movePt == JANGGI_CANNON)
          b |= janggi_cannon_diagonal_targets(s, occ)
              & ~pieces(pt)
              & diagonal_lines();
  }
  return b & board_bb(c, pt);
}

inline Bitboard Position::push_targets_from(Color c, PieceType pt, Square s) const {
  if (topology_wraps())
      return (attacks_from(c, pt, s, Bitboard(0)) | moves_from(c, pt, s, Bitboard(0))) & board_bb(c, pt);
  return (PseudoAttacks[c][pt][s] | PseudoMoves[0][c][pt][s]) & board_bb(c, pt);
}

inline Bitboard Position::attackers_to(Square s) const {
  return attackers_to(s, pieces());
}

inline Bitboard Position::attackers_to(Square s, Color c) const {
  return attackers_to(s, byTypeBB[ALL_PIECES], c);
}

inline Bitboard Position::attackers_to(Square s, Bitboard occupied, Color c) const {
  return attackers_to(s, occupied, c, byTypeBB[JANGGI_CANNON]);
}

inline Bitboard Position::attackers_to_king(Square s, Color c) const {
  return attackers_to_king(s, byTypeBB[ALL_PIECES], c);
}

inline Bitboard Position::attackers_to_king(Square s, Bitboard occupied, Color c) const {
  return attackers_to_king(s, occupied, c, byTypeBB[JANGGI_CANNON]);
}

inline Bitboard Position::checkers() const {
  return st->checkersBB;
}

inline Bitboard Position::evasion_checkers() const {
  return st->evasionCheckersBB;
}

inline Bitboard Position::passive_blast_checkers(Color victim, Bitboard occupied) const {
  if (!var->blastPassiveTypes || !count<KING>(victim))
      return Bitboard(0);

  Square ksq = square<KING>(victim);
  if (blast_immune_bb() & square_bb(ksq))
      return Bitboard(0);

  Bitboard burners = Bitboard(0);
  for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
      if (var->blastPassiveTypes & piece_set(pt))
          burners |= pieces(~victim, pt);

  return blast_pattern(ksq) & burners & occupied;
}

inline Bitboard Position::blockers_for_king(Color c) const {
  return st->blockersForKing[c];
}

inline Bitboard Position::pinners(Color c) const {
  return st->pinners[c];
}

inline Bitboard Position::check_squares(PieceType pt) const {
  return st->checkSquares[pt];
}

inline bool Position::pawn_passed(Color c, Square s) const {
  return !(pieces(~c, PAWN) & passed_pawn_span(c, s));
}

inline int Position::pawns_on_same_color_squares(Color c, Square s) const {
  return popcount(pieces(c, PAWN) & ((DarkSquares & s) ? DarkSquares : ~DarkSquares));
}

inline Key Position::key() const {
  return st->rule50 < 14 ? st->key
                         : st->key ^ make_key((st->rule50 - 14) / 8);
}

inline Key Position::pawn_key() const {
  return st->pawnKey;
}

inline Score Position::psq_score() const {
  return psq;
}

inline Value Position::non_pawn_material(Color c) const {
  return st->nonPawnMaterial[c];
}

inline Value Position::non_pawn_material() const {
  return non_pawn_material(WHITE) + non_pawn_material(BLACK);
}

inline int Position::game_ply() const {
  return gamePly;
}

inline int Position::board_honor_counting_ply(int countStarted) const {
  return countStarted == 0 ?
      st->countingPly :
      countStarted < 0 ? 0 : std::max(1 + gamePly - countStarted, 0);
}

inline bool Position::board_honor_counting_shorter(int countStarted) const {
  return counting_rule() == CAMBODIAN_COUNTING && 126 - board_honor_counting_ply(countStarted) < st->countingLimit - st->countingPly;
}

inline int Position::counting_limit(int countStarted) const {
  return board_honor_counting_shorter(countStarted) ? 126 : st->countingLimit;
}

inline int Position::counting_ply(int countStarted) const {
  return !count<PAWN>() && (count<ALL_PIECES>(WHITE) <= 1 || count<ALL_PIECES>(BLACK) <= 1) && !board_honor_counting_shorter(countStarted) ?
      st->countingPly :
      board_honor_counting_ply(countStarted);
}

inline int Position::rule50_count() const {
  return st->rule50;
}

inline bool Position::opposite_bishops() const {
  return   count<BISHOP>(WHITE) == 1
        && count<BISHOP>(BLACK) == 1
        && opposite_colors(square<BISHOP>(WHITE), square<BISHOP>(BLACK));
}

inline bool Position::is_promoted(Square s) const {
  return promotedPieces & s;
}

inline bool Position::is_chess960() const {
  return chess960;
}

inline bool Position::capture_or_promotion(Move m) const {
  assert(is_ok(m));
  // Two-leg promotions are tactical like pawn promotions. PIECE_PROMOTION
  // deliberately stays non-tactical, as before.
  return is_promotion_move(m) || is_two_leg_promotion(m) || capture(m);
}
inline Position::HopperMoveDetails Position::resolve_hopper_move_details(Square from, Square to, Bitboard occupied) const {
  assert(is_ok(from));
  assert(is_ok(to));
  HopperMoveDetails details = { SQ_NONE, 0, false };

  Piece mover = piece_on(from);
  if (mover == NO_PIECE || (occupied & square_bb(to)))
      return details;

  PieceType pt = type_of(mover);
  PieceType movePt = effective_piece_type(pt);
  const PieceInfo* pi = pieceMap.get(movePt);
  Color us = color_of(mover);

  if (pi->has_universal_hopper())
  {
      const bool usesGenericPawnLikeInitialMoveHelper =
             movePt == PAWN || (pawn_like_types(us) & piece_set(movePt));
      const Bitboard initialMoveRegion = usesGenericPawnLikeInitialMoveHelper
                                       ? double_step_region(us, movePt)
                                       : var->doubleStepRegion.get(us).explicitBoardOfPiece(piece_to_char()[movePt]);
      bool isInitial = (initialMoveRegion & from)
                    && ((initialMoveRegion == AllSquares) || (not_moved_pieces(us) & from));

      for (int initialPhase : {0, 1})
      {
          if (initialPhase == 1 && !isInitial) continue;
          
          for (const auto& it : pi->universalHopper[initialPhase][MODALITY_CAPTURE])
          {
              Direction dir = (us == WHITE ? it.first : -it.first);
              const PieceInfo::HopperProfile& profile = it.second;
              if (profile.captureMode == PieceInfo::CAPTURE_DEST) continue;

              int hurdlesHit = 0;
              int dist = 0;
              int distToFirstHurdle = 0;
              int distFromLastHurdle = 0;
              Square firstHurdleSq = SQ_NONE;
              Square lastHurdleSq = SQ_NONE;
              bool firstHurdleFriendly = false;
              bool lastHurdleFriendly = false;
              Square s = from;
              const bool wrapFile = wraps_files();
              const bool wrapRank = wraps_ranks();
              const bool wraps = topology_wraps();
              auto [dr, df] = decode_direction(dir);
              bool invalidProfile = false;
              auto resolved_piece = [&](Square sq) {
                  if (sq == from) return NO_PIECE;
                  return piece_at(sq, occupied);
              };

              const int maxRaySteps = SQUARE_NB - 1;
              for (int rayStep = 0; rayStep < maxRaySteps; ++rayStep)
              {
                  Square next = SQ_NONE;
                  if (wraps)
                  {
                      if (!wrapped_destination_square(s, df, dr, max_file(), max_rank(), wrapFile, wrapRank, next))
                          break;
                      if (next == from)
                          break;
                  }
                  else
                  {
                      next = s + dir;
                      if (!is_ok(next))
                          break;
                      if (int(file_of(next)) - int(file_of(s)) != df
                          || int(rank_of(next)) - int(rank_of(s)) != dr)
                          break;
                  }
                  s = next;
                  dist++;

                  HopperSquareProps props = get_hopper_square_props(s, occupied, us, resolved_piece(s));

                  if (props.isOccupied || props.isWall || props.isDead)
                  {
                      if (((profile.transparentSpecialTypes & props.special) != 0) || bool(profile.transparentPieceTypes & props.pcSet))
                      {
                          distFromLastHurdle++;
                      }
                      else if (((profile.hurdleSpecialTypes & props.special) != 0) || bool(profile.hurdlePieceTypes & props.pcSet))
                      {
                              if (profile.captureMode == PieceInfo::CAPTURE_LOCUST_ALL
                                  && props.isFriendly
                                  && !self_capture(movePt))
                              {
                                  invalidProfile = true;
                                  break;
                              }
                              hurdlesHit++;
                              if (hurdlesHit == 1) { distToFirstHurdle = dist; firstHurdleSq = s; }
                              lastHurdleSq = s;
                              lastHurdleFriendly = props.isFriendly;
                              if (hurdlesHit == 1)
                                  firstHurdleFriendly = props.isFriendly;
                              distFromLastHurdle = 0;
                              if (hurdlesHit > profile.hurdlesMax) break;
                              if (s != to) continue;
                      }
                      else break; // Blocked
                  }
                  else distFromLastHurdle++;

                  if (s == to)
                  {
                      if (profile.equiRule == PieceInfo::EQUI_STOPPER)
                      {
                          // Look ahead to find the hurdle
                          Square hurdleScan = to;
                          int hurdlesInScan = 0;
                          for (int j = 0; j < dist; ++j) // Hurdle is at 2*dist, so dist more steps
                          {
                              Square hnext = SQ_NONE;
                              if (wraps)
                              {
                                  if (!wrapped_destination_square(hurdleScan, df, dr, max_file(), max_rank(), wrapFile, wrapRank, hnext))
                                      break;
                                  if (hnext == to)
                                      break;
                              }
                              else
                              {
                                  hnext = hurdleScan + dir;
                                  if (!is_ok(hnext))
                                      break;
                                  if (int(file_of(hnext)) - int(file_of(hurdleScan)) != df
                                      || int(rank_of(hnext)) - int(rank_of(hurdleScan)) != dr)
                                      break;
                              }
                              hurdleScan = hnext;

                              HopperSquareProps hprops = get_hopper_square_props(hurdleScan, occupied, us, resolved_piece(hurdleScan));

                              if (hprops.isOccupied || hprops.isWall || hprops.isDead)
                              {
                                  if (((profile.transparentSpecialTypes & hprops.special) != 0) || bool(profile.transparentPieceTypes & hprops.pcSet))
                                  {
                                      distFromLastHurdle++;
                                      continue;
                                  }
                                  if (((profile.hurdleSpecialTypes & hprops.special) != 0) || bool(profile.hurdlePieceTypes & hprops.pcSet))
                                  {
                                      if (hprops.isFriendly && !self_capture(movePt))
                                      {
                                          invalidProfile = true;
                                          break;
                                      }
                                      hurdlesInScan++;
                                      distFromLastHurdle = 0;
                                      // Check if this hurdle hit matches our requirements
                                      int totalHurdles = hurdlesHit + hurdlesInScan;
                                      const int hurdleDistance = dist + j + 1;
                                      if (j == dist - 1
                                          && totalHurdles >= profile.hurdlesMin && totalHurdles <= profile.hurdlesMax
                                          && hurdleDistance >= profile.preMin && hurdleDistance <= profile.preMax)
                                      {
                                          details.primaryCaptureSq = hurdleScan;
                                          details.isValid = true;
                                          goto populate_locust_mask;
                                      }
                                      continue;
                                  }
                                  break;
                              }
                              else distFromLastHurdle++;
                          }
                          if (invalidProfile)
                              break;
                      }
                      else if (is_valid_hopper_destination(profile, hurdlesHit, distToFirstHurdle, distFromLastHurdle))
                      {
                          Square primary = SQ_NONE;
                          if (profile.captureMode == PieceInfo::CAPTURE_LOCUST_LAST)
                          {
                              if (lastHurdleSq != SQ_NONE
                                  && lastHurdleFriendly
                                  && !self_capture(movePt))
                                  primary = SQ_NONE;
                              else
                                  primary = lastHurdleSq;
                          }
                          else
                          {
                              if (firstHurdleSq != SQ_NONE
                                  && firstHurdleFriendly
                                  && !self_capture(movePt))
                                  primary = SQ_NONE;
                              else
                                  primary = firstHurdleSq;
                          }
                          
                          if (primary != SQ_NONE) {
                              details.primaryCaptureSq = primary;
                              details.isValid = true;
                              goto populate_locust_mask;
                          }
                      }
                      break;
                  }
              }
              if (invalidProfile)
                  continue;

              continue;

          populate_locust_mask:
              if (profile.captureMode == PieceInfo::CAPTURE_LOCUST_ALL)
              {
                  int limit = (profile.equiRule == PieceInfo::EQUI_STOPPER) ? (2 * dist) : dist;
                  Square cur = from;
                  for (int i = 0; i < limit; ++i)
                  {
                      Square next = SQ_NONE;
                      if (wraps)
                          wrapped_destination_square(cur, df, dr, max_file(), max_rank(), wrapFile, wrapRank, next);
                      else
                          next = cur + dir;
                      
                      cur = next;
                      if (cur == details.primaryCaptureSq) continue;
                      
                      Bitboard sBB = square_bb(cur);
                      bool isOccupied = (occupied & sBB);
                      bool isWall = (st->wallSquares & sBB);
                      bool isDead = (st->deadSquares & sBB)
                                  || (simulatedInfo && (simulatedInfo->addedDeadSquares & sBB));
                      if (!isOccupied && !isWall && !isDead) continue;
                      
                      Piece hurdlePc = cur == to ? mover : piece_at(cur, occupied);
                      PieceType hurdlePt = type_of(hurdlePc);
                      PieceSet pcSet = (hurdlePt == NO_PIECE_TYPE || !isOccupied) ? NO_PIECE_SET : piece_set(hurdlePt);
                      
                      bool isFriendly = isOccupied && hurdlePc != NO_PIECE && (color_of(hurdlePc) == us);
                      bool isEnemy = isOccupied && hurdlePc != NO_PIECE && !isFriendly;
                      
                      uint8_t special = (isEnemy ? PieceInfo::HopperProfile::ENEMY : 0)
                                      | (isFriendly ? PieceInfo::HopperProfile::FRIENDLY : 0)
                                      | (isWall ? PieceInfo::HopperProfile::WALL : 0)
                                      | (isDead ? PieceInfo::HopperProfile::DEAD : 0);
                      
                      if (((profile.transparentSpecialTypes & special) != 0) || bool(profile.transparentPieceTypes & pcSet))
                          continue;
                      
                      if (((profile.hurdleSpecialTypes & special) != 0) || bool(profile.hurdlePieceTypes & pcSet))
                      {
                          if (isOccupied && !isWall && !isDead && hurdlePc != NO_PIECE)
                              details.locustAllMask |= cur;
                      }
                  }
              }
              return details;
          }
      }
  }
  return details;
}

inline Square Position::jump_capture_square(Square from, Square to, Bitboard occupied) const {
  HopperMoveDetails details = resolve_hopper_move_details(from, to, occupied);
  Bitboard captureMask = capture_mask_from_hopper_details(details, occupied);
  if (details.primaryCaptureSq != SQ_NONE && !(captureMask & details.primaryCaptureSq))
      details.primaryCaptureSq = captureMask ? lsb(captureMask) : SQ_NONE;
  return details.primaryCaptureSq;
}

inline Square Position::jump_capture_square(Square from, Square to) const {
  return jump_capture_info(from, to).primaryCaptureSq;
}

inline Bitboard Position::capture_mask_from_hopper_details(const HopperMoveDetails& details,
                                                           Bitboard occupied) const {
  Bitboard mask = details.locustAllMask;
  if (details.primaryCaptureSq != SQ_NONE
      && (occupied & square_bb(details.primaryCaptureSq))
      && !(st->wallSquares & square_bb(details.primaryCaptureSq))
      && !(st->deadSquares & square_bb(details.primaryCaptureSq))
      && !(simulatedInfo && (simulatedInfo->addedDeadSquares
                             & square_bb(details.primaryCaptureSq))))
      mask |= square_bb(details.primaryCaptureSq);
  return mask;
}

inline Bitboard Position::jump_capture_mask(Square from, Square to, Bitboard occupied) const {
  HopperMoveDetails details = resolve_hopper_move_details(from, to, occupied);
  return capture_mask_from_hopper_details(details, occupied);
}

inline Bitboard Position::jump_capture_mask(Square from, Square to) const {
  return jump_capture_info(from, to).captureMask;
}

inline Position::JumpCaptureInfo Position::jump_capture_info(Square from, Square to) const {
  Bitboard occupied = byTypeBB[ALL_PIECES];
  if (const SpellContext* spellCtx = current_spell_context();
      spellCtx && color_of(piece_on(from)) == sideToMove)
      occupied &= ~spellCtx->jumpRemoved;
  HopperMoveDetails details = resolve_hopper_move_details(from, to, occupied);
  Bitboard captureMask = capture_mask_from_hopper_details(details, occupied);
  if (details.primaryCaptureSq != SQ_NONE && !(captureMask & details.primaryCaptureSq))
      details.primaryCaptureSq = captureMask ? lsb(captureMask) : SQ_NONE;
  return {details.primaryCaptureSq,
          captureMask};
}

inline Bitboard Position::universal_hopper_potential_bb(PieceType pt, Square s) const {
    PieceType movePt = effective_piece_type(pt);
    const PieceInfo* pi = pieceMap.get(movePt);
    Bitboard b = 0;
    Color us = color_of(piece_on(s));

    const bool usesGenericPawnLikeInitialMoveHelper =
           movePt == PAWN || (pawn_like_types(us) & piece_set(movePt));
    const Bitboard initialMoveRegion = usesGenericPawnLikeInitialMoveHelper
                                     ? double_step_region(us, movePt)
                                     : var->doubleStepRegion.get(us).explicitBoardOfPiece(piece_to_char()[movePt]);
    bool isInitial = (initialMoveRegion & s)
                  && ((initialMoveRegion == AllSquares) || (not_moved_pieces(us) & s));

    auto advance = [&](Square current, Direction dir, int stepR, int stepF, Square& next) -> bool {
        if (topology_wraps())
            return wrapped_destination_square(current, stepF, stepR, max_file(), max_rank(), wraps_files(), wraps_ranks(), next);

        next = current + dir;
        if (!is_ok(next))
            return false;
        return int(file_of(next)) - int(file_of(current)) == stepF
            && int(rank_of(next)) - int(rank_of(current)) == stepR;
    };

    for (int initial = 0; initial < 2; ++initial) {
        if (initial == 1 && !isInitial) continue;
        for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality) {
            for (const auto& it : pi->universalHopper[initial][modality]) {
                Direction dir = (us == WHITE ? it.first : -it.first);
                auto [dr, df] = decode_direction(dir);
                Square current = s;
                const int maxRaySteps = SQUARE_NB - 1;
                for (int i = 0; i < maxRaySteps; ++i) {
                    Square next;
                    if (!advance(current, dir, dr, df, next) || next == s)
                        break;
                    current = next;
                    b |= current;
                }
            }
        }
    }
    return b;
}

inline bool Position::is_jump_capture(Move m) const {
  assert(is_ok(m));
  return (type_of(m) == NORMAL || is_promotion_move(m)) && jump_capture_square(from_sq(m), to_sq(m)) != SQ_NONE;
}

inline bool Position::capture(Move m) const {
  assert(is_ok(m));
  if (type_of(m) == EN_PASSANT)
      return true;
  if (is_two_leg(m))
      return bool(resolve_two_leg_move(m).captures);
  if (type_of(m) == PULL || type_of(m) == SWAP || is_stack_move(m)
      || is_unstack_move(m) || is_laser_fire(m))
      return false;
  if (type_of(m) == CASTLING || from_sq(m) == to_sq(m))
      return false;

  PushInfo pushInfo;
  if (analyze_push(m, pushInfo))
      return pushInfo.captures;

  if (type_of(m) == NORMAL || is_promotion_move(m))
  {
      Piece mover = moved_piece(m);
      if (mover != NO_PIECE)
      {
          PieceType pt = type_of(mover);
          PieceType movePt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(movePt);
          if (pi->has_universal_hopper())
          {
              if (jump_capture_square(from_sq(m), to_sq(m)) != SQ_NONE)
                  return true;
          }
      }
  }

  Square to = to_sq(m);
  return !empty(to) || bool(st->deadSquares & to);
}

inline Square Position::capture_square(Square to) const {
  assert(is_ok(to));
  // The capture square of en passant is either the marked ep piece or the closest piece behind the target square
  Bitboard customEp = ep_squares() & pieces();
  if (customEp && !(potions_enabled() && (customEp & pieces(~sideToMove))))
  {
      // For longer custom en passant paths, we take the frontmost piece
      return sideToMove == WHITE ? lsb(customEp) : msb(customEp);
  }
  else
  {
      if (topology_wraps())
      {
          Square s = to;
          int backwardDr = sideToMove == WHITE ? -1 : 1;
          for (int i = 0; i < ranks(); ++i)
          {
              Square next;
              if (!wrapped_destination_square(s, 0, backwardDr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next))
                  break;
              s = next;
              if (pieces(~sideToMove) & s)
                  return s;
          }
      }
      // The capture square of normal en passant is the closest piece behind the target square
      Bitboard epCandidates = pieces(~sideToMove) & forward_file_bb(~sideToMove, to);
      if (!epCandidates)
          return SQ_NONE;
      return sideToMove == WHITE ? msb(epCandidates) : lsb(epCandidates);
  }
}

inline Square Position::capture_square(Move m) const {
  Square to = to_sq(m);
  if (type_of(m) == EN_PASSANT)
      return capture_square(to);
  if (is_two_leg(m))
  {
      detail::TwoLegPath info = resolve_two_leg_move(m);
      return info.primary_capture(from_sq(m));
  }
  if (is_jump_capture(m))
      return jump_capture_square(from_sq(m), to);

  PushInfo pushInfo;
  if (analyze_push(m, pushInfo))
      return pushInfo.captures ? pushInfo.tail : SQ_NONE;

  return to;
}

inline Bitboard Position::capture_squares(Move m) const {
  if (is_two_leg(m))
      return resolve_two_leg_move(m).captures;
  if (!capture(m))
      return Bitboard(0);
  // Multi-victim locust ordering is out of scope for the two-leg change;
  // keep pre-existing single-victim search semantics for jump captures.
  Square cs = capture_square(m);
  return is_ok(cs) ? square_bb(cs) : Bitboard(0);
}

inline Bitboard Position::capture_squares_unchecked(Move m) const {
  if (!is_two_leg(m))
      return capture_squares(m);

  const Square from = from_sq(m);
  const Square via = via_sq(m);
  const Square to = to_sq(m);
  const Bitboard enemy = pieces(~sideToMove);
  Bitboard captures = 0;

  // Hook paths never capture on the bend (a first-leg capture blocks the
  // turn); only two-step paths can capture via. Checking the move kind
  // keeps recapture matching and ordering precise for generated moves.
  if (!is_hook(m) && via != from && (enemy & via))
      captures |= square_bb(via);
  if (to != from && to != via && (enemy & to))
      captures |= square_bb(to);

  return captures;
}

inline bool Position::matches_recapture_square(Move m, Square s) const {
  return to_sq(m) == s || (is_two_leg(m) && (capture_squares_unchecked(m) & s));
}

inline Position::PromotionStatus Position::move_promotion_status(Piece mover, Square from, Square to,
                                                                  bool isCapture) const {
  PromotionStatus status;
  if (mover == NO_PIECE)
      return status;
  Color us = color_of(mover);
  PieceType pt = type_of(mover);
  Bitboard mandatoryZone = mandatory_promotion_zone(mover);
  status.mandatory = bool((mandatoryZone & to) && !(mandatoryZone & from));
  PieceType promoTo = promoted_piece_type(pt);
  if (promoTo == NO_PIECE_TYPE || is_promoted(from))
      return status;
  if (!two_leg_promotion_zone(us, pt, from, to) || !promotion_allowed(us, promoTo))
      return status;
  if (var->promotionDeclineRule)
  {
      Bitboard zone = promotion_zone(us, pt);
      bool inFrom = bool(zone & from);
      bool inTo = bool(zone & to);
      bool entered = !inFrom && inTo;
      // Chu/Dai: after declining on entry, a capture starting in-zone
      // re-offers promotion even when the move leaves the zone.
      bool deferredCapture = inFrom && isCapture && bool(st->promotionDeferred & from);
      // Configured piece types can get a final non-capture opportunity.
      bool lastRankRetry = !isCapture && bool(st->promotionDeferred & from)
                        && (var->promotionDeclineFinalRankRetryTypes & piece_set(pt))
                        && ((us == WHITE && rank_of(to) == max_rank())
                            || (us == BLACK && rank_of(to) == RANK_1));
      if (!entered && !deferredCapture && !lastRankRetry)
          return status;
  }
  if (piece_promotion_on_capture() && !isCapture)
      return status;
  status.allowed = true;
  return status;
}

inline bool Position::two_leg_promotion_zone(Color c, PieceType pt, Square from, Square to) const {
  Bitboard pz = promotion_zone(c, pt);
  return pz & (from | to);
}

inline bool Position::paired_drop(Move m) const {
  return type_of(m) == DROP2 || (is_gating(m) && (symmetric_drop_types() & dropped_piece_type(m)));
}

inline Square Position::secondary_drop_square(Move m) const {
  return paired_drop(m) ? (type_of(m) == DROP2 ? from_sq(m) : mirrored_pair_drop_square(gating_square(m))) : SQ_NONE;
}

inline Square Position::mirrored_pair_drop_square(Square s) const {
  int f = int(file_of(s));
  int files = int(max_file()) + 1;
  int mirrored = files - 1 - f;

  if ((files & 1) && mirrored == f)
      mirrored = std::min(files - 1, f + 1);

  return make_square(File(mirrored), rank_of(s));
}

inline bool Position::virtual_drop(Move m) const {
  assert(is_ok(m));
  return is_drop_move(m)
      && type_of(m) != DROP2
      && exchange_piece(m) == NO_PIECE_TYPE
      && !can_drop(side_to_move(), in_hand_piece_type(m));
}

inline Piece Position::captured_piece() const {
  if (st->captured.piece.piece != NO_PIECE)
      return st->captured.piece.piece;
  return is_two_leg(st->move) ? st->extraCaptured.piece.piece : NO_PIECE;
}

inline Bitboard Position::fog_area() const {
  Bitboard b = board_bb();
  // Our own pieces are visible
  Bitboard visible = pieces(sideToMove);
  // Squares where we can move to are visible as well
  for (const auto& m : MoveList<LEGAL>(*this))
  {
    Square to = to_sq(m);
    visible |= to;
  }
  // Everything else is invisible
  return ~visible & b;
}

inline Piece Position::captured_piece(Move m) const {
  if (!capture(m))
      return NO_PIECE;
  Square cs = capture_square(m);
  return is_ok(cs) ? piece_on(cs) : NO_PIECE;
}

inline Position::CaptureSummary Position::capture_summary(Move m) const {
  CaptureSummary out;
  auto points_for = [&](Piece captured) {
      if (!points_counting() || captured == NO_PIECE)
          return 0;
      int pts = var->piecePoints[type_of(captured)];
      int signedPts = 0;
      switch (points_rule_captures())
      {
          case POINTS_US:        signedPts =  pts; break;
          case POINTS_THEM:      signedPts = -pts; break;
          case POINTS_OWNER:     signedPts =  color_of(captured) == side_to_move() ? pts : -pts; break;
          case POINTS_NON_OWNER: signedPts =  color_of(captured) == side_to_move() ? -pts : pts; break;
          case POINTS_NONE:      signedPts = 0; break;
      }
      if (points_goal() > 0)
      {
          if (points_goal_value() < VALUE_ZERO)
              signedPts = -signedPts;
          else if (points_goal_value() == VALUE_ZERO)
              signedPts = 0;
      }
      return signedPts;
  };
  if (!is_two_leg(m))
  {
      Piece captured = captured_piece(m);
      Piece victim = captured != NO_PIECE ? captured : piece_on(to_sq(m));
      out.value = int(PieceValue[MG][victim]);
      out.highestType = type_of(victim);
      out.points = points_for(captured);
      out.count = captured != NO_PIECE ? 1 : 0;
      return out;
  }
  out.highestType = NO_PIECE_TYPE;
  int best = 0;
  Bitboard caps = capture_squares_unchecked(m);
  while (caps)
  {
      Piece p = piece_on(pop_lsb(caps));
      if (p == NO_PIECE)
          continue;
      ++out.count;
      out.value += int(PieceValue[MG][p]);
      out.points += points_for(p);
      int v = int(PieceValue[MG][p]);
      if (v > best)
      {
          best = v;
          out.highestType = type_of(p);
      }
  }
  if (!out.count)
  {
      Piece fallback = piece_on(to_sq(m));
      out.highestType = type_of(fallback);
  }
  return out;
}

inline std::string Position::piece_to_partner() const {
  const ReversiblePieceOnSquare& cap = st->captured ? st->captured : st->extraCaptured;
  if (!cap.piece) return std::string();
  Color color = color_of(cap.piece.piece);
  Piece piece = cap.piece.promoted ?
      (cap.piece.unpromoted ? cap.piece.unpromoted : make_piece(color, main_promotion_pawn_type(color))) :
      cap.piece.piece;
  return piece_symbol(piece);
}

inline Thread* Position::this_thread() const {
  return thisThread;
}

inline void Position::put_piece(Piece pc, Square s, bool isPromoted, Piece unpromotedPc, bool markNotMoved) {

  set_orientation(s, 0);
  update_piece_state_key(s);
  board[s] = pc;
  byTypeBB[ALL_PIECES] |= byTypeBB[type_of(pc)] |= s;
  byColorBB[color_of(pc)] |= s;
  pieceCount[pc]++;
  pieceCount[make_piece(color_of(pc), ALL_PIECES)]++;
  psq += PSQT::psq[pc][s];
  if (isPromoted)
      promotedPieces |= s;
  unpromotedBoard[s] = unpromotedPc;
  if (extinction_must_appear() & piece_set(ALL_PIECES))
      st->extinctionSeen[color_of(pc)] |= piece_set(ALL_PIECES);
  if (extinction_must_appear() & piece_set(type_of(pc)))
      st->extinctionSeen[color_of(pc)] |= piece_set(type_of(pc));

  if (markNotMoved)
      this->st->not_moved_pieces[color_of(pc)] |= square_bb(s);
  update_piece_state_key(s);
}

inline void Position::remove_piece(Square s) {

  Piece pc = board[s];
  set_orientation(s, 0);
  update_piece_state_key(s);
  byTypeBB[ALL_PIECES] ^= s;
  byTypeBB[type_of(pc)] ^= s;
  byColorBB[color_of(pc)] ^= s;
  board[s] = NO_PIECE;
  pieceCount[pc]--;
  pieceCount[make_piece(color_of(pc), ALL_PIECES)]--;
  psq -= PSQT::psq[pc][s];
  promotedPieces -= s;
  unpromotedBoard[s] = NO_PIECE;

  //not-moved-piece bitboard must ensure that there is a piece
  this->st->not_moved_pieces[WHITE] &= (~square_bb(s));
  this->st->not_moved_pieces[BLACK] &= (~square_bb(s));
}

inline void Position::move_piece(Square from, Square to) {

  if (from == to) {
      this->st->not_moved_pieces[WHITE] &= (~square_bb(from));
      this->st->not_moved_pieces[BLACK] &= (~square_bb(from));
      return;
  }

  Piece pc = board[from];
  int orientation = orientation_on(from);
  update_piece_state_key(from);
  update_piece_state_key(to);
  Bitboard fromTo = square_bb(from) ^ to; // from == to needs to cancel out
  byTypeBB[ALL_PIECES] ^= fromTo;
  byTypeBB[type_of(pc)] ^= fromTo;
  byColorBB[color_of(pc)] ^= fromTo;
  board[from] = NO_PIECE;
  board[to] = pc;
  psq += PSQT::psq[pc][to] - PSQT::psq[pc][from];
  if (is_promoted(from))
      promotedPieces ^= fromTo;
  unpromotedBoard[to] = unpromotedBoard[from];
  unpromotedBoard[from] = NO_PIECE;
  update_piece_state_key(to);
  set_orientation(from, 0);
  set_orientation(to, orientation);

  //Once moved, no matter whether the piece is on original square or on destination square (including captures) or the color of the piece, it is no longer not-moved-piece
  this->st->not_moved_pieces[WHITE] &= (~(square_bb(from) | square_bb(to)));
  this->st->not_moved_pieces[BLACK] &= (~(square_bb(from) | square_bb(to)));
}

inline void Position::swap_piece(Square from, Square to) {
  Piece fromPc = piece_on(from);
  Piece toPc = piece_on(to);
  bool fromPromoted = is_promoted(from);
  bool toPromoted = is_promoted(to);
  Piece fromUnpromoted = fromPromoted ? unpromoted_piece_on(from) : NO_PIECE;
  Piece toUnpromoted = toPromoted ? unpromoted_piece_on(to) : NO_PIECE;
  int fromOrientation = orientation_on(from);
  int toOrientation = orientation_on(to);

  remove_piece(from);
  remove_piece(to);
  put_piece(toPc, from, toPromoted, toUnpromoted);
  put_piece(fromPc, to, fromPromoted, fromUnpromoted);
  set_orientation(from, toOrientation);
  set_orientation(to, fromOrientation);
}

inline void Position::set_orientation(Square s, int orientation) {
  assert(is_ok(s) && orientation >= 0 && orientation < 4);
  update_piece_state_key(s);
  st->orientationBB[0] = orientation & 1 ? st->orientationBB[0] | s
                                         : st->orientationBB[0] - s;
  st->orientationBB[1] = orientation & 2 ? st->orientationBB[1] | s
                                         : st->orientationBB[1] - s;
  update_piece_state_key(s);
}

inline StateInfo* Position::state() const {

  return st;
}

// Variant-specific

inline int Position::count_in_hand(PieceType pt) const {
  return pieceCountInHand[WHITE][pt] + pieceCountInHand[BLACK][pt];
}

inline int Position::count_in_hand(Color c, PieceType pt) const {
  return pieceCountInHand[c][pt];
}

inline int Position::count_with_hand(Color c, PieceType pt) const {
  return pieceCount[make_piece(c, pt)] + pieceCountInHand[c][pt];
}

inline int Position::count_in_prison(Color c, PieceType pt) const {
  return pieceCountInPrison[c][pt];
}

inline bool Position::prison_pawn_promotion() const {
  return var->prisonPawnPromotion;
}

inline bool Position::bikjang() const {
  return st->bikjang;
}

inline bool Position::allow_virtual_drop(Color c, PieceType pt) const {
  assert(two_boards());
  if (!virtual_drops())
      return false;
  if (var->virtualDropLimitEnabled)
      return pt != KING && var->virtualDropLimit[pt] > 0
          && count_in_hand(c, pt) >= -var->virtualDropLimit[pt];
  // Do we allow a virtual drop?
  return pt != KING && (   count_in_hand(c, PAWN) >= -(pt == PAWN)
                        && count_in_hand(c, KNIGHT) >= -(pt == PAWN)
                        && count_in_hand(c, BISHOP) >= -(pt == PAWN)
                        && count_in_hand(c, ROOK) >= 0
                        && count_in_hand(c, QUEEN) >= 0);
}

inline bool Position::virtual_drops() const {
  return var->virtualDrops;
}

inline Value Position::material_counting_result() const {
  auto weight_count = [this](PieceType pt, int v){ return v * (count(WHITE, pt) - count(BLACK, pt)); };
  int materialCount;
  Value result;
  switch (var->materialCounting)
  {
  case JANGGI_MATERIAL:
      materialCount =  weight_count(ROOK, 13)
                     + weight_count(JANGGI_CANNON, 7)
                     + weight_count(HORSE, 5)
                     + weight_count(JANGGI_ELEPHANT, 3)
                     + weight_count(WAZIR, 3)
                     + weight_count(SOLDIER, 2)
                     - 1;
      result = materialCount > 0 ? VALUE_COUNT_WIN : -VALUE_COUNT_WIN;
      break;
  case UNWEIGHTED_MATERIAL:
      if (var->materialCountingPieceTypes == NO_PIECE_SET || (var->materialCountingPieceTypes & ALL_PIECES))
          result =  count(WHITE, ALL_PIECES) > count(BLACK, ALL_PIECES) ?  VALUE_COUNT_WIN
                  : count(WHITE, ALL_PIECES) < count(BLACK, ALL_PIECES) ? -VALUE_COUNT_WIN
                                                                        :  VALUE_DRAW;
      else
      {
          int subsetCount = 0;
          for (PieceSet ps = var->materialCountingPieceTypes; ps; )
          {
              PieceType pt = pop_lsb(ps);
              subsetCount += count(WHITE, pt) - count(BLACK, pt);
          }
          result = subsetCount > 0 ? VALUE_COUNT_WIN
                 : subsetCount < 0 ? -VALUE_COUNT_WIN
                                   : VALUE_DRAW;
      }
      break;
  case WHITE_DRAW_ODDS:
      result = VALUE_COUNT_WIN;
      break;
  case BLACK_DRAW_ODDS:
      result = -VALUE_COUNT_WIN;
      break;
  case CONNECT_N_COUNT:
      materialCount = connect_line_count(WHITE) - connect_line_count(BLACK);
      result = materialCount > 0 ? VALUE_COUNT_WIN
             : materialCount < 0 ? -VALUE_COUNT_WIN
                                 : VALUE_DRAW;
      break;
  default:
      assert(false);
      result = VALUE_DRAW;
  }
  return sideToMove == WHITE ? result : -result;
}

inline int Position::connect_line_count(Color c) const {
  if (connect_n() == 0)
      return 0;

  Bitboard connectPieces = 0;
  for (PieceSet ps = connect_piece_types(); ps;) {
      PieceType pt = pop_lsb(ps);
      connectPieces |= pieces(c, pt);
  }

  int targetN = connect_n() == -1 ? popcount(connectPieces) : connect_n();
  if (targetN < 2)
      return 0;

  if (popcount(connectPieces) < targetN)
      return 0;

  int countLines = 0;
  if (!var->connectLines.empty())
  {
      for (const auto& line : var->connectLines)
      {
          if (line.size() != size_t(targetN))
              continue;
          bool complete = true;
          for (Square s : line)
          {
              if (!(connectPieces & square_bb(s)))
              {
                  complete = false;
                  break;
              }
          }
          countLines += complete;
      }
      return countLines;
  }

  if (topology_wraps())
  {
      auto wrapped_step = [&](Square cur, Direction d, Square& next) {
          auto [dr, df] = decode_direction(d);
          return wrapped_destination_square(cur, df, dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next);
      };

      for (Direction d : var->connectDirections)
      {
          auto has_predecessor = [&](Square s) {
              Square pred = SQ_NONE;
              auto [dr, df] = decode_direction(d);
              return wrapped_destination_square(s, -df, -dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), pred)
                  && (connectPieces & square_bb(pred));
          };

          Bitboard remaining = connectPieces;
          Bitboard starts = 0;
          Bitboard temp = connectPieces;
          while (temp)
          {
              Square s = pop_lsb(temp);
              if (!has_predecessor(s))
                  starts |= square_bb(s);
          }

          // 1. Process all open chains starting at the start squares
          while (starts)
          {
              Square s = pop_lsb(starts);
              Square cur = s;
              remaining &= ~square_bb(s);
              int L = 1;
              while (true)
              {
                  Square next = SQ_NONE;
                  if (!wrapped_step(cur, d, next) || next == s)
                      break;
                  if (!(connectPieces & square_bb(next)))
                      break;
                  cur = next;
                  remaining &= ~square_bb(next);
                  L++;
              }
              if (L >= targetN)
                  countLines += L - targetN + 1;
          }

          // 2. Process all closed loops
          while (remaining)
          {
              Square s = lsb(remaining);
              Square cur = s;
              remaining &= ~square_bb(s);
              int L = 1;
              while (true)
              {
                  Square next = SQ_NONE;
                  if (!wrapped_step(cur, d, next) || next == s)
                      break;
                  if (!(connectPieces & square_bb(next)))
                      break;
                  cur = next;
                  remaining &= ~square_bb(next);
                  L++;
              }
              if (L >= targetN)
                  countLines += L == targetN ? 1 : L;
          }
      }
  }
  else
  {
      for (Direction d : var->connectDirections)
      {
          Bitboard b = connectPieces;
          for (int i = 1; i < targetN && b; i++)
              b &= shift(d, b);
          countLines += popcount(b);
      }
  }
  return countLines;
}

inline void Position::add_to_hand(Piece pc) {
  if (variant()->freeDrops) return;
  pieceCountInHand[color_of(pc)][type_of(pc)]++;
  pieceCountInHand[color_of(pc)][ALL_PIECES]++;
  priorityDropCountInHand[color_of(pc)] += bool(var->isPriorityDrop & piece_set(type_of(pc)));
  psq += PSQT::psq[pc][SQ_NONE];
}

inline void Position::remove_from_hand(Piece pc) {
  if (variant()->freeDrops) return;
  pieceCountInHand[color_of(pc)][type_of(pc)]--;
  pieceCountInHand[color_of(pc)][ALL_PIECES]--;
  priorityDropCountInHand[color_of(pc)] -= bool(var->isPriorityDrop & piece_set(type_of(pc)));
  psq -= PSQT::psq[pc][SQ_NONE];
}

inline int Position::add_to_prison(Piece pc) {
  if (variant()->captureType != PRISON) return 0;
  Color prison = ~color_of(pc);
  int n = ++pieceCountInPrison[prison][type_of(pc)];
  pieceCountInPrison[prison][ALL_PIECES]++;
  return n;
}

inline int Position::remove_from_prison(Piece pc) {
  if (variant()->captureType != PRISON) return 0;
  Color prison = ~color_of(pc);
  int n = --pieceCountInPrison[prison][type_of(pc)];
  pieceCountInPrison[prison][ALL_PIECES]--;
  return n;
}

inline void Position::drop_piece(Piece pc_hand, Piece pc_drop, Square s, PieceType exchange) {
  assert(can_drop(color_of(pc_hand), type_of(pc_hand)) || var->twoBoards || exchange != NO_PIECE_TYPE);
  put_piece(pc_drop, s, pc_drop != pc_hand, pc_drop != pc_hand ? pc_hand : NO_PIECE);
  if (exchange) {
    Piece ex = make_piece(~sideToMove, exchange);
    add_to_hand(ex);
    remove_from_prison(ex);
    remove_from_prison(pc_hand);
  } else {
    if (!variant()->payPointsToDrop)
      remove_from_hand(pc_hand);
    virtualPieces += (pieceCountInHand[color_of(pc_hand)][type_of(pc_hand)] < 0);
  }
}

inline void Position::undrop_piece(Piece pc_hand, Square s, PieceType exchange) {
  remove_piece(s);
  board[s] = NO_PIECE;
  if (exchange) {
    Piece ex = make_piece(~sideToMove, exchange);
    remove_from_hand(ex);
    add_to_prison(ex);
    add_to_prison(pc_hand);
  } else {
    virtualPieces -= (pieceCountInHand[color_of(pc_hand)][type_of(pc_hand)] < 0);
    if (!variant()->payPointsToDrop)
      add_to_hand(pc_hand);
  }
  assert(can_drop(color_of(pc_hand), type_of(pc_hand)) || var->twoBoards || exchange != NO_PIECE_TYPE);
}

inline bool Position::can_drop(Color c, PieceType pt) const {
  if (pt == king_type() && king_type() != NO_PIECE_TYPE && count(c, king_type()) > 0)
      return false;

  if (variant()->freeDrops)
      return true;

  if (pt == ALL_PIECES)
      return count_in_hand(c, pt) > 0
          || (variant()->borrowOpponentDropsWhenEmpty
              && count_in_hand(c, ALL_PIECES) == 0
              && count_in_hand(~c, ALL_PIECES) > 0);

  Color handColor = drop_hand_color(c, pt);

  if (count_in_hand(handColor, pt) <= 0)
      return false;

  if (variant()->dropKingLast && pt == king_type())
      return count_in_hand(handColor, ALL_PIECES) <= count_in_hand(handColor, pt);

  return true;
}

inline bool Position::has_exchange() const {
  return count_in_prison(WHITE, ALL_PIECES) > 0 && count_in_prison(BLACK, ALL_PIECES) > 0;
}

inline PieceSet Position::rescueFor(PieceType pt) const {
  return var->hostageExchange[pt];
}

//Returns the pieces that are not moved (including newly added pieces during the game, i.e. DROPS) of a side
inline Bitboard Position::not_moved_pieces(Color c) const {
    return this->st->not_moved_pieces[c];
}

//Returns the places of wall squares
inline Bitboard Position::wall_squares() const {
    return this->st->wallSquares;
}

inline void Position::commit_piece(Piece pc, File fl){
    if (fl < FILE_A || fl > max_file())
        return;
    committedGates[color_of(pc)][fl] = type_of(pc);
}

inline PieceType Position::uncommit_piece(Color cl, File fl){
    if (fl < FILE_A || fl > max_file())
        return NO_PIECE_TYPE;
    PieceType committedPieceType = committedGates[cl][fl];
    committedGates[cl][fl] = NO_PIECE_TYPE;
    return committedPieceType;
}

inline PieceType Position::committed_piece_type(Color cl, File fl) const {
    if (fl < FILE_A || fl > max_file())
        return NO_PIECE_TYPE;
    return committedGates[cl][fl];
}

inline bool Position::has_committed_piece(Color cl, File fl) const {
    return committed_piece_type(cl,fl) > NO_PIECE_TYPE;
}

inline PieceType Position::drop_committed_piece(Color cl, File fl){
    if (fl < FILE_A || fl > max_file())
        return NO_PIECE_TYPE;
    if(has_committed_piece(cl, fl)){
        Square dropSquare = make_square(fl, (cl == WHITE)? RANK_1 : max_rank());
        PieceType committedPieceType = committedGates[cl][fl];
        put_piece(make_piece(cl, committedPieceType), dropSquare, false, NO_PIECE);
        uncommit_piece(cl, fl);
        return committedPieceType;
    }
    else return NO_PIECE_TYPE;
}

inline bool Position::gating_move_blocks_occupancy(Move m) const {
    if (!is_gating(m))
        return false;

    PieceType gt = gating_type(m);
    if (gt == NO_PIECE_TYPE)
        return true;

    for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
        if (potion_piece(static_cast<Variant::PotionType>(pt)) == gt)
            return false;

    return true;
}

} // namespace Stockfish

#endif // #ifndef POSITION_H_INCLUDED
