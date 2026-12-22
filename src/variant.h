/*
  Fairy-Stockfish, a UCI chess variant playing engine derived from Stockfish
  Copyright (C) 2018-2022 Fabian Fichter

  Fairy-Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Fairy-Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef VARIANT_H_INCLUDED
#define VARIANT_H_INCLUDED

#include <bitset>
#include <array>
#include <memory>
#include <set>
#include <map>
#include <vector>
#include <string>
#include <functional>
#include <sstream>
#include <iostream>

#include "types.h"
#include "bitboard.h"

namespace Stockfish {

/// Variant struct stores information needed to determine the rules of a variant.

constexpr int START_MULTIMOVES = 128;

struct DirectionPairSpec {
  uint64_t relative = 0;
  uint64_t byColor[COLOR_NB] = {};

  void conclude();
};

struct HookMoveSpec {
  DirectionPairSpec directions;
  int firstRange = 0;
  int secondRange = 0;
};

enum class ColorChangeTrigger {
  NEVER,
  ON_CAPTURE,
  ON_NON_CAPTURE,
  ALWAYS
};

enum class EnPassantPassedSquares {
  ALL,
  FIRST,
  LAST
};

enum class LibertyAction {
  NONE,
  REMOVE,
  FORBID
};

enum class TrapProtection {
  NONE,
  FRIENDLY_ORTHOGONAL
};

enum class CheckingRule {
  ALLOWED,
  FORBIDDEN,
  MATE_ONLY
};

enum class SeePruningPolicy : uint8_t {
  RELIABLE,
  MOVE_SENSITIVE,
  ALWAYS_UNRELIABLE
};

template <typename T>
struct ColorSetting {
private:
  T global;
  std::array<T, COLOR_NB> byColor;
  std::array<bool, COLOR_NB> byColorSet = {false, false};

public:
  constexpr ColorSetting() : global(), byColor{} {}
  constexpr ColorSetting(const T& value) : global(value), byColor{value, value} {}
  constexpr ColorSetting(const T& white, const T& black) : global(white), byColor{white, black}, byColorSet{true, true} {}

  constexpr const T& get(Color c) const {
    return byColorSet[c] ? byColor[c] : global;
  }

  constexpr const T& global_value() const {
    return global;
  }

  T& edit_color(Color c) {
    byColorSet[c] = true;
    return byColor[c];
  }

  const T& operator[](Color c) const {
    return get(c);
  }

  constexpr bool has_override(Color c) const {
    return byColorSet[c];
  }

  constexpr bool has_any_override() const {
    return byColorSet[WHITE] || byColorSet[BLACK];
  }

  void set_global(const T& value) {
    global = value;
    byColor[WHITE] = value;
    byColor[BLACK] = value;
    byColorSet[WHITE] = false;
    byColorSet[BLACK] = false;
  }

  void set_color(Color c, const T& value) {
    byColor[c] = value;
    byColorSet[c] = true;
  }

  ColorSetting& operator=(const T& value) {
    set_global(value);
    return *this;
  }
};

struct Variant {
  std::string name = "";
  std::string variantTemplate = "fairy";
  std::string pieceToCharTable = "-";
  int pocketSize = 0;
  Rank maxRank = RANK_8;
  File maxFile = FILE_H;
  bool hexBoard = false;
  bool cylindrical = false;
  bool toroidal = false;
  bool chess960 = false;
  bool twoBoards = false;
  int pieceValue[PHASE_NB][PIECE_TYPE_NB] = {};
  std::string customPiece[CUSTOM_PIECES_NB] = {};
  PieceSet pieceTypes = CHESS_PIECES;
  std::string pieceToChar =  " PNBRQ" + std::string(KING - QUEEN - 1, ' ') + "K" + std::string(PIECE_TYPE_NB - KING - 1, ' ')
                           + " pnbrq" + std::string(KING - QUEEN - 1, ' ') + "k" + std::string(PIECE_TYPE_NB - KING - 1, ' ');
  std::string pieceToCharSynonyms = std::string(PIECE_NB, ' ');
  std::vector<std::string> pieceToSymbol = std::vector<std::string>(PIECE_NB, "");
  std::vector<std::string> pieceToSymbolSynonyms = std::vector<std::string>(PIECE_NB, "");
  std::map<std::string, Piece> symbolToPiece;
  std::map<std::string, PieceType> symbolToPieceType;
  std::string startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
  Bitboard mobilityRegion[COLOR_NB][PIECE_TYPE_NB] = {};
  ColorSetting<PieceTypeBitboardGroup> promotionRegion = ColorSetting<PieceTypeBitboardGroup>(Rank8BB, Rank1BB);
  bool promotionDeclineRule = false;
  PieceSet promotionDeclineFinalRankRetryTypes = NO_PIECE_SET;
  ColorSetting<Bitboard> mandatoryPromotionRegion = ColorSetting<Bitboard>(Bitboard(0));
  ColorSetting<PieceType> mainPromotionPawnType = ColorSetting<PieceType>(PAWN);
  ColorSetting<PieceSet> promotionPawnTypes = ColorSetting<PieceSet>(piece_set(PAWN));
  ColorSetting<PieceSet> promotionPieceTypes = ColorSetting<PieceSet>(piece_set(QUEEN) | ROOK | BISHOP | KNIGHT);
  bool sittuyinPromotion = false;
  int promotionLimit[PIECE_TYPE_NB] = {}; // 0 means unlimited
  bool promotionSteal = false;
  bool promotionRequireInHand = false;
  bool promotionConsumeInHand = false;
  PieceType promotedPieceType[PIECE_TYPE_NB] = {};
  PieceType moveMorphPieceType[PIECE_TYPE_NB] = {};
  bool piecePromotionOnCapture = false;
  ColorSetting<bool> mandatoryPawnPromotion = ColorSetting<bool>(true);
  ColorSetting<bool> mandatoryPiecePromotion = ColorSetting<bool>(false);
  bool pieceDemotion = false;
  PieceType captureDemotedPieceType[PIECE_TYPE_NB] = {};
  bool captureDemotion = false;
  bool blastOnCapture = false;
  bool blastOnMove = false;
  bool blastOnSelfDestruct = false;
  bool captureMorph = false;
  bool rexExclusiveMorph = false;
  ColorChangeTrigger changingColorTrigger = ColorChangeTrigger::NEVER;
  PieceSet changingColorPieceTypes = NO_PIECE_SET;
  PieceSet selfDestructTypes = NO_PIECE_SET;
  ColorSetting<Bitboard> selfDestructRegion = ColorSetting<Bitboard>(AllSquares);
  GravityRule gravity = NO_GRAVITY;
  bool blastPromotion = false;
  std::string blastPattern = "";
  Bitboard blastPatternMask[SQUARE_NB] = {};
  bool blastPatternCenter = true;
  bool blastPatternHasNonCenter = true;
  bool blastDiagonals = true;
  bool blastCenter = true;
  bool blastOnCaptureMoverCenter = false;
  PieceSet blastPassiveTypes = NO_PIECE_SET;
  PieceSet blastImmuneTypes = NO_PIECE_SET;
  PieceSet mutuallyImmuneTypes = NO_PIECE_SET;
  PieceSet deathOnCaptureTypes = NO_PIECE_SET;
  PieceSet mutuallyHopIllegalTypes = NO_PIECE_SET;
  PieceSet captureForbidden[PIECE_TYPE_NB] = {};
  PieceSet captureForbiddenByColor[COLOR_NB][PIECE_TYPE_NB] = {};
  bool hasCaptureRestrictions = false;
  PieceSet captureForbiddenToKing = NO_PIECE_SET;
  PieceSet captureForbiddenToKingByColor[COLOR_NB] = {};
  PieceSet petrifyOnCaptureTypes = NO_PIECE_SET;
  bool petrifyOnCaptureSuppressTransfer = false;
  bool petrifyBlastPieces = false;
  int removeConnectN = 0;
  bool removeConnectNByType = false;
  // Number of full turns (each player makes this many moves) between
  // perimeter collapses. Zero disables crushing.
  int crushTurns = 0;
  // Maximum number of perimeter collapses per game. Zero means unlimited.
  int crushLimit = 0;
  bool surroundCaptureOpposite = false;
  int surroundCaptureCount = 1;
  bool surroundCaptureIntervene = false;
  bool surroundCaptureEdge = false;
  Bitboard surroundCaptureMaxRegion = 0;
  Bitboard surroundCaptureHostileRegion = 0;
  LibertyAction libertyCapture = LibertyAction::NONE;
  LibertyAction libertySelfCapture = LibertyAction::NONE;
  PieceSet freezePieceTypes = NO_PIECE_SET;
  PieceSet freezeImmunePieceTypes = NO_PIECE_SET;
  bool freezeDiagonals = true;
  bool freezeAttackedSquares = false;
  bool freezeSameType = false;
  TrapProtection trapProtection = TrapProtection::NONE;
  Bitboard trapRegion = 0;
  bool doubleStep = true;
  mutable bool useFastStandardPawnGenerator = true;
  ColorSetting<PieceTypeBitboardGroup> doubleStepRegion = ColorSetting<PieceTypeBitboardGroup>(Rank2BB, Rank7BB);
  ColorSetting<PieceTypeBitboardGroup> tripleStepRegion = ColorSetting<PieceTypeBitboardGroup>(Bitboard(0));
  ColorSetting<Bitboard> enPassantRegion = ColorSetting<Bitboard>(AllSquares, AllSquares);
  ColorSetting<PieceSet> enPassantTypes = ColorSetting<PieceSet>(piece_set(PAWN));
  EnPassantPassedSquares enPassantPassedSquares = EnPassantPassedSquares::ALL;
  bool castling = true;
  bool castlingDroppedPiece = false;
  bool castlingPromotedPiece = false;
  bool castlingIgnoreCheck = false;
  int castlingForbiddenPlies = 0;
  File castlingKingsideFile = FILE_G;
  File castlingQueensideFile = FILE_C;
  Rank castlingRank = RANK_1;
  File castlingKingFile = FILE_E;
  ColorSetting<PieceType> castlingKingPiece = ColorSetting<PieceType>(KING);
  File castlingRookKingsideFile = FILE_MAX; // only has to match if rook is not in corner in non-960 variants
  File castlingRookQueensideFile = FILE_A; // only has to match if rook is not in corner in non-960 variants
  ColorSetting<PieceSet> castlingRookPieces = ColorSetting<PieceSet>(piece_set(ROOK));
  bool oppositeCastling = false;
  PieceType kingType = KING;
  CheckingRule checking = CheckingRule::ALLOWED;
  bool allowChecks = false;
  bool royalPieceNoThroughCheck = false;
  bool checkedRoyalsIgnoreFreeze = false;
  ColorSetting<bool> dropChecks = ColorSetting<bool>(true);
  ColorSetting<bool> dropMates = ColorSetting<bool>(true);
  // Piece types that may not deliver checkmate by drop (generalizes the
  // legacy shogiPawnDropMateIllegal flag, folded into this set at parse).
  ColorSetting<PieceSet> dropNoCheckmate = ColorSetting<PieceSet>(NO_PIECE_SET);
  ColorSetting<bool> mustCapture = ColorSetting<bool>(false);
  ColorSetting<bool> mustCaptureEnPassant = ColorSetting<bool>(false);
  bool rifleCapture = false;
  int pushingStrength[PIECE_TYPE_NB] = {};
  bool hasPushing = false; // derived by conclude() from active piece types
  int pullingStrength[PIECE_TYPE_NB] = {};
  DirectionPairSpec twoStepMoves[PIECE_TYPE_NB] = {};
  // Color-independent: Black masks are the point reflection of White masks,
  // and reflection preserves membership, so both colors share one set.
  PieceSet twoStepPieceTypes = NO_PIECE_SET;
  PieceSet lionMoveTypes = NO_PIECE_SET;
  PieceSet lionInsignificantPieces = NO_PIECE_SET;
  bool lionCapturingRule = false;
  // Allow a non-Lion counter-strike when the target Lion is unprotected.
  bool lionCounterstrikeIfUnprotected = false;
  // Hook movers: two sliding legs with a bend (from -> bend -> to).
  // Bent-path only: straight movement belongs to the ordinary Betza rider.
  // At most one capture per move; a hook must stop on capture.
  HookMoveSpec hookMoves[PIECE_TYPE_NB] = {};
  PieceSet hookPieceTypes = NO_PIECE_SET;
  PieceSet adjacentSwapMoveTypes = NO_PIECE_SET;
  PieceSet adjacentSwapTargetTypes = ~NO_PIECE_SET;
  bool adjacentSwapFriendly = false;
  bool adjacentSwapDiagonal = false;
  bool adjacentSwapRequiresEmptyNeighbor = false;
  bool swapNoImmediateReturn = false;
  int swapForbiddenPlies = 0;
  PushFirstColor pushFirstColor = PUSH_THEM;
  PushRemoval pushingRemoves = PUSH_REMOVE_NONE;
  bool pushChainEnemyOnly = false;
  bool pushCaptureAgainstFriendlyBlocker = false;
  bool pushNoImmediateReturn = false;
  bool stepwisePushing = true;
  PieceSet edgeInsertTypes = NO_PIECE_SET;
  ColorSetting<Bitboard> edgeInsertRegion = ColorSetting<Bitboard>(Bitboard(0));
  bool edgeInsertOnly = false;
  bool edgeInsertOpponentEjectionLock = false;
  ColorSetting<bool> edgeInsertFromTop = ColorSetting<bool>(false);
  ColorSetting<bool> edgeInsertFromBottom = ColorSetting<bool>(false);
  ColorSetting<bool> edgeInsertFromLeft = ColorSetting<bool>(false);
  ColorSetting<bool> edgeInsertFromRight = ColorSetting<bool>(false);
  ColorSetting<bool> selfCapture = ColorSetting<bool>(false);
  ColorSetting<PieceSet> selfCaptureTypes = ColorSetting<PieceSet>(NO_PIECE_SET);
  // Automatic movement ("immortal snail"): the owner's every (autoMoveN+1)th
  // turn is a forced step of one of autoMoveTypes toward the nearest enemy
  // autoMoveTarget instead of a normal move. Movers must be king-shaped.
  // autoMoveN is 1..511 when enabled, and 0 when disabled.
  PieceType autoMoveTarget[PIECE_TYPE_NB] = {};
  PieceSet autoMoveTypes = NO_PIECE_SET;
  int autoMoveN = 0;
  // Blocked best step: sidestep to the next-best playable square (true), or
  // pass unless the best step itself is playable (false).
  bool autoMoveSidestep = true;
  bool blastOnSameTypeCapture = false;
  bool blastOrthogonals = true;
  ColorSetting<bool> mustDrop = ColorSetting<bool>(false);
  ColorSetting<PieceType> mustDropType = ColorSetting<PieceType>(ALL_PIECES);
  bool dropKingLast = false;
  bool openingSelfRemoval = false;
  bool openingSelfRemovalAdjacentToLast = false;
  ColorSetting<Bitboard> openingSelfRemovalRegion = ColorSetting<Bitboard>(AllSquares);
  bool openingSwapDrop = false;
  bool openingSwapMirrorMainDiagonal = false;
  PieceSet isPriorityDrop = NO_PIECE_SET;
  bool pieceDrops = false;
  bool borrowOpponentDropsWhenEmpty = false;
  bool virtualDrops = true;
  bool virtualDropLimitEnabled = false;
  int virtualDropLimit[PIECE_TYPE_NB] = {};
  bool dropLoop = false;
  CapturingRule captureType = MOVE_OUT;
  TransferSide captureToHandSide = TRANSFER_US;
  PieceSet captureToHandTypes = piece_set(ALL_PIECES);
  bool firstRankPawnDrops = false;
  bool promotionZonePawnDrops = false;
  EnclosingRule enclosingDrop = NO_ENCLOSING;
  Bitboard enclosingDropStart = 0;
  ColorSetting<PieceTypeBitboardGroup> dropRegion = ColorSetting<PieceTypeBitboardGroup>(AllSquares, AllSquares);
  bool sittuyinRookDrop = false;
  // Piece types restricted to opposite-color-square drops (generalizes the
  // legacy dropOppositeColoredBishop flag, folded into this set at parse).
  ColorSetting<PieceSet> dropOnOppositeColors = ColorSetting<PieceSet>(NO_PIECE_SET);
  bool dropPromoted = false;
  PieceSet dropPieceTypes[PIECE_TYPE_NB] = {};
  PieceSet symmetricDropTypes = NO_PIECE_SET;
  PieceSet captureDrops = NO_PIECE_SET;
  ColorSetting<PieceSet> dropNoDoubled = ColorSetting<PieceSet>(NO_PIECE_SET);
  ColorSetting<int> dropNoDoubledCount = ColorSetting<int>(1);
  PieceSet hostageExchange[PIECE_TYPE_NB] = {};
  bool prisonPawnPromotion = false;
  bool immobilityIllegal = false;
  bool gating = false;
  bool gatingFromHand = true;
  ColorSetting<std::array<PieceType, PIECE_TYPE_NB>> gatingPieceAfter = ColorSetting<std::array<PieceType, PIECE_TYPE_NB>>(std::array<PieceType, PIECE_TYPE_NB>{});
  PieceType firstMovePieceType[PIECE_TYPE_NB] = {};
  bool firstMoveLoseOnCheck = false;
  HoleRule holeRule = NO_HOLE;
  WallingRule wallingRule = NO_WALLING;
  ColorSetting<bool> wallingSide = ColorSetting<bool>(true);
  ColorSetting<Bitboard> wallingRegion = ColorSetting<Bitboard>(AllSquares, AllSquares);
  bool wallOrMove = false;
  Bitboard surroundClaimRegion = 0;
  PieceType surroundClaimPiece = NO_PIECE_TYPE;
  bool surroundClaimExtraTurn = false;
  bool seirawanGating = false;
  bool commitGates = false;
  PieceSet cloneMoveTypes = NO_PIECE_SET;
  bool forcedJumpContinuation = false;
  bool forcedJumpSameDirection = false;
  // Derived in conclude(): pseudo-legal jump continuations may differ from
  // legal ones (royal safety, evasion, pins, hop/capture bans, repetitions,
  // non-mate checks), so the continuation bit needs exact verification.
  // When false, the cheap pseudo-legal cache is exact by construction.
  bool jumpContinuationsNeedLegality = false;
  bool cambodianMoves = false;
  Bitboard diagonalLines = 0;
  ColorSetting<bool> pass = ColorSetting<bool>(false);
  ColorSetting<bool> passOnStalemate = ColorSetting<bool>(false);
  bool doublePassEndsGame = true;
  std::vector<int> multimoves = {};
  bool progressiveMultimove = false;
  bool laserGame = false;
  bool laserDiagonal = false;
  bool laserAutoFire = true;
  bool laserRotationPathFilter = false;
  bool laserFireAnyRotation = false;
  bool laserFireSelectedEmitter = false;
  bool laserRotationRequiresAction = false;
  int rotationDelta = 0;
  bool rotationTwoWay = false;
  uint8_t rotationAllowedOrientations[COLOR_NB][PIECE_TYPE_NB] = {};
  int laserEmitterOrientationOffset = 0;
  int laserPromotionOrientation[COLOR_NB][PIECE_TYPE_NB] = {};
  bool hasLaserPromotionOrientation[COLOR_NB][PIECE_TYPE_NB] = {};
  enum LaserOutcome : uint8_t {
      OUTCOME_DESTROY = 1,
      OUTCOME_ABSORB  = 2,
      OUTCOME_TRANSMIT = 3,
      OUTCOME_REFLECT_RIGHT = 4,
      OUTCOME_REFLECT_LEFT = 5,
      OUTCOME_REFLECT_BACK = 6,
      OUTCOME_SPLIT = 7,
      OUTCOME_EXIT_FACE = 8,
      OUTCOME_SPLIT_FORWARD_RIGHT = 9,
      OUTCOME_SPLIT_FORWARD_LEFT = 10,
      OUTCOME_EXIT_BACK_FACE = 11,
      OUTCOME_DESTROY_CONTINUE = 12,
      OUTCOME_PORTAL_IN = 13,
      OUTCOME_PORTAL_OUT = 14,
      OUTCOME_PORTAL_BIDIRECTIONAL = 15,
  };
  struct LaserOptics {
      LaserOutcome outcomes[4] = { OUTCOME_DESTROY, OUTCOME_DESTROY, OUTCOME_DESTROY, OUTCOME_DESTROY }; // Front, Right, Back, Left
  };
  LaserOptics pieceOptics[PIECE_TYPE_NB][4] = {};
  LaserOutcome laserPortalFallback = OUTCOME_DESTROY;
  std::vector<Square> staticEmitters[COLOR_NB] = {};
  std::vector<Direction> staticEmitterDirs[COLOR_NB] = {};
  PieceType emitterPieceType = NO_PIECE_TYPE;
  PieceSet orientedPieceTypes = NO_PIECE_SET;
  PieceType stackedPieceType[PIECE_TYPE_NB] = {};
  PieceType unstackedPieceType[PIECE_TYPE_NB] = {};
  PieceSet stackingPieceTypes = NO_PIECE_SET;
  PieceSet stackedPieceTypes = NO_PIECE_SET;
  int orientationCounts[PIECE_TYPE_NB] = {};
  bool rotateAfterMove = false;

  bool concluded = false;

  int orientation_count(PieceType pt) const {
      if (orientationCounts[pt] > 0)
          return orientationCounts[pt];
      return laserGame && is_oriented(pt) ? 4 : 0;
  }

  bool rotation_allowed(Color c, PieceType base, int current, int target, int count) const {
      if (base < NO_PIECE_TYPE || base >= PIECE_TYPE_NB || count <= 0 || count > 4
          || current < 0 || current >= count || target < 0 || target >= count)
          return false;
      if (target == current)
          return false;
      if (rotationAllowedOrientations[c][base]
          && !(rotationAllowedOrientations[c][base] & (1u << target)))
          return false;
      if (rotationDelta)
          return target == (current + rotationDelta) % count;
      return !rotationTwoWay || target == (current + 1) % count
          || target == (current + count - 1) % count;
  }

  bool is_oriented(PieceType pt) const {
      return bool(orientedPieceTypes & pt);
  }

  bool can_stack(PieceType pt) const {
      return pt > NO_PIECE_TYPE && pt < PIECE_TYPE_NB
          && stackedPieceType[pt] != NO_PIECE_TYPE;
  }

  bool can_unstack(PieceType pt) const {
      return pt > NO_PIECE_TYPE && pt < PIECE_TYPE_NB
          && unstackedPieceType[pt] != NO_PIECE_TYPE;
  }

  PieceType combined_piece_type(PieceType first, PieceType second) const {
      return first == second && can_stack(first) ? stackedPieceType[first] : NO_PIECE_TYPE;
  }


  bool multimoveCheck = true;
  bool multimoveCapture = true;
  bool makpongRule = false;
  bool flyingGeneral = false;
  bool diagonalGeneral = false;
  Rank soldierPromotionRank = RANK_1;
  EnclosingRule flipEnclosedPieces = NO_ENCLOSING;
  bool freeDrops = false;
  bool payPointsToDrop = false;
  bool passUntilSetup = false;

  enum PotionType : int {
      POTION_FREEZE,
      POTION_JUMP,
      POTION_TYPE_NB
  };

  bool potions = false;
  PieceType potionPiece[POTION_TYPE_NB] = {NO_PIECE_TYPE, NO_PIECE_TYPE};
  int potionCooldown[POTION_TYPE_NB] = {};
  bool potionDropOnOccupied = false;

  // game end
  ColorSetting<PieceSet> nMoveRuleTypes = ColorSetting<PieceSet>(piece_set(PAWN));
  int nMoveRule = 50;
  int nMoveRuleImmediate = 0;
  int nMoveHardLimitRule = 0;
  Value nMoveHardLimitRuleValue = VALUE_DRAW;
  int nFoldRule = 3;
  int nFoldRuleImmediate = 0;
  bool bareKingRule = false;
  PieceSet bareKingExemptTypes = NO_PIECE_SET;
  PieceSet bareKingDeadTypes = NO_PIECE_SET;
  ColorSetting<Value> nFoldValue = ColorSetting<Value>(VALUE_DRAW);



  bool nFoldValueAbsolute = false;
  bool perpetualCheckIllegal = false;
  bool moveRepetitionIllegal = false;
  int samePlayerBoardRepetitionIllegalAtN = 0;
  bool alternating2x2DropIllegal = false;
  bool pathwayDropRule = false;
  bool weakDiagonalConnect = false;
  bool reciprocalWeakConnectionDrop = false;
  bool weakCrosscutDropIllegal = false;
  bool weakConnectionNobiImpossible = false;
  ChasingRule chasingRule = NO_CHASING;
  ColorSetting<Value> stalemateValue = ColorSetting<Value>(VALUE_DRAW);
  bool stalematePieceCount = false; // multiply stalemate value by sign(count(~stm) - count(stm))
  ColorSetting<Value> checkmateValue = ColorSetting<Value>(-VALUE_MATE);
  bool shatarMateRule = false;
  bool bikjangRule = false;
  ColorSetting<Value> extinctionValue = ColorSetting<Value>(VALUE_NONE);
  Value extinctionSimulValue = VALUE_NONE;
  bool extinctionClaim = false;
  // Deprecated legacy switch kept for compatibility with existing configs.
  bool extinctionPseudoRoyal = false;
  PieceSet pseudoRoyalTypes = NO_PIECE_SET;
  int pseudoRoyalCount = 1;
  Value pseudoRoyalValue = VALUE_NONE;
  bool pseudoRoyalCaptureIllegal = false;
  PieceSet antiRoyalTypes = NO_PIECE_SET;
  int antiRoyalCount = 1;
  bool antiRoyalSelfCaptureOnly = false;
  bool antiRoyalKingMutuallyImmune = false;
  bool dupleCheck = false;
  ColorSetting<PieceSet> extinctionPieceTypes = ColorSetting<PieceSet>(NO_PIECE_SET);
  PieceSet extinctionMustAppear = NO_PIECE_SET;
  // Preserve upstream multi-type extinction definitions: all listed types must
  // be extinct unless a variant explicitly selects any-type semantics.
  ColorSetting<bool> extinctionAllPieceTypes = ColorSetting<bool>(true);
  ColorSetting<int> extinctionPieceCount = ColorSetting<int>(0);
  ColorSetting<int> extinctionOpponentPieceCount = ColorSetting<int>(0);
  int nonRoyalDrawThreshold = 0;
  ColorSetting<PieceSet> flagPieceTypes = ColorSetting<PieceSet>(piece_set(ALL_PIECES));
  ColorSetting<Bitboard> flagRegion = ColorSetting<Bitboard>(Bitboard(0));
  int flagPieceCount = 1;
  bool flagPieceBlockedWin = false;
  bool flagMove = false;
  bool flagPieceSafe = false;
  bool checkCounting = false;
  int connectN = 0;
  int connectNForfeit = 0;
  PieceSet connectPieceTypes = ~NO_PIECE_SET;
  bool connectGoalByType = false;
  ColorSetting<std::string> connectPieceGoal = ColorSetting<std::string>("");
  bool connectHorizontal = true;
  bool connectVertical = true;
  bool connectDiagonal = true;
  bool connectNorthEast = true;
  bool connectSouthEast = true;
  bool connect3D = false;
  bool connect4D = false;
  ColorSetting<Bitboard> connectRegion1 = ColorSetting<Bitboard>(Bitboard(0));
  ColorSetting<Bitboard> connectRegion2 = ColorSetting<Bitboard>(Bitboard(0));
  ColorSetting<Bitboard> connectRegion3 = ColorSetting<Bitboard>(Bitboard(0));
  int connectNxN = 0;
  int collinearN = 0;
  int connectGroup = 0;
  Value connectValue = VALUE_MATE;
  MaterialCounting materialCounting = NO_MATERIAL_COUNTING;
  PieceSet materialCountingPieceTypes = NO_PIECE_SET;
  bool adjudicateFullBoard = false;
  CountingRule countingRule = NO_COUNTING;
  CastlingRights castlingWins = NO_CASTLING;
  bool pointsCounting = false;
  PointsRule pointsRuleCaptures = POINTS_US;
  int piecePoints[PIECE_TYPE_NB] = {}; //for games of points, not evaluation
  Value pointsGoalValue = VALUE_MATE;
  Value pointsGoalSimulValueByMostPoints = VALUE_MATE;
  Value pointsGoalSimulValueByMover = VALUE_NONE;
  Value connectGoalSimulValueByMover = VALUE_NONE;
  int pointsGoal = 0;

  // Derived properties
  bool fastAttacks = true;
  bool fastAttacks2 = true;
  bool simpleLegality = false;
  bool simpleSimulationBase = false;
  std::array<bool, COLOR_NB> standardLazyEvaluation = {false, false};
  SeePruningPolicy seePruningPolicy = SeePruningPolicy::RELIABLE;
  bool hasMoveMorph = false;
  std::string nnueAlias = "";
  PieceType nnueKing = KING;
  int nnueDimensions = 0;
  int nnueWallIndexBase = -1;
  int nnuePointsIndexBase = -1;
  int nnuePointsScorePlanes = 0;
  int nnuePointsCheckPlanes = 0;
  int nnuePotionZoneIndexBase = -1;
  int nnuePotionCooldownIndexBase = -1;
  bool nnueUsePockets = false;
  bool hasConnectionAdjudication = false;
  // True when no rule can complete the opponent's connection on our move, so
  // only the mover's side is adjudicated. Both sides are still checked at the
  // initial position, which has no mover.
  bool connectionMoverOnly = false;
  // True when move generation can exceed DEFAULT_MOVE_BUFFER_CAPACITY or uses
  // multiplicative/wide-board rules that must use the growable MoveSink<true> path.
  bool checkedMoveBuffer = false;
  int pieceSquareIndex[COLOR_NB][PIECE_NB]{};
  int pieceHandIndex[COLOR_NB][PIECE_NB]{};
  int kingSquareIndex[SQUARE_NB]{};
  int nnueMaxPieces = 0;
  EndgameEval endgameEval = EG_EVAL_CHESS;
  bool shogiStylePromotions = false;
  std::vector<Direction> connectDirections;
  std::vector<std::vector<Square>> connectLines;
  std::vector<Bitboard> connectLineMasks;
  PieceSet connectPieceTypesTrimmed = ~NO_PIECE_SET;
  std::vector<PieceType> connectPieceGoalTypes[COLOR_NB];
  std::bitset<START_MULTIMOVES> multimovePass; // irregular pattern of multimove passes at game start
  int multimoveOffset = 0; // end of multimoveStart sequence
  int multimoveCycle = 0; // length in ply of both players once playing a multimove
  int multimoveCycleShift = 0; // phase shift in multimove cycle when switching color
  static bool is_piece_id_suffix(char c) {
      return c == '\'' || c == '"' || c == '!';
  }

  static bool is_piece_id_start(char c) {
      return std::isalpha(static_cast<unsigned char>(c));
  }

  static std::string normalize_piece_symbol(const std::string& token, Color c) {
      if (token.empty() || !is_piece_id_start(token[0]) || token.size() > 2)
          return "";

      std::string symbol(1, c == WHITE ? char(std::toupper(static_cast<unsigned char>(token[0])))
                                      : char(std::tolower(static_cast<unsigned char>(token[0]))));
      if (token.size() == 2)
      {
          if (!is_piece_id_suffix(token[1]))
              return "";
          symbol.push_back(token[1]);
      }
      return symbol;
  }

  void rebuild_piece_symbol_maps() {
      symbolToPiece.clear();
      symbolToPieceType.clear();
      for (Piece pc = W_PAWN; pc < PIECE_NB; ++pc)
      {
          if (pieceToSymbol[pc].empty() && pieceToChar[pc] != ' ')
              pieceToSymbol[pc] = std::string(1, pieceToChar[pc]);
          if (pieceToSymbolSynonyms[pc].empty() && pieceToCharSynonyms[pc] != ' ')
              pieceToSymbolSynonyms[pc] = std::string(1, pieceToCharSynonyms[pc]);
          if (!pieceToSymbol[pc].empty())
          {
              symbolToPiece[pieceToSymbol[pc]] = pc;
              std::string typeSymbol = pieceToSymbol[pc];
              typeSymbol[0] = char(std::toupper(static_cast<unsigned char>(typeSymbol[0])));
              symbolToPieceType[typeSymbol] = type_of(pc);
          }
          if (!pieceToSymbolSynonyms[pc].empty())
          {
              symbolToPiece[pieceToSymbolSynonyms[pc]] = pc;
              std::string typeSymbol = pieceToSymbolSynonyms[pc];
              typeSymbol[0] = char(std::toupper(static_cast<unsigned char>(typeSymbol[0])));
              symbolToPieceType[typeSymbol] = type_of(pc);
          }
      }
  }

  Piece piece_from_symbol(const std::string& token) const {
      auto it = symbolToPiece.find(token);
      return it == symbolToPiece.end() ? NO_PIECE : it->second;
  }

  PieceType piece_type_from_symbol(const std::string& token) const {
      if (token.empty())
          return NO_PIECE_TYPE;
      std::string typeToken = token;
      typeToken[0] = char(std::toupper(static_cast<unsigned char>(typeToken[0])));
      auto it = symbolToPieceType.find(typeToken);
      return it == symbolToPieceType.end() ? NO_PIECE_TYPE : it->second;
  }

  const std::string& piece_symbol(Piece pc) const {
      static const std::string empty;
      return pieceToSymbol[pc].empty() ? empty : pieceToSymbol[pc];
  }

  const std::string& piece_symbol_synonym(Piece pc) const {
      static const std::string empty;
      return pieceToSymbolSynonyms[pc].empty() ? empty : pieceToSymbolSynonyms[pc];
  }

  void add_piece(PieceType pt, const std::string& token, std::string betza = "", const std::string& token2 = "") {
      std::string whiteSymbol = normalize_piece_symbol(token, WHITE);
      std::string blackSymbol = normalize_piece_symbol(token, BLACK);
      std::string whiteSyn = normalize_piece_symbol(token2, WHITE);
      std::string blackSyn = normalize_piece_symbol(token2, BLACK);

      if (whiteSymbol.empty() || blackSymbol.empty())
      {
          remove_piece(pt);
          return;
      }

      auto remove_if_duplicate = [&](const std::string& symbol) {
          if (symbol.empty())
              return;
          for (Piece p = W_PAWN; p < PIECE_NB; ++p)
              if (type_of(p) != pt && (pieceToSymbol[p] == symbol || pieceToSymbolSynonyms[p] == symbol))
                  remove_piece(type_of(p));
      };

      remove_if_duplicate(whiteSymbol);
      remove_if_duplicate(blackSymbol);
      remove_if_duplicate(whiteSyn);
      remove_if_duplicate(blackSyn);

      pieceToChar[make_piece(WHITE, pt)] = whiteSymbol[0];
      pieceToChar[make_piece(BLACK, pt)] = blackSymbol[0];
      pieceToCharSynonyms[make_piece(WHITE, pt)] = whiteSyn.empty() ? ' ' : whiteSyn[0];
      pieceToCharSynonyms[make_piece(BLACK, pt)] = blackSyn.empty() ? ' ' : blackSyn[0];
      pieceToSymbol[make_piece(WHITE, pt)] = whiteSymbol;
      pieceToSymbol[make_piece(BLACK, pt)] = blackSymbol;
      pieceToSymbolSynonyms[make_piece(WHITE, pt)] = whiteSyn;
      pieceToSymbolSynonyms[make_piece(BLACK, pt)] = blackSyn;
      pieceTypes |= pt;
      if (is_custom(pt))
          customPiece[pt - CUSTOM_PIECES] = betza;
  }

  void add_piece(PieceType pt, char c, std::string betza = "", char c2 = ' ') {
      std::string token(1, c);
      std::string token2;
      if (c2 != ' ')
          token2 = std::string(1, c2);
      add_piece(pt, token, betza, token2);
  }

  void add_piece(PieceType pt, char c, char c2) {
      add_piece(pt, c, "", c2);
  }

  void remove_piece(PieceType pt) {
      pieceToChar[make_piece(WHITE, pt)] = ' ';
      pieceToChar[make_piece(BLACK, pt)] = ' ';
      pieceToCharSynonyms[make_piece(WHITE, pt)] = ' ';
      pieceToCharSynonyms[make_piece(BLACK, pt)] = ' ';
      pieceToSymbol[make_piece(WHITE, pt)].clear();
      pieceToSymbol[make_piece(BLACK, pt)].clear();
      pieceToSymbolSynonyms[make_piece(WHITE, pt)].clear();
      pieceToSymbolSynonyms[make_piece(BLACK, pt)].clear();
      pieceTypes &= ~piece_set(pt);
      if (is_custom(pt))
          customPiece[pt - CUSTOM_PIECES].clear();
      for (Color c : {WHITE, BLACK})
          enPassantTypes.edit_color(c) &= ~piece_set(pt);
      // erase from promotion types to ensure consistency
      promotionPieceTypes.edit_color(WHITE) &= ~piece_set(pt);
      promotionPieceTypes.edit_color(BLACK) &= ~piece_set(pt);
  }

  void reset_pieces() {
      pieceToChar = std::string(PIECE_NB, ' ');
      pieceToCharSynonyms = std::string(PIECE_NB, ' ');
      pieceToSymbol.assign(PIECE_NB, "");
      pieceToSymbolSynonyms.assign(PIECE_NB, "");
      symbolToPiece.clear();
      symbolToPieceType.clear();
      pieceTypes = NO_PIECE_SET;
      // clear promotion types to ensure consistency
      promotionPieceTypes.set_color(WHITE, NO_PIECE_SET);
      promotionPieceTypes.set_color(BLACK, NO_PIECE_SET);
  }

  // Reset values that always need to be redefined
  Variant* init() {
      nnueAlias = "";
      endgameEval = EG_EVAL_CHESS;
      gatingFromHand = true;
      extinctionMustAppear = NO_PIECE_SET;
      gatingPieceAfter.set_global(std::array<PieceType, PIECE_TYPE_NB>{});
      return this;
  }

  Variant* conclude();

  mutable std::shared_ptr<const MagicGeometry> magicGeometry = nullptr;
};

class VariantMap : public std::map<std::string, const Variant*> {
public:
  ~VariantMap() { clear_all(); }
  void init();
  template <bool DoCheck> void parse(std::string path);
  template <bool DoCheck> void parse_istream(std::istream& file);
  void set_verbose_load_warnings(bool verbose);
  void clear_all();
  std::vector<std::string> get_keys();
  const Variant* get(const std::string& name) const;
  bool has(const std::string& name) const;

private:
  bool verboseLoadWarnings = false;
  void add(std::string s, Variant* v);
};

extern VariantMap variants;

} // namespace Stockfish

#endif // #ifndef VARIANT_H_INCLUDED
