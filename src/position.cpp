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

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstddef> // For offsetof()
#include <cstring> // For std::memset, std::memcmp
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <vector>
#include <cstdlib>

#include "bitboard.h"
#include "misc.h"
#include "movegen.h"
#include "position.h"
#include "two_leg_impl.h"
#include "thread.h"
#include "tt.h"
#include "uci.h"
#include "syzygy/tbprobe.h"

using std::string;

namespace Stockfish {

namespace {
  thread_local SpellContext g_spellContext;
  thread_local bool g_hasSpellContext = false;
  Bitboard LaserRay[2][4][SQUARE_NB];
}

const SpellContext* current_spell_context() noexcept {
  return g_hasSpellContext ? &g_spellContext : nullptr;
}

void set_current_spell_context(const SpellContext* ctx) noexcept {
  if (ctx && ctx->active())
  {
      g_spellContext = *ctx;
      g_hasSpellContext = true;
  }
  else
      g_hasSpellContext = false;
}

namespace {

  Bitboard adjacent_squares(const Position& pos, Square sq, bool diagonal) {
      if (pos.is_hex_board())
      {
          // Hex cells have six adjacent cells. In this rectangular encoding,
          // they are the three axial directions and their inverses.
          constexpr int hexSteps[6][2] = {
              {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, 1}
          };
          Bitboard adjacent = 0;
          for (const auto& step : hexSteps)
          {
              int file = int(file_of(sq)) + step[0];
              int rank = int(rank_of(sq)) + step[1];
              if (file >= 0 && file <= int(pos.max_file())
                  && rank >= 0 && rank <= int(pos.max_rank()))
                  adjacent |= square_bb(make_square(File(file), Rank(rank)));
          }
          return adjacent & pos.board_bb();
      }

      if (!pos.topology_wraps())
          return (diagonal ? PseudoAttacks[WHITE][KING][sq] : PseudoAttacks[WHITE][WAZIR][sq])
               & pos.board_bb();

      Bitboard adjacent = 0;
      for (int dr = -1; dr <= 1; ++dr)
          for (int df = -1; df <= 1; ++df)
          {
              if ((!df && !dr) || (!diagonal && df && dr))
                  continue;
              Square next;
              if (wrapped_destination_square(sq, df, dr, pos.max_file(), pos.max_rank(),
                                             pos.wraps_files(), pos.wraps_ranks(), next))
                  if (next != sq)
                      adjacent |= square_bb(next);
          }
      return adjacent & pos.board_bb();
  }

  Bitboard compute_trap_removal_mask(const Position& pos, const Variant* var,
                                     const std::array<Bitboard, COLOR_NB>& colorOccupancy,
                                     Bitboard occupied) {
      if (!var->trapRegion)
          return Bitboard(0);

      Bitboard removal = var->trapRegion & occupied & (colorOccupancy[WHITE] | colorOccupancy[BLACK]);
      if (var->trapProtection == TrapProtection::FRIENDLY_ORTHOGONAL)
      {
          Bitboard candidates = removal;
          while (candidates)
          {
              Square sq = pop_lsb(candidates);
              Color c = (colorOccupancy[WHITE] & square_bb(sq)) ? WHITE : BLACK;
              if (adjacent_squares(pos, sq, false) & colorOccupancy[c])
                  removal &= ~square_bb(sq);
          }
      }
      return removal;
  }

  inline Variant::PotionType potion_type_from_piece(const Variant* var, PieceType pt) {
    if (!var || !var->potions)
        return static_cast<Variant::PotionType>(Variant::POTION_TYPE_NB);
    if (pt == NO_PIECE_TYPE)
        return static_cast<Variant::PotionType>(Variant::POTION_TYPE_NB);
    if (var->potionPiece[Variant::POTION_FREEZE] != NO_PIECE_TYPE
        && pt == var->potionPiece[Variant::POTION_FREEZE])
        return Variant::POTION_FREEZE;
    if (var->potionPiece[Variant::POTION_JUMP] != NO_PIECE_TYPE
        && pt == var->potionPiece[Variant::POTION_JUMP])
        return Variant::POTION_JUMP;
    return static_cast<Variant::PotionType>(Variant::POTION_TYPE_NB);
  }

  inline Piece reserve_transfer_piece(const Position& pos, Color capturer, Piece captured, bool capturedPromoted,
                                      Piece unpromotedCaptured, bool dropLoop, TransferSide transferSide,
                                      PieceType mainPromotionPawnType) {
    Color receiver = transferSide == TRANSFER_US        ? capturer
                   : transferSide == TRANSFER_THEM      ? ~capturer
                   : transferSide == TRANSFER_OWNER     ? color_of(captured)
                                                        : ~color_of(captured);
    if (pos.capture_demotion())
    {
        PieceType demoted = pos.capture_demoted_piece_type(type_of(captured));
        return demoted == NO_PIECE_TYPE ? NO_PIECE : make_piece(receiver, demoted);
    }
    if (!capturedPromoted || dropLoop)
        return make_piece(receiver, type_of(captured));

    if (unpromotedCaptured != NO_PIECE)
        return make_piece(receiver, type_of(unpromotedCaptured));

    return make_piece(receiver, mainPromotionPawnType);
  }

  inline int pass_state(const StateInfo* state) {
    return state && state->pass ? (state->previous && state->previous->pass ? 2 : 1) : 0;
  }

  
  struct PushTempPiece {
    Piece piece = NO_PIECE;
    Square origin = SQ_NONE;
    bool promoted = false;
    Piece unpromoted = NO_PIECE;
  };

  class ScopedProbeMove {
  public:
    ScopedProbeMove(const Position& pos, Move m, StateInfo& newSt)
      : pos_(const_cast<Position&>(pos)), move_(m) {
      pos_.do_move(move_, newSt, false);
    }

    ~ScopedProbeMove() {
      pos_.undo_move(move_);
    }

    ScopedProbeMove(const ScopedProbeMove&) = delete;
    ScopedProbeMove& operator=(const ScopedProbeMove&) = delete;

  private:
    Position& pos_;
    Move move_;
  };

  static_assert(MAX_PUSH_SNAPSHOT <= 32, "push snapshot promotion bitmask must fit in uint32_t");
  static_assert(sizeof(StateInfo::push.snapshots) / sizeof(StateInfo::push.snapshots[0]) == MAX_PUSH_SNAPSHOT, "push snapshots array size mismatch");

  inline bool advance_square(const Position& pos, Square from, int stepF, int stepR, Square& out) {
    if (pos.topology_wraps())
        return wrapped_destination_square(from, stepF, stepR, pos.max_file(), pos.max_rank(),
                                          pos.wraps_files(), pos.wraps_ranks(), out);

    int f = int(file_of(from)) + stepF;
    int r = int(rank_of(from)) + stepR;
    if (f < int(FILE_A) || f > int(pos.max_file()) || r < int(RANK_1) || r > int(pos.max_rank()))
        return false;
    out = make_square(File(f), Rank(r));
    return true;
  }

  // Inverse of advance_square() for push-chain walks. On wrapped boards the
  // raw file/rank subtraction can leave the board (e.g. stepping back from
  // file A with a positive step), so go through the same wrap-aware helper.
  inline Square retreat_square(const Position& pos, Square from, int stepF, int stepR) {
    Square prev = SQ_NONE;
    const bool ok = advance_square(pos, from, -stepF, -stepR, prev);
    assert(ok && "push chain predecessor outside board");
    (void)ok;
    return prev;
  }

  inline int adjusted_delta(const Position& pos, int delta, int size) {
    if (!pos.topology_wraps() || size <= 1)
        return delta;

    if (std::abs(delta + size) < std::abs(delta))
        delta += size;
    else if (std::abs(delta - size) < std::abs(delta))
        delta -= size;
    return delta;
  }

  inline int forced_jump_step(const Position& pos, Square from, Square to) {
      int df = int(file_of(to)) - int(file_of(from));
      int dr = int(rank_of(to)) - int(rank_of(from));
      if (pos.topology_wraps())
      {
          if (pos.wraps_files())
              df = adjusted_delta(pos, df, int(pos.max_file()) + 1);
          if (pos.wraps_ranks())
              dr = adjusted_delta(pos, dr, int(pos.max_rank()) + 1);
      }
      int divisor = std::gcd(std::abs(df), std::abs(dr));
      if (divisor > 1)
      {
          df /= divisor;
          dr /= divisor;
      }
      // Preserve coordinate direction across a topology seam; a linear
      // square-number delta turns h4->a4 into the opposite direction.
      return ((dr + 128) << 8) | (df + 128);
  }

  template<typename T, size_t N>
  bool same_array(const T (&lhs)[N], const T (&rhs)[N]) {
      return std::equal(std::begin(lhs), std::end(lhs), std::begin(rhs));
  }

  template<typename T, size_t N, size_t M>
  bool same_array(const T (&lhs)[N][M], const T (&rhs)[N][M]) {
      for (size_t i = 0; i < N; ++i)
          if (!same_array(lhs[i], rhs[i]))
              return false;
      return true;
  }

  bool violates_push_no_immediate_return(const Position& pos, Move m, const PushInfo& info) {
    if (!pos.push_no_immediate_return())
        return false;

    Move lastMove = pos.state()->move;
    if (!is_ok(lastMove))
        return false;

    Square lastFrom = from_sq(lastMove);
    Square lastTo = to_sq(lastMove);
    if (lastFrom == lastTo || !is_ok(lastFrom) || !is_ok(lastTo))
        return false;

    Piece lastPiece = pos.piece_on(lastTo);
    if (lastPiece == NO_PIECE || color_of(lastPiece) != ~pos.side_to_move())
        return false;

    Square cur = to_sq(m);
    for (int steps = 0; steps < int(popcount(pos.board_bb())); ++steps)
    {
        if (cur == lastTo)
        {
            Square pushedTo = SQ_NONE;

            if (info.captures && !info.ejects)
            {
                if (info.count == 1 || cur == info.tail)
                    return false;
                advance_square(pos, cur, info.stepF, info.stepR, pushedTo);
            }
            else
            {
                if (info.ejects && cur == info.tail)
                    return false;
                advance_square(pos, cur, info.stepF, info.stepR, pushedTo);
            }

            return pushedTo == lastFrom;
        }

        if (cur == info.tail)
            break;

        Square next = SQ_NONE;
        if (!advance_square(pos, cur, info.stepF, info.stepR, next) || next == cur)
            break;
        cur = next;
    }

    return false;
  }

  int collect_push_line(const Position& pos, Square from, int stepF, int stepR, Square squares[MAX_PUSH_SNAPSHOT]) {
    int count = 0;
    Square cur = from;
    const int maxSteps = std::min<int>(MAX_PUSH_SNAPSHOT, pos.topology_wraps() ? popcount(pos.board_bb()) : MAX_PUSH_SNAPSHOT);
    while (count < maxSteps)
    {
      Square next = SQ_NONE;
      if (!advance_square(pos, cur, stepF, stepR, next))
          break;
      if (next == from)
          break;
      squares[count++] = next;
      cur = next;
    }
    return count;
  }

  bool violates_push_no_immediate_return_stepwise(
      const Position& pos,
      Square lastFrom,
      Square lastTo,
      const Square squares[MAX_PUSH_SNAPSHOT],
      const PushTempPiece line[MAX_PUSH_SNAPSHOT],
      int lineCount) {

    if (!pos.push_no_immediate_return() || !is_ok(lastFrom) || !is_ok(lastTo))
        return false;

    for (int i = 0; i < lineCount; ++i)
      if (line[i].origin == lastTo)
          return squares[i] == lastFrom;

    return false;
  }

  bool analyze_push_stepwise(const Position& pos,
                             Move m,
                             PushInfo& info,
                             Square* outSquares = nullptr,
                             int* outLineCount = nullptr,
                             PushTempPiece* outLine = nullptr,
                             PushTempPiece* outTransfers = nullptr,
                             int* outTransferCount = nullptr) {
    const MoveType mt = type_of(m);
    if (mt != NORMAL)
        return false;

    Square from = from_sq(m);
    Square to = to_sq(m);
    if (from == to || !is_ok(from) || !is_ok(to))
        return false;

    Piece mover = pos.moved_piece(m);
    if (mover == NO_PIECE)
        return false;

    PieceType moverType = type_of(mover);
    int strength = pos.pushing_strength(moverType);
    if (strength <= 0)
        return false;

    if (!(pos.push_targets_from(color_of(mover), moverType, from) & to))
        return false;

    int df = int(file_of(to)) - int(file_of(from));
    int dr = int(rank_of(to)) - int(rank_of(from));
    if (pos.topology_wraps())
    {
        df = adjusted_delta(pos, df, int(pos.max_file()) + 1);
        dr = adjusted_delta(pos, dr, int(pos.max_rank()) + 1);
    }
    int stepF = (df > 0) - (df < 0);
    int stepR = (dr > 0) - (dr < 0);
    if ((df != 0 && dr != 0 && std::abs(df) != std::abs(dr)) || (df == 0 && dr == 0))
        return false;

    int distance = std::max(std::abs(df), std::abs(dr));
    Square squares[MAX_PUSH_SNAPSHOT];
    int lineCount = collect_push_line(pos, from, stepF, stepR, squares);
    if (lineCount < distance)
        return false;

    PushTempPiece line[MAX_PUSH_SNAPSHOT];
    for (int i = 0; i < lineCount; ++i)
    {
      Square sq = squares[i];
      line[i].piece = pos.piece_on(sq);
      line[i].origin = line[i].piece == NO_PIECE ? SQ_NONE : sq;
      line[i].promoted = line[i].piece != NO_PIECE && pos.is_promoted(sq);
      line[i].unpromoted = line[i].promoted ? pos.unpromoted_piece_on(sq) : NO_PIECE;
    }

    PushTempPiece transfers[MAX_PUSH_SNAPSHOT];
    int transferCount = 0;
    int moverIndex = -1;
    bool anyPush = false;
    bool firstContactChecked = false;
    int maxChainCount = 0;
    Square lastTail = SQ_NONE;

    for (int step = 0; step < distance; ++step)
    {
      int nextIndex = moverIndex + 1;
      if (nextIndex < 0 || nextIndex >= lineCount)
          return false;

      Square nextSq = squares[nextIndex];
      if ((pos.wall_squares() | pos.dead_squares()) & nextSq)
          return false;

      if (line[nextIndex].piece == NO_PIECE)
      {
          moverIndex = nextIndex;
          continue;
      }

      Piece first = line[nextIndex].piece;
      if (type_of(first) == KING)
          return false;

      if (!firstContactChecked)
      {
          bool firstUs = color_of(first) == color_of(mover);
          if ((pos.push_first_color() == PUSH_US && !firstUs)
              || (pos.push_first_color() == PUSH_THEM && firstUs))
              return false;
          firstContactChecked = true;
      }

      anyPush = true;
      if (info.first == SQ_NONE)
          info.first = nextSq;

      int tailIndex = nextIndex;
      while (tailIndex + 1 < lineCount && line[tailIndex + 1].piece != NO_PIECE)
      {
          if (pos.push_chain_enemy_only() && color_of(line[tailIndex + 1].piece) == color_of(mover))
              break;
          ++tailIndex;
      }

      int chainCount = tailIndex - nextIndex + 1;
      if (chainCount > strength)
          return false;
      maxChainCount = std::max(maxChainCount, chainCount);
      lastTail = squares[tailIndex];

      if (tailIndex + 1 >= lineCount)
      {
          if (pos.pushing_removes() != PUSH_REMOVE_SHOVE)
              return false;
          transfers[transferCount++] = line[tailIndex];
          for (int i = tailIndex; i > nextIndex; --i)
              line[i] = line[i - 1];
          line[nextIndex] = PushTempPiece{};
          info.captures = true;
          info.ejects = true;
      }
      else
      {
          Square beyond = squares[tailIndex + 1];
          if ((pos.wall_squares() | pos.dead_squares()) & beyond)
              return false;

          if (line[tailIndex + 1].piece != NO_PIECE)
          {
              if (pos.push_chain_enemy_only() && color_of(line[tailIndex + 1].piece) == color_of(mover))
              {
                  if (!pos.push_capture_against_friendly_blocker())
                      return false;

                  transfers[transferCount++] = line[tailIndex];
                  for (int i = tailIndex; i > nextIndex; --i)
                      line[i] = line[i - 1];
                  line[nextIndex] = PushTempPiece{};
                  info.captures = true;
                  info.ejects = false;
              }
              else
                  return false;
          }
          else
          {
              for (int i = tailIndex + 1; i > nextIndex; --i)
                  line[i] = line[i - 1];
              line[nextIndex] = PushTempPiece{};
          }
      }

      moverIndex = nextIndex;
    }

    if (!anyPush)
        return false;

    Move lastMove = pos.state()->move;
    if (is_ok(lastMove))
    {
      Square lastFrom = from_sq(lastMove);
      Square lastTo = to_sq(lastMove);
      Piece lastPiece = is_ok(lastTo) ? pos.piece_on(lastTo) : NO_PIECE;
      if (lastPiece != NO_PIECE && color_of(lastPiece) == ~pos.side_to_move()
          && violates_push_no_immediate_return_stepwise(pos, lastFrom, lastTo, squares, line, lineCount))
          return false;
    }

    info.valid = true;
    info.tail = lastTail;
    info.stepF = stepF;
    info.stepR = stepR;
    info.count = maxChainCount;
    info.distance = distance;

    if (outSquares)
        std::copy(squares, squares + lineCount, outSquares);
    if (outLineCount)
        *outLineCount = lineCount;
    if (outLine)
        std::copy(line, line + lineCount, outLine);
    if (outTransfers)
        std::copy(transfers, transfers + transferCount, outTransfers);
    if (outTransferCount)
        *outTransferCount = transferCount;
    return true;
  }

  bool analyze_push_direct(const Position& pos, Move m, PushInfo& info) {
    const MoveType mt = type_of(m);
    if ((mt != NORMAL && mt != INSERT))
        return false;

    Square from = from_sq(m);
    Square to = to_sq(m);
    if (from == to || !is_ok(from) || !is_ok(to))
        return false;

    Piece mover = pos.moved_piece(m);
    if (mover == NO_PIECE)
        return false;

    int strength = pos.pushing_strength(type_of(mover));
    if (strength <= 0)
        return false;

    Piece first = pos.piece_on(to);
    if (first == NO_PIECE || type_of(first) == KING)
        return false;

    bool firstUs = color_of(first) == color_of(mover);
    if ((pos.push_first_color() == PUSH_US && !firstUs)
        || (pos.push_first_color() == PUSH_THEM && firstUs))
        return false;

    int df = mt == INSERT ? int(file_of(from)) - int(file_of(to))
                          : int(file_of(to)) - int(file_of(from));
    int dr = mt == INSERT ? int(rank_of(from)) - int(rank_of(to))
                          : int(rank_of(to)) - int(rank_of(from));
    if (pos.topology_wraps())
    {
        df = adjusted_delta(pos, df, int(pos.max_file()) + 1);
        dr = adjusted_delta(pos, dr, int(pos.max_rank()) + 1);
    }
    int stepF = (df > 0) - (df < 0);
    int stepR = (dr > 0) - (dr < 0);
    if ((df != 0 && dr != 0 && std::abs(df) != std::abs(dr)) || (df == 0 && dr == 0))
        return false;

    if (mt == NORMAL)
    {
        Square cur = from;
        while (true)
        {
            Square next;
            if (!advance_square(pos, cur, stepF, stepR, next))
                return false;
            if (next == to)
                break;
            if ((pos.pieces() | pos.wall_squares() | pos.dead_squares()) & next)
                return false;
            cur = next;
        }
    }

    Bitboard blockers = pos.pieces() | pos.wall_squares() | pos.dead_squares();
    Square cur = to;
    while (true)
    {
        if (!(pos.pieces() & cur))
            return false;
        Piece curPiece = pos.piece_on(cur);
        if (pos.push_chain_enemy_only() && color_of(curPiece) == color_of(mover))
            return false;
        ++info.count;
        info.tail = cur;
        info.first = to;
        if (info.count > strength)
            return false;

        Square next;
        if (!advance_square(pos, cur, stepF, stepR, next))
        {
            info.valid = pos.pushing_removes() == PUSH_REMOVE_SHOVE;
            info.captures = info.valid;
            info.ejects = info.valid;
            info.stepF = stepF;
            info.stepR = stepR;
            info.distance = 1;
            return info.valid && !violates_push_no_immediate_return(pos, m, info);
        }

        if (!(blockers & next))
        {
            info.valid = true;
            info.ejects = false;
            info.stepF = stepF;
            info.stepR = stepR;
            info.distance = 1;
            return !violates_push_no_immediate_return(pos, m, info);
        }

        if (!(pos.pieces() & next))
            return false;

        if (pos.push_chain_enemy_only() && color_of(pos.piece_on(next)) == color_of(mover))
        {
            if (!pos.push_capture_against_friendly_blocker())
                return false;
            info.valid = true;
            info.captures = true;
            info.ejects = false;
            info.stepF = stepF;
            info.stepR = stepR;
            info.distance = 1;
            return !violates_push_no_immediate_return(pos, m, info);
        }

        cur = next;
    }
  }



  inline Bitboard retro_asymmetric_check_squares(const Position& pos, Color attacker, PieceType pt, Square kingSq, Bitboard occupied) {
    // Hopper families need hurdle-aware retro logic. Keep pseudo candidates for
    // those, and test true forward attacks from each pseudo candidate so
    // asymmetrical riders and hybrids match attacks_from() exactly.
    if (pieceMap.get(pt)->has_hopper_like_capture())
        return PseudoAttacks[~attacker][pt][kingSq];

    Bitboard checks = 0;
    Bitboard candidates = PseudoAttacks[~attacker][pt][kingSq];

    while (candidates)
    {
        Square from = pop_lsb(candidates);
        if (pos.attacks_from<false, false>(attacker, pt, from, occupied) & kingSq)
            checks |= from;
    }

    return checks;
  }

  inline Bitboard retro_lame_check_squares(const Position& pos, Color attacker, PieceType pt, Square kingSq, Bitboard occupied) {
    Bitboard checks = 0;
    const PieceInfo* pi = pieceMap.get(pos.effective_piece_type(pt));
    auto add_candidates = [&](const std::map<Direction, PieceInfo::LameProfile>& profiles)
    {
        const int maxSteps = pos.topology_wraps() ? popcount(pos.board_bb())
                                                  : std::max(int(pos.max_file()), int(pos.max_rank())) + 1;
        for (const auto& [profileDir, profile] : profiles)
        {
            Direction dir = attacker == WHITE ? profileDir : Direction(-profileDir);
            auto [dr, df] = decode_direction(dir);
            Square from = kingSq;
            int steps = 0;

            while (steps < maxSteps)
            {
                if (profile.limit > 0 && steps >= profile.limit)
                    break;

                Square next = SQ_NONE;
                if (pos.topology_wraps())
                {
                    if (!wrapped_destination_square(from, -df, -dr, pos.max_file(), pos.max_rank(),
                                                    pos.wraps_files(), pos.wraps_ranks(), next))
                        break;
                }
                else
                {
                    next = from - dir;
                    if (!is_ok(next))
                        break;
                    if (int(file_of(from)) - int(file_of(next)) != df
                        || int(rank_of(from)) - int(rank_of(next)) != dr)
                        break;
                }

                if (next == kingSq)
                    break;
                if (!(square_bb(next) & pos.board_bb()))
                    break;

                from = next;
                ++steps;
                if (pos.attacks_from(attacker, pt, from, occupied) & square_bb(kingSq))
                    checks |= square_bb(from);
                if (occupied & square_bb(from))
                    break;
                if (profile.limit < 0)
                    break;
            }
        }
    };

    add_candidates(pi->stepsLame[0][MODALITY_CAPTURE]);
    add_candidates(pi->stepsLame[1][MODALITY_CAPTURE]);

    return checks;
  }

  Bitboard rose_revealed_blockers(Square target, Square attackerSq, Bitboard occupied) {
    Bitboard blockers = 0;
    Bitboard candidates = rose_between_union_bb(target, attackerSq, Bitboard(0)) & occupied & ~square_bb(attackerSq);

    while (candidates)
    {
        Square blocker = pop_lsb(candidates);
        if (rose_attacks_bb(attackerSq, occupied ^ square_bb(blocker)) & target)
            blockers |= blocker;
    }

    return blockers;
  }

  inline bool weak_diagonal_link(const Position& pos, Color c, Square a, Square b) {
    if (!is_ok(a) || !is_ok(b))
        return false;
    if (!(pos.pieces(c) & a) || !(pos.pieces(c) & b))
        return false;

    int df = std::abs(int(file_of(b)) - int(file_of(a)));
    int dr = std::abs(int(rank_of(b)) - int(rank_of(a)));

    bool f_adj = (df == 1) || (pos.wraps_files() && df == int(pos.max_file()));
    bool r_adj = (dr == 1) || (pos.wraps_ranks() && dr == int(pos.max_rank()));

    if (!f_adj || !r_adj)
        return false;

    Square bridge1 = make_square(file_of(a), rank_of(b));
    Square bridge2 = make_square(file_of(b), rank_of(a));
    return !(pos.pieces(c) & bridge1) && !(pos.pieces(c) & bridge2);
  }

  Bitboard weak_connection_expansion(const Position& pos, Bitboard frontier, Bitboard connectPieces, Color c) {
    Bitboard expanded = 0;

    if (pos.topology_wraps())
    {
        Bitboard tmp = frontier;
        while (tmp)
        {
            Square s = pop_lsb(tmp);
            for (Direction d : pos.getConnectDirections())
            {
                auto [dr, df] = decode_direction(d);
                for (int sign : {1, -1})
                {
                    Square next = SQ_NONE;
                    if (wrapped_destination_square(s, sign * df, sign * dr, pos.max_file(), pos.max_rank(), pos.wraps_files(), pos.wraps_ranks(), next))
                    {
                        if (connectPieces & next)
                            expanded |= next;
                    }
                }
            }
        }
    }
    else
    {
        for (Direction d : pos.getConnectDirections())
            expanded |= (shift(d, frontier) | shift(-d, frontier)) & connectPieces;
    }

    if (!pos.weak_diagonal_connect())
        return expanded;

    Bitboard tmp = frontier;
    while (tmp)
    {
        Square from = pop_lsb(tmp);
        static constexpr Direction diagonals[] = {NORTH_EAST, NORTH_WEST, SOUTH_EAST, SOUTH_WEST};
        for (Direction d : diagonals)
        {
            Square to = SQ_NONE;
            bool ok = false;
            if (pos.topology_wraps())
            {
                auto [dr, df] = decode_direction(d);
                ok = wrapped_destination_square(from, df, dr, pos.max_file(), pos.max_rank(), pos.wraps_files(), pos.wraps_ranks(), to);
            }
            else
            {
                Bitboard toBb = shift(d, square_bb(from));
                if (toBb)
                {
                    to = lsb(toBb);
                    ok = true;
                }
            }

            if (ok && (connectPieces & to))
            {
                if (weak_diagonal_link(pos, c, from, to))
                    expanded |= to;
            }
        }
    }

    return expanded;
  }

} // namespace

Bitboard Position::hopper_immobility_potential(Color c, PieceType pt, Square sq) const {
    PieceType movePt = effective_piece_type(pt);
    const PieceInfo* pi = pieceMap.get(movePt);
    Bitboard syntheticOccupancy = board_bb() & ~square_bb(sq);
    Bitboard realOccupancy = pieces() & ~square_bb(sq);

    // Empty occupancy preserves every non-hopper movement family without
    // letting a typed universal hopper classify invented hurdle pieces.
    Bitboard potential = attacks_from<false, false>(c, pt, sq, Bitboard(0))
                       | moves_from<false>(c, pt, sq, Bitboard(0));

    const bool usesGenericPawnLikeInitialMoveHelper =
           movePt == PAWN || (pawn_like_types(c) & piece_set(movePt));
    const Bitboard initialMoveRegion = usesGenericPawnLikeInitialMoveHelper
                                     ? double_step_region(c, movePt)
                                     : var->doubleStepRegion.get(c).explicitBoardOfPiece(piece_to_char()[movePt]);
    const bool isInitial = (initialMoveRegion & sq)
                        && ((initialMoveRegion == AllSquares) || (not_moved_pieces(c) & sq));

    for (int initial = 0; initial < 2; ++initial)
    {
        if (initial && !isInitial)
            continue;

        for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        {
            const bool quiet = modality == MODALITY_QUIET;
            if (topology_wraps())
                potential |= wrapped_hopper_targets(pi->hopper[initial][modality], c, sq, syntheticOccupancy,
                                                     max_file(), max_rank(), wraps_files(), wraps_ranks(), quiet);
            else
                potential |= hopper_targets(pi->hopper[initial][modality], c, sq, syntheticOccupancy, quiet);

            std::map<Direction, PieceInfo::HopperProfile> typedProfiles;
            std::map<Direction, PieceInfo::HopperProfile> untypedProfiles;
            for (const auto& [d, profile] : pi->universalHopper[initial][modality])
                (profile.hurdlePieceTypes || profile.transparentPieceTypes ? typedProfiles : untypedProfiles)[d] = profile;

            auto addUniversal = [&](const std::map<Direction, PieceInfo::HopperProfile>& profiles,
                                    Bitboard occupied) {
                if (profiles.empty())
                    return;
                if (topology_wraps())
                    potential |= wrapped_universal_hopper_targets(profiles, c, sq, occupied, pieces(c) & occupied,
                                                                  max_file(), max_rank(), wraps_files(), wraps_ranks(),
                                                                  !quiet, !quiet);
                else
                    potential |= universal_hopper_bb(profiles, sq, occupied, pieces(c) & occupied,
                                                     c, !quiet, !quiet);
            };

            addUniversal(untypedProfiles, syntheticOccupancy);
            addUniversal(typedProfiles, realOccupancy);
        }
    }

    return potential & board_bb();
}

namespace Zobrist {

  constexpr int MAX_ZOBRIST_POINTS = 512;
  // Automatic-movement phases range over [0, autoMoveN]; the parser caps
  // autoMoveN so every phase has an exact key (no bucket clamping).
  constexpr int MAX_ZOBRIST_AUTOMOVE_PHASE = 512;
  Key psq[PIECE_NB][SQUARE_NB];
  Key enpassant[SQUARE_NB];
  Key promotionDeferred[SQUARE_NB];
  Key lionTrade[SQUARE_NB];
  Key castling[CASTLING_RIGHT_NB];
  Key side, noPawns;
  Key pawnBare[COLOR_NB];
  Key inHand[PIECE_NB][SQUARE_NB];
  Key inPrison[PIECE_NB][SQUARE_NB];
  Key checks[COLOR_NB][CHECKS_NB];
  Key committed[COLOR_NB][FILE_NB][PIECE_TYPE_NB];
  Key potionZone[COLOR_NB][Variant::POTION_TYPE_NB][SQUARE_NB];
  Key potionCooldown[COLOR_NB][Variant::POTION_TYPE_NB][POTION_COOLDOWN_BITS];
  Key wall[SQUARE_NB];
  Key dead[SQUARE_NB];
  Key hole[SQUARE_NB];
  Key orientation[4][SQUARE_NB];
  Key promotionOrigin[PIECE_NB][SQUARE_NB];
  Key passState[3];
  Key gate[COLOR_NB][SQUARE_NB];
  Key endgame[EG_EVAL_NB];
  Key points[COLOR_NB][MAX_ZOBRIST_POINTS];
  Key edgeInsertLock[COLOR_NB][SQUARE_NB];
  Key autoMovePhase[COLOR_NB][MAX_ZOBRIST_AUTOMOVE_PHASE];
}

Square JumpMidpoint[SQUARE_NB][SQUARE_NB];


namespace {

  inline void xor_potion_zone(Key& key, Color c, Variant::PotionType potion, Bitboard zone) {
      while (zone)
          key ^= Zobrist::potionZone[c][potion][pop_lsb(zone)];
  }

  inline void xor_potion_cooldown(Key& key, Color c, Variant::PotionType potion, int cooldown) {
      assert(cooldown >= 0);
      unsigned value = static_cast<unsigned>(cooldown);
      assert(value < (1u << POTION_COOLDOWN_BITS));
      if (!value)
          return;
      for (int bit = 0; bit < POTION_COOLDOWN_BITS; ++bit)
          if (value & (1u << bit))
              key ^= Zobrist::potionCooldown[c][potion][bit];
  }

  inline void xor_committed_gate(Key& key, Color c, File f, PieceType pt) {
      assert(pt >= NO_PIECE_TYPE && pt < PIECE_TYPE_NB);
      if (pt != NO_PIECE_TYPE)
          key ^= Zobrist::committed[c][f][pt];
  }

  inline void xor_edge_insert_locks(Key& key, Color c, Bitboard locks) {
      while (locks)
          key ^= Zobrist::edgeInsertLock[c][pop_lsb(locks)];
  }

  // Crush timing is derived from gamePly, so identical boards at different
  // points in the collapse cycle are distinct game states for TT and repetition.
  inline bool crush_active_at(int ply, int crushTurns, int crushLimit) {
      return crushTurns > 0
          && (crushLimit <= 0 || ply / (2 * crushTurns) < crushLimit);
  }

  inline void xor_crush_phase(Key& key, int ply, int crushTurns, int crushLimit) {
      if (!crush_active_at(ply, crushTurns, crushLimit))
          return;
      const uint64_t phase = crushLimit > 0
          ? uint64_t(ply)
          : uint64_t(ply % (2 * crushTurns));
      key ^= make_key(phase + (uint64_t(1) << 63));
  }

  // Fixed FEN square spelling ("a1" style, 1-based decimal rank) independent
  // of move-notation protocol. parse_fen_square() reads this spelling, so
  // fen() must use it even under USI or other protocols.
  inline std::string fen_square(Square sq) {
      return std::string{char('a' + file_of(sq))} + std::to_string(int(rank_of(sq)) + 1);
  }

  // Deferred-promotion and Lion-trade state cannot be reconstructed from the
  // board alone, so fen() appends each as an optional trailing field
  // (" D:...", " T:..."). Absence on load means no squares/restriction.
  inline void append_fen_square_list(std::ostream& ss, char tag, Bitboard squares) {
      if (!bool(squares))
          return;
      ss << " " << tag << ":";
      bool first = true;
      for (Bitboard b = squares; b; )
      {
          if (!first)
              ss << ",";
          first = false;
          ss << fen_square(pop_lsb(b));
      }
  }

  inline Square parse_fen_square(const Position& pos, const std::string& spec) {
      if (spec.size() < 2 || spec[0] < 'a' || spec[0] > 'a' + pos.max_file())
          return SQ_NONE;

      int rankNumber = 0;
      for (size_t i = 1; i < spec.size(); ++i)
      {
          if (!std::isdigit(static_cast<unsigned char>(spec[i])))
              return SQ_NONE;
          int digit = spec[i] - '0';
          if (rankNumber > (std::numeric_limits<int>::max() - digit) / 10)
              return SQ_NONE;
          rankNumber = rankNumber * 10 + digit;
      }

      if (rankNumber < 1 || rankNumber > pos.max_rank() + 1)
          return SQ_NONE;

      return make_square(File(spec[0] - 'a'), Rank(rankNumber - 1));
  }

  inline bool parse_optional_square_list(const Position& pos, std::istringstream& ss,
                                             char tag, Bitboard& out) {
      // Optional trailing FEN field (" D:sq,sq,..." / " T:sq,sq,..."). Absence
      // means no squares (backward compatible). Returns false and sets failbit
      // on malformed syntax; squares must be on-board. Occupancy is not
      // required: T: may name a square emptied by the recorded capture.
      ss >> std::ws;
      if (ss.peek() != tag)
          return true;
      char seen = 0, colon = 0;
      ss >> seen;
      if (seen != tag || ss.peek() != ':')
      {
          ss.setstate(std::ios::failbit);
          return false;
      }
      ss >> colon;
      std::string spec;
      ss >> spec;
      if (spec.empty() || spec.front() == ',' || spec.back() == ',')
      {
          ss.setstate(std::ios::failbit);
          return false;
      }
      Bitboard parsed = Bitboard(0);
      std::istringstream squares(spec);
      std::string sqSpec;
      while (std::getline(squares, sqSpec, ','))
      {
          Square sq = parse_fen_square(pos, sqSpec);
          if (!is_ok(sq) || !(pos.board_bb() & sq))
          {
              ss.setstate(std::ios::failbit);
              return false;
          }
          parsed |= square_bb(sq);
      }
      out = parsed;
      return true;
  }

  inline bool parse_potion_cooldowns(const std::string& content, std::array<int, 4>& parsed) {
      // Order: white-freeze, white-jump, black-freeze, black-jump.
      parsed = {0, 0, 0, 0};

      std::istringstream ss(content);
      std::vector<int> vals;
      std::string token;
      while (ss >> token)
      {
          if (token.empty())
              return false;

          size_t start = token[0] == '-' ? 1 : 0;
          if (start == token.size())
              return false;

          long long value = 0;
          for (size_t i = start; i < token.size(); ++i)
          {
              unsigned char ch = static_cast<unsigned char>(token[i]);
              if (!std::isdigit(ch))
                  return false;
              value = value * 10 + (token[i] - '0');
              if (value > std::numeric_limits<int>::max())
                  return false;
          }

          int signedValue = token[0] == '-' ? -int(value) : int(value);
          vals.push_back(std::max(0, signedValue));
      }

      if (vals.size() == 2)
      {
          // Compact form: "<w b>" means both potion cooldowns for each side.
          parsed[0] = parsed[1] = vals[0];
          parsed[2] = parsed[3] = vals[1];
          return true;
      }
      if (vals.size() == 4)
      {
          parsed[0] = vals[0];
          parsed[1] = vals[1];
          parsed[2] = vals[2];
          parsed[3] = vals[3];
          return true;
      }

      return false;
  }

} // namespace


/// operator<<(Position) returns an ASCII representation of the position

std::ostream& operator<<(std::ostream& os, const Position& pos) {

  const Bitboard freezeSquares = pos.freeze_squares();
  const Bitboard jumpSquares = pos.jump_squares(WHITE) | pos.jump_squares(BLACK);

  auto board_symbol = [&](Square s) {
      Piece pc = pos.piece_on(s);
      if (pc == NO_PIECE)
          return std::string("");
      PieceType pt = type_of(pc);
      if (pos.variant()->is_oriented(pt)) {
          return pos.piece_symbol(pc) + std::to_string(pos.orientation_on(s));
      }
      return pos.piece_symbol(pc);
  };

  auto append_debug_footer = [&]() {
      os << "\nFen: " << pos.fen() << "\nSfen: " << pos.fen(true) << "\nKey: " << std::hex << std::uppercase
         << std::setfill('0') << std::setw(16) << pos.key()
         << std::setfill(' ') << std::dec << "\nCheckers: ";

      for (Bitboard b = pos.checkers(); b; )
          os << UCI::square(pos, pop_lsb(b)) << " ";

      os << "\nChased: ";
      for (Bitboard b = pos.state()->chased; b; )
          os << UCI::square(pos, pop_lsb(b)) << " ";

      if (    int(Tablebases::MaxCardinality) >= popcount(pos.pieces())
          && Options["UCI_Variant"] == "chess"
          && !pos.can_castle(ANY_CASTLING))
      {
          StateInfo st;
          ASSERT_ALIGNED(&st, Eval::NNUE::CacheLineSize);

          Position p;
          p.set(pos.variant(), pos.fen(), pos.is_chess960(), &st, pos.this_thread());
          Tablebases::ProbeState s1, s2;
          Tablebases::WDLScore wdl = Tablebases::probe_wdl(p, &s1);
          int dtz = Tablebases::probe_dtz(p, &s2);
          os << "\nTablebases WDL: " << std::setw(4) << wdl << " (" << s1 << ")"
             << "\nTablebases DTZ: " << std::setw(4) << dtz << " (" << s2 << ")";
      }
  };

  auto emit_debug_square = [&](Square sq) {
      if (pos.state()->deadSquares & sq)
          os << " ^";
      else if (pos.state()->wallSquares & sq)
          os << " *";
      else if (pos.state()->holeSquares & sq)
          os << " _";
      else if (pos.variant()->shogiStylePromotions && pos.unpromoted_piece_on(sq))
          os << "+" << pos.piece_symbol(pos.unpromoted_piece_on(sq));
      else if (((pos.captures_to_hand() && !pos.drop_loop()) || pos.two_boards()) && pos.is_promoted(sq))
          os << "~" << pos.piece_symbol(pos.piece_on(sq));
      else
      {
          std::string symbol = board_symbol(sq);
          if (symbol.empty())
              os << "  ";
          else if (symbol.length() == 1)
              os << " " << symbol;
          else
              os << symbol;
      }
  };

  if (pos.is_hex_board())
  {
      auto emit_hex_file_labels = [&](int stagger) {
          os << "\n " << std::string(stagger, ' ') << "  ";
          for (File f = FILE_A; f <= pos.max_file(); ++f)
          {
              if (f != FILE_A)
                  os << "    ";
              os << char('a' + f);
          }
      };

      emit_hex_file_labels(0);
      for (Rank r = pos.max_rank(); r >= RANK_1; --r)
      {
          os << "\n " << std::string(int(pos.max_rank() - r) * 2, ' ');
          for (File f = FILE_A; f <= pos.max_file(); ++f)
          {
              Square sq = make_square(f, r);
              os << "[";
              emit_debug_square(sq);
              os << "]";
              if (f != pos.max_file())
                  os << " ";
          }
#ifdef LARGEBOARDS
          os << " " << (pos.max_rank() == RANK_10 && CurrentProtocol != UCI_GENERAL ? r : 1 + r);
#else
          os << " " << (1 + r);
#endif
          if (r == pos.max_rank() || r == RANK_1)
          {
              Color c = r == RANK_1 ? WHITE : BLACK;
              os << (c == pos.side_to_move() ? " *" : "  ");
              if (!pos.free_drops() && (pos.piece_drops() || pos.seirawan_gating()))
              {
                  os << " [";
                  for (PieceType pt = KING; pt >= PAWN; --pt)
                      for (int i = 0; i < pos.count_in_hand(c, pt); ++i)
                          os << pos.piece_symbol(make_piece(c, pt));
                  os << "]";
              }
          }
      }

      emit_hex_file_labels(int(pos.max_rank()) * 2);
      os << "\n";
      append_debug_footer();
      return os;
  }

  os << "\n ";
  for (File f = FILE_A; f <= pos.max_file(); ++f)
      os << "+---";
  os << "+\n";

  for (Rank r = pos.max_rank(); r >= RANK_1; --r)
  {
      for (File f = FILE_A; f <= pos.max_file(); ++f)
      {
          Square sq = make_square(f, r);
          const bool frozen = freezeSquares & sq;
          const bool jump = jumpSquares & sq;
          if (frozen)
              os << " |[" << (pos.piece_symbol(pos.piece_on(sq)).empty() ? " " : pos.piece_symbol(pos.piece_on(sq))) << "]";
          else if (jump)
              os << " |{" << (pos.piece_symbol(pos.piece_on(sq)).empty() ? " " : pos.piece_symbol(pos.piece_on(sq))) << "}";
          else if (pos.state()->deadSquares & sq)
              os << " | ^";
          else if (pos.state()->wallSquares & sq)
              os << " | *";
          else if (pos.state()->holeSquares & sq)
              os << " | _";
          else if (pos.variant()->shogiStylePromotions && pos.unpromoted_piece_on(sq))
              os << " |+" << pos.piece_symbol(pos.unpromoted_piece_on(sq));
          else if (((pos.captures_to_hand() && !pos.drop_loop()) || pos.two_boards()) && pos.is_promoted(sq))
              os << " |~" << pos.piece_symbol(pos.piece_on(sq));
          else
          {
              std::string symbol = board_symbol(sq);
              if (symbol.empty())
                  os << " |  ";
              else if (symbol.length() == 1)
                  os << " | " << symbol;
              else
                  os << " |" << symbol;
          }
      }

#ifdef LARGEBOARDS
      os << " |" << (pos.max_rank() == RANK_10 && CurrentProtocol != UCI_GENERAL ? r : 1 + r);
#else
      os << " |" << (1 + r);
#endif
      if (r == pos.max_rank() || r == RANK_1)
      {
          Color c = r == RANK_1 ? WHITE : BLACK;
          if (c == pos.side_to_move())
              os << " *";
          else
              os << "  ";
          if (!pos.free_drops() && (pos.piece_drops() || pos.seirawan_gating()))
          {
              os << " [";
              for (PieceType pt = KING; pt >= PAWN; --pt)
                  for (int i = 0; i < pos.count_in_hand(c, pt); ++i)
                      os << pos.piece_symbol(make_piece(c, pt));
              os << "]";
          }
      }
      os << "\n ";
      for (File f = FILE_A; f <= pos.max_file(); ++f)
          os << "+---";
      os << "+\n";
  }

  for (File f = FILE_A; f <= pos.max_file(); ++f)
      os << "   " << char('a' + f);
  os << "\n";
  if (freezeSquares || jumpSquares)
      os << "Spell zones: [ ] freeze, { } jump\n";
  append_debug_footer();

  return os;
}


// Marcel van Kervinck's cuckoo algorithm for fast detection of "upcoming repetition"
// situations. Description of the algorithm in the following paper:
// https://marcelk.net/2013-04-06/paper/upcoming-rep-v2.pdf

// First and second hash functions for indexing the cuckoo tables
#ifdef HUGEBOARDS
inline int H1(Key h) { return h & 0x7ffff; }
inline int H2(Key h) { return (h >> 19) & 0x7ffff; }
#elif defined(VERY_LARGE_BOARDS)
// Leave room for the larger reversible-move set on 16x16 boards.
inline int H1(Key h) { return h & 0x1ffff; }
inline int H2(Key h) { return (h >> 17) & 0x1ffff; }
#elif defined(LARGEBOARDS)
inline int H1(Key h) { return h & 0x7fff; }
inline int H2(Key h) { return (h >> 16) & 0x7fff; }
#else
inline int H1(Key h) { return h & 0x1fff; }
inline int H2(Key h) { return (h >> 16) & 0x1fff; }
#endif

// Cuckoo tables with Zobrist hashes of valid reversible moves, and the moves themselves
#ifdef HUGEBOARDS
Key cuckoo[524288];
Move cuckooMove[524288];
#elif defined(VERY_LARGE_BOARDS)
// The 17-bit hashes above need a correspondingly larger table.
Key cuckoo[131072];
Move cuckooMove[131072];
#elif defined(LARGEBOARDS)
Key cuckoo[65536];
Move cuckooMove[65536];
#else
Key cuckoo[8192];
Move cuckooMove[8192];
#endif

inline int in_hand_zobrist_index(int count) {
  return std::clamp(count, 0, SQUARE_NB - 1);
}

inline void xor_in_hand_count(Key& k, Piece pc, int oldCount, int newCount, Key* reserveKey = nullptr) {
  Key diff = Zobrist::inHand[pc][in_hand_zobrist_index(oldCount)]
           ^ Zobrist::inHand[pc][in_hand_zobrist_index(newCount)];
  k ^= diff;
  if (reserveKey)
      *reserveKey ^= diff;
}

inline void xor_in_prison_count(Key& k, Piece pc, int oldCount, int newCount, Key* reserveKey = nullptr) {
  Key diff = Zobrist::inPrison[pc][in_hand_zobrist_index(oldCount)]
           ^ Zobrist::inPrison[pc][in_hand_zobrist_index(newCount)];
  k ^= diff;
  if (reserveKey)
      *reserveKey ^= diff;
}

inline void xor_points_bucket(Key& k, Color c, int points) {
  if (points < 0)
      return;
  int idx = std::min(points, Stockfish::Zobrist::MAX_ZOBRIST_POINTS - 1);
  k ^= Zobrist::points[c][idx];
}

// Automatic-movement phase is legality-relevant state (it selects snail
// turns), so it contributes to the position key exactly like any other
// modal rule state. The parser caps autoMoveN, so the phase always indexes
// the table exactly.
inline int non_negative_points(int points) {
  return std::max(points, 0);
}

inline void init_dirty_piece_entry(DirtyPiece& dp, int idx, Piece pc, Square from, Square to, Piece handPiece, int handCount) {
  dp.piece[idx] = pc;
  dp.from[idx] = from;
  dp.to[idx] = to;
  dp.handPiece[idx] = handPiece;
  dp.handCount[idx] = handCount;
}

inline int append_dirty(StateInfo* st, Piece pc, Square from, Square to, Piece handPiece = NO_PIECE, int handCount = 0) {
  auto& dp = st->dirtyPiece;
  if (dp.dirty_num >= DIRTY_PIECE_MAX) {
      assert(false && "DirtyPiece overflow");
      st->nnueRefreshNeeded = true;
      dp.dirty_num = 0;
      return -1;
  }

  int idx = dp.dirty_num++;
  init_dirty_piece_entry(dp, idx, pc, from, to, handPiece, handCount);
  return idx;
}

inline bool has_in_hand_zobrist(const Position& pos) {
  return pos.piece_drops() || pos.seirawan_gating() || pos.potions_enabled()
      || pos.capture_type() == HAND || pos.two_boards()
      || pos.variant()->promotionRequireInHand
      || pos.variant()->promotionConsumeInHand;
}

Key Position::reserve_key() const {
  // Include capture_type() == HAND and reserve-backed promotions: do_move()
  // folds every hand delta into key and reserveKey (xor_in_hand_count), so
  // variants without pieceDrops desync from set_state() without matching
  // hand buckets here.
  if (!(has_in_hand_zobrist(*this) || capture_type() == PRISON
        || prison_pawn_promotion()))
      return 0;

  if (potions_enabled() && !piece_drops() && !seirawan_gating() && !two_boards()
      && capture_type() == MOVE_OUT && !prison_pawn_promotion()
      && !variant()->promotionRequireInHand && !variant()->promotionConsumeInHand)
  {
      int potionHandCount = 0;
      for (Color c : {WHITE, BLACK})
          for (int i = 0; i < Variant::POTION_TYPE_NB; ++i)
          {
              PieceType pt = potion_piece(static_cast<Variant::PotionType>(i));
              if (pt != NO_PIECE_TYPE)
                  potionHandCount += pieceCountInHand[c][pt];
          }

      if (count_in_hand(ALL_PIECES) == potionHandCount)
      {
          // Preserve the generic reserve_key() value exactly: the non-potion
          // piece types still contribute their zero-count Zobrist buckets.
          static const Key zeroHandKey = [] {
              Key k = 0;
              for (Color c : {WHITE, BLACK})
                  for (PieceType pt = PAWN; pt <= KING; ++pt)
                      k ^= Zobrist::inHand[make_piece(c, pt)][0];
              return k;
          }();

          Key k = zeroHandKey;
          for (Color c : {WHITE, BLACK})
              for (int i = 0; i < Variant::POTION_TYPE_NB; ++i)
              {
                  PieceType pt = potion_piece(static_cast<Variant::PotionType>(i));
                  if (pt != NO_PIECE_TYPE)
                  {
                      Piece pc = make_piece(c, pt);
                      k ^= Zobrist::inHand[pc][0]
                         ^ Zobrist::inHand[pc][in_hand_zobrist_index(pieceCountInHand[c][pt])];
                  }
              }
          return k;
      }
  }

  Key k = 0;
  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
      {
          Piece pc = make_piece(c, pt);
          if (has_in_hand_zobrist(*this))
              k ^= Zobrist::inHand[pc][in_hand_zobrist_index(pieceCountInHand[c][pt])];
          if (capture_type() == PRISON || prison_pawn_promotion())
              k ^= Zobrist::inPrison[pc][in_hand_zobrist_index(pieceCountInPrison[~c][pt])];
      }

  return k;
}

Key Position::layout_key() const {
  Key k = 0;

  for (Bitboard b = pieces(); b; )
  {
      Square s = pop_lsb(b);
      k ^= Zobrist::psq[piece_on(s)][s];
  }

  for (Bitboard b = st->wallSquares; b; )
      k ^= Zobrist::wall[pop_lsb(b)];

  for (Bitboard b = st->deadSquares; b; )
      k ^= Zobrist::dead[pop_lsb(b)];

  for (Bitboard b = st->holeSquares; b; )
      k ^= Zobrist::hole[pop_lsb(b)];

  for (Bitboard b = st->promotionDeferred; b; )
      k ^= Zobrist::promotionDeferred[pop_lsb(b)];

  for (Bitboard b = st->lionTradeSquares; b; )
      k ^= Zobrist::lionTrade[pop_lsb(b)];

  k ^= st->pieceStateKey;

  return k;
}

Key Position::piece_state_key(Square s) const {
  Piece pc = piece_on(s);
  if (pc == NO_PIECE)
      return 0;

  Key k = var->is_oriented(type_of(pc)) ? Zobrist::orientation[orientation_on(s)][s] : 0;
  if (promotedPieces & s)
  {
      Piece fallback = make_piece(color_of(pc), main_promotion_pawn_type(color_of(pc)));
      Piece origin = unpromoted_piece_on(s);
      if (origin == NO_PIECE)
          origin = fallback;
      if (origin != fallback || (var->shogiStylePromotions && unpromoted_piece_on(s) != NO_PIECE)
          || (captures_to_hand() && !drop_loop()) || two_boards())
          k ^= Zobrist::promotionOrigin[origin][s];
  }
  return k;
}

Key Position::compute_piece_state_key() const {
  Key k = 0;
  // Gate availability changes legal moves even when the board is unchanged.
  if (gating() && !commit_gates())
      for (Color c : {WHITE, BLACK})
          for (Bitboard b = gates(c); b; )
              k ^= Zobrist::gate[c][pop_lsb(b)];

  for (PieceSet ps = var->orientedPieceTypes; ps; )
      for (Bitboard b = pieces(pop_lsb(ps)); b; )
      {
          Square s = pop_lsb(b);
          k ^= Zobrist::orientation[orientation_on(s)][s];
      }

  for (Bitboard b = promotedPieces; b; )
  {
      Square s = pop_lsb(b);
      Piece pc = piece_on(s);
      Piece fallback = make_piece(color_of(pc), main_promotion_pawn_type(color_of(pc)));
      Piece origin = unpromoted_piece_on(s);
      if (origin == NO_PIECE)
          origin = fallback;
      if (origin != fallback || (var->shogiStylePromotions && unpromoted_piece_on(s) != NO_PIECE)
          || (captures_to_hand() && !drop_loop()) || two_boards())
          k ^= Zobrist::promotionOrigin[origin][s];
  }

  return k;
}

bool Position::violates_same_player_board_repetition(Move m) const {

  if (var->samePlayerBoardRepetitionIllegalAtN <= 0)
      return false;

  StateInfo nextState;
  SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
  ScopedProbeMove probe(*this, m, nextState);

  int repetitions = 0;
  int end = captures_to_hand() ? st->pliesFromNull
                               : std::min(st->rule50, st->pliesFromNull);
  if (end >= 4)
  {
      StateInfo* stp = st->previous->previous;
      for (int i = 4; i <= end; i += 2)
      {
          stp = stp->previous->previous;
          if (stp->move != MOVE_NONE && stp->layoutKey == st->layoutKey
              && ++repetitions >= var->samePlayerBoardRepetitionIllegalAtN)
          {
              return true;
          }
      }
  }

  return false;
}


/// Position::init() initializes at startup the various arrays used to compute hash keys

void Position::init() {

  PRNG rng(1070372);

  constexpr int Df[2][4] = {{0, 1, 0, -1}, {1, 1, -1, -1}};
  constexpr int Dr[2][4] = {{1, 0, -1, 0}, {1, -1, -1, 1}};
  for (int diagonal = 0; diagonal < 2; ++diagonal)
      for (int orientation = 0; orientation < 4; ++orientation)
          for (Square s = SQ_A1; s <= SQ_MAX; ++s)
          {
              int f = int(file_of(s)) + Df[diagonal][orientation];
              int r = int(rank_of(s)) + Dr[diagonal][orientation];
              while (f >= FILE_A && f <= FILE_MAX && r >= RANK_1 && r <= RANK_MAX)
              {
                  LaserRay[diagonal][orientation][s] |= make_square(File(f), Rank(r));
                  f += Df[diagonal][orientation];
                  r += Dr[diagonal][orientation];
              }
          }

  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
          for (Square s = SQ_A1; s <= SQ_MAX; ++s)
              Zobrist::psq[make_piece(c, pt)][s] = rng.rand<Key>();

  for (Square s = SQ_A1; s <= SQ_MAX; ++s)
      Zobrist::enpassant[s] = rng.rand<Key>();

  for (int cr = NO_CASTLING; cr <= ANY_CASTLING; ++cr)
      Zobrist::castling[cr] = rng.rand<Key>();

  Zobrist::side = rng.rand<Key>();
  Zobrist::noPawns = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      Zobrist::pawnBare[c] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (int n = 0; n < CHECKS_NB; ++n)
          Zobrist::checks[c][n] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
          for (int n = 0; n < SQUARE_NB; ++n)
          {
              Zobrist::inHand[make_piece(c, pt)][n] = rng.rand<Key>();
              Zobrist::inPrison[make_piece(c, pt)][n] = rng.rand<Key>();
          }

  for (Color c : {WHITE, BLACK})
      for (File f = FILE_A; f <= FILE_MAX; ++f)
          for (int pt = 0; pt < PIECE_TYPE_NB; ++pt)
              Zobrist::committed[c][f][pt] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
      {
          for (Square s = SQ_A1; s <= SQ_MAX; ++s)
              Zobrist::potionZone[c][pt][s] = rng.rand<Key>();

          for (int bit = 0; bit < POTION_COOLDOWN_BITS; ++bit)
              Zobrist::potionCooldown[c][pt][bit] = rng.rand<Key>();
      }

  for (Square s = SQ_A1; s <= SQ_MAX; ++s)
  {
      Zobrist::wall[s] = rng.rand<Key>();
      Zobrist::dead[s] = rng.rand<Key>();
      Zobrist::hole[s] = rng.rand<Key>();
  }

  for (int i = NO_EG_EVAL; i < EG_EVAL_NB; ++i)
      Zobrist::endgame[i] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (int i = 0; i < Stockfish::Zobrist::MAX_ZOBRIST_POINTS; ++i)
          Zobrist::points[c][i] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (Square s = SQ_A1; s <= SQ_MAX; ++s)
          Zobrist::edgeInsertLock[c][s] = rng.rand<Key>();

  // Keep new state keys after the established sequence so adding them does not
  // perturb orthodox position keys and search signatures.
  for (int orientation = 0; orientation < 4; ++orientation)
      for (Square s = SQ_A1; s <= SQ_MAX; ++s)
          Zobrist::orientation[orientation][s] = rng.rand<Key>();

  for (Piece pc = W_PAWN; pc < PIECE_NB; ++pc)
      for (Square s = SQ_A1; s <= SQ_MAX; ++s)
          Zobrist::promotionOrigin[pc][s] = rng.rand<Key>();

  for (Square s = SQ_A1; s <= SQ_MAX; ++s)
      Zobrist::promotionDeferred[s] = rng.rand<Key>();

  for (Square s = SQ_A1; s <= SQ_MAX; ++s)
      Zobrist::lionTrade[s] = rng.rand<Key>();

  for (int i = 1; i < 3; ++i)
      Zobrist::passState[i] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (Square s = SQ_A1; s <= SQ_MAX; ++s)
          Zobrist::gate[c][s] = rng.rand<Key>();

  for (Color c : {WHITE, BLACK})
      for (int i = 0; i < Stockfish::Zobrist::MAX_ZOBRIST_AUTOMOVE_PHASE; ++i)
          Zobrist::autoMovePhase[c][i] = rng.rand<Key>();

  for (Square from = SQ_A1; from <= SQ_MAX; ++from)
      for (Square to = SQ_A1; to <= SQ_MAX; ++to)
      {
          int df = std::abs(int(file_of(to)) - int(file_of(from)));
          int dr = std::abs(int(rank_of(to)) - int(rank_of(from)));
          JumpMidpoint[from][to] = std::max(df, dr) == 2 && (df == 0 || dr == 0 || df == dr)
                                 ? make_square(File((int(file_of(from)) + int(file_of(to))) / 2),
                                               Rank((int(rank_of(from)) + int(rank_of(to))) / 2))
                                 : SQ_NONE;
      }

  // Prepare the cuckoo tables
  std::memset(cuckoo, 0, sizeof(cuckoo));
  std::memset(cuckooMove, 0, sizeof(cuckooMove));
  [[maybe_unused]] int count = 0;
  for (Color c : {WHITE, BLACK})
      for (PieceSet ps = CHESS_PIECES & ~piece_set(PAWN); ps;)
      {
      Piece pc = make_piece(c, pop_lsb(ps));
      for (Square s1 = SQ_A1; s1 <= SQ_MAX; ++s1)
          for (Square s2 = Square(s1 + 1); s2 <= SQ_MAX; ++s2)
              if ((type_of(pc) != PAWN) && (::Stockfish::attacks_bb(c, type_of(pc), s1, 0) & s2))
              {
                  Move move = make_move(s1, s2);
                  Key key = Zobrist::psq[pc][s1] ^ Zobrist::psq[pc][s2] ^ Zobrist::side;
                  int i = H1(key);
                  while (true)
                  {
                      std::swap(cuckoo[i], key);
                      std::swap(cuckooMove[i], move);
                      if (move == MOVE_NONE) // Arrived at empty slot?
                          break;
                      i = (i == H1(key)) ? H2(key) : H1(key); // Push victim to alternative slot
                  }
                  count++;
             }
      }
#if defined(VERY_LARGE_BOARDS)
  // Very-large boards have a higher cuckoo insertion count than LARGEBOARDS.
  // Keep this as a sanity bound to avoid overfitting to one exact board shape.
  assert(count >= 9344);
#elif defined(LARGEBOARDS)
  assert(count == 9344);
#else
  assert(count == 3668);
#endif
}

Key Position::material_key(EndgameEval e) const {
  return st->materialKey ^ reserve_key() ^ Zobrist::endgame[e];
}

Key Position::compute_material_key() const {

  Key key = 0;

  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
      {
          Piece pc = make_piece(c, pt);
          for (int cnt = 0; cnt < pieceCount[pc]; ++cnt)
              key ^= Zobrist::psq[pc][cnt];
      }

  return key;
}

bool Position::material_key_is_ok() const {
  return compute_material_key() == st->materialKey;
}


/// Position::set() initializes the position object with the given FEN string.
/// This function is not very robust - make sure that input FENs are correct,
/// this is assumed to be the responsibility of the GUI.

Position& Position::set(const Variant* v, const string& fenStr, bool isChess960, StateInfo* si, Thread* th, bool sfen) {
/*
   A FEN string defines a particular position using only the ASCII character set.

   A FEN string contains six fields separated by a space. The fields are:

   1) Piece placement (from white's perspective). Each rank is described, starting
      with rank 8 and ending with rank 1. Within each rank, the contents of each
      square are described from file A through file H. Following the Standard
      Algebraic Notation (SAN), each piece is identified by a single letter taken
      from the standard English names. White pieces are designated using upper-case
      letters ("PNBRQK") whilst Black uses lowercase ("pnbrqk"). Blank squares are
      noted using digits 1 through 8 (the number of blank squares), and "/"
      separates ranks.

   2) Active color. "w" means white moves next, "b" means black.

   3) Castling availability. If neither side can castle, this is "-". Otherwise,
      this has one or more letters: "K" (White can castle kingside), "Q" (White
      can castle queenside), "k" (Black can castle kingside), and/or "q" (Black
      can castle queenside).

   4) En passant target square (in algebraic notation). If there's no en passant
      target square, this is "-". If a pawn has just made a 2-square move, this
      is the position "behind" the pawn. Following X-FEN standard, this is recorded only
      if there is a pawn in position to make an en passant capture, and if there really
      is a pawn that might have advanced two squares.

   5) Halfmove clock. This is the number of halfmoves since the last pawn advance
      or capture. This is used to determine if a draw can be claimed under the
      fifty-move rule.

   6) Fullmove number. The number of the full move. It starts at 1, and is
      incremented after Black's move.
*/

  unsigned char col, token = 'w';
  std::istringstream ss(fenStr);

  std::memset(static_cast<void*>(this), 0, sizeof(Position));
  std::memset(static_cast<void*>(si), 0, sizeof(StateInfo));
  st = si;

  var = v;

  ss >> std::noskipws;

  Rank r = max_rank();
  Square sq = SQ_A1 + r * NORTH;
  auto read_symbol = [&](char first) {
      std::string symbol(1, first);
      if (Variant::is_piece_id_suffix(ss.peek()))
      {
          char suffix;
          ss >> suffix;
          symbol.push_back(suffix);
      }
      return symbol;
  };

  int commitFile = 0;
  int rank = 0;

  // 1. Piece placement
  while ((ss >> token) && !isspace(token))
  {
      if (std::isdigit(static_cast<unsigned char>(token)))
      {
          int steps = token - '0';
          while (true)
          {
              int next = ss.peek();
              if (next == std::char_traits<char>::eof()
                  || !std::isdigit(static_cast<unsigned char>(next)))
                  break;

               ss >> token;
               if (steps <= int(max_file()) + 1)
                   steps = 10 * steps + (token - '0');
               else
                   steps = int(max_file()) + 2;
           }
           if (commit_gates() && (rank == 0 || rank == max_rank() + 2))
               commitFile += steps;
           else
               sq += steps * EAST; // Advance the given number of files
      }

      else if (token == '/')
      {
          if(commit_gates())
          {
              if(rank != 0 && rank <= max_rank()){
                  sq += 2 * SOUTH + (FILE_MAX - max_file()) * EAST;
              }
              else if (rank == max_rank() + 1) {
                  sq = SQ_A1; // dummy to proceed with white musketeer pieces setup
              }
              ++rank;
              commitFile = 0;
          }
          else {
              sq = SQ_A1 + --r * NORTH;
          }
          if (!is_ok(sq))
              break;
      }

      // Stop before pieces in hand
      else if (token == '[')
          break;

      // Ignore pieces outside the board and wait for next / or [ to return to a valid state
      else if (!is_ok(sq) || file_of(sq) > max_file() || rank_of(sq) > r)
          continue;

      else if (token == '*')
      {
          if(commit_gates())
          {
              // musketeer
              ++commitFile;
          }
          else {
              // Wall square
              st->wallSquares |= sq;
              byTypeBB[ALL_PIECES] |= sq;
              ++sq;
          }
      }
      else if (token == '^')
      {
          // Dead square (neutral capturable blocker)
          st->deadSquares |= sq;
          byTypeBB[ALL_PIECES] |= sq;
          ++sq;
      }
      else if (token == '_')
      {
          // Hole square: inaccessible, but transparent to sliders and hoppers.
          st->holeSquares |= sq;
          ++sq;
      }

      else if (Variant::is_piece_id_start(token))
      {
          std::string symbol = read_symbol(token);
          Piece pc = piece_from_symbol(symbol);
          if (pc == NO_PIECE)
              continue;

          int orientation = 0;
          if (v->laserGame && ss.peek() == '(')
          {
              ss.get(); // consume '('
              if (std::isdigit(ss.peek()))
                  orientation = ss.get() - '0';
              if (ss.peek() == ')')
                  ss.get();
          }

          PieceType pt = type_of(pc);

          bool isPromoted = false;
          Piece unpromoted = NO_PIECE;
          if (ss.peek() == '~')
          {
              ss >> token;
              isPromoted = true;
              if (ss.peek() == ':')
              {
                  ss >> token;
                  if (Variant::is_piece_id_start(ss.peek()))
                  {
                      ss >> token;
                      unpromoted = piece_from_symbol(read_symbol(token));
                  }
              }
          }

          if (v->commitGates && (rank == 0 || rank == max_rank() + 2))
          {
              if (commitFile <= max_file())
                  commit_piece(pc, File(commitFile));
              ++commitFile;
          }
          else
          {
              put_piece(pc, sq, isPromoted, unpromoted, true);
              if (v->is_oriented(pt))
                  set_orientation(sq, orientation);
              ++sq;
          }
      }

      // Promoted shogi pieces
      else if (token == '+' && var->shogiStylePromotions && Variant::is_piece_id_start(ss.peek()))
      {
          ss >> token;
          std::string symbol = read_symbol(token);
          Piece promoted = piece_from_symbol(symbol);
          PieceType promotedType = promoted == NO_PIECE ? NO_PIECE_TYPE
                                                        : promoted_piece_type(type_of(promoted));
          if (promotedType == NO_PIECE_TYPE)
              continue;
          int orientation = 0;
          if (v->laserGame && ss.peek() == '(')
          {
              ss.get();
              if (std::isdigit(ss.peek()))
                  orientation = ss.get() - '0';
              if (ss.peek() == ')')
                  ss.get();
          }
          if (v->commitGates && (rank == 0 || rank == max_rank() + 2))
          {
              if (commitFile <= max_file())
                  commit_piece(promoted, File(commitFile));
              ++commitFile;
          }
          else
          {
              put_piece(make_piece(color_of(promoted), promotedType), sq, true, promoted, true);
              if (v->is_oriented(promotedType))
                  set_orientation(sq, orientation);
              ++sq;
          }
      }
  }
  // Pieces in hand
  if (!isspace(token)) {
      bool prison = false;
      while ((ss >> token) && !isspace(token)) {
          if (token == ']') {
              continue;
          } else if (token == '#') {
              prison = true;
              continue;
          } else if (Variant::is_piece_id_start(token)) {
              std::string symbol = read_symbol(token);
              Piece pc = piece_from_symbol(symbol);
              if (pc == NO_PIECE)
                  continue;
              if (prison)
                  add_to_prison(pc);
              else
                  add_to_hand(pc);
          }
      }
  }

  // Switch back to token-based parsing for the remaining FEN fields.
  ss >> std::skipws;

  // 2. Active color
  ss >> token;
  sideToMove = (token != (sfen ? 'w' : 'b') ? WHITE : BLACK);  // Invert colors for SFEN

  // 3-4. Skip parsing castling and en passant flags if not present
  st->epSquares = 0;
  st->castlingKingSquare[WHITE] = st->castlingKingSquare[BLACK] = SQ_NONE;
  ss >> std::ws;
  if (!std::isdigit(ss.peek()) && !sfen)
  {
      std::string castlingSpec;
      ss >> castlingSpec;

      Bitboard explicitGates[COLOR_NB] = {Bitboard(0), Bitboard(0)};
      bool hasExplicitGates = false;
      std::string legacyCastlingSpec = castlingSpec;

      // Optional extended syntax:
      //   <legacy-castling-and-gating>|<white-gating-mask>/<black-gating-mask>
      // where each mask has `files()` characters of 0/1.
      std::size_t sep = castlingSpec.find('|');
      if (sep != std::string::npos)
      {
          legacyCastlingSpec = castlingSpec.substr(0, sep);
          std::string maskSpec = castlingSpec.substr(sep + 1);
          std::size_t slash = maskSpec.find('/');
          if (slash != std::string::npos)
          {
              std::string whiteMask = maskSpec.substr(0, slash);
              std::string blackMask = maskSpec.substr(slash + 1);
              if (whiteMask.size() == std::size_t(files()) && blackMask.size() == std::size_t(files()))
              {
                  for (int i = 0; i < files(); ++i)
                  {
                      if (whiteMask[i] == '1')
                          explicitGates[WHITE] |= file_bb(File(i));
                      if (blackMask[i] == '1')
                          explicitGates[BLACK] |= file_bb(File(i));
                  }
                  hasExplicitGates = true;
              }
          }
      }

      // 3. Castling availability. Compatible with 3 standards: Normal FEN standard,
      // Shredder-FEN that uses the letters of the columns on which the rooks began
      // the game instead of KQkq and also X-FEN standard that, in case of Chess960,
      // if an inner rook is associated with the castling right, the castling tag is
      // replaced by the file letter of the involved rook, as for the Shredder-FEN.
      for (char castlingToken : legacyCastlingSpec)
      {
          token = castlingToken;
          Square rsq;
          Color c = std::islower(static_cast<unsigned char>(token)) ? BLACK : WHITE;

          token = char(std::toupper(static_cast<unsigned char>(token)));

          if (castling_enabled() && token == 'K')
              for (rsq = make_square(var->castlingRookKingsideFile, castling_rank(c)); (!(castling_rook_pieces(c) & type_of(piece_on(rsq))) || color_of(piece_on(rsq)) != c) && file_of(rsq) > FILE_A; --rsq) {}

          else if (castling_enabled() && token == 'Q')
              for (rsq = make_square(var->castlingRookQueensideFile, castling_rank(c)); (!(castling_rook_pieces(c) & type_of(piece_on(rsq))) || color_of(piece_on(rsq)) != c) && file_of(rsq) < max_file(); ++rsq) {}

          else if (token >= 'A' && token <= 'A' + max_file())
              rsq = make_square(File(token - 'A'), castling_rank(c));

          else
              continue;

          // Determine castling "king" position
          if (castling_enabled() && st->castlingKingSquare[c] == SQ_NONE)
          {
              Bitboard castlingKings = pieces(c, castling_king_piece(c)) & rank_bb(castling_rank(c));
              // Ambiguity resolution for 960 variants with more than one "king"
              // e.g., EAH means that an e-file king can castle with a- and h-file rooks
              st->castlingKingSquare[c] =  isChess960 && piece_on(rsq) == make_piece(c, castling_king_piece(c)) ? rsq
                                         : castlingKings && (!more_than_one(castlingKings) || isChess960) ? lsb(castlingKings)
                                         : make_square(castling_king_file(), castling_rank(c));
              // Skip invalid castling rights
              if (!(castlingKings & st->castlingKingSquare[c]))
                  st->castlingKingSquare[c] = SQ_NONE;
          }

          // Set gates (and skip castling rights)
          if (gating() && !commit_gates())
          {
              // Only add gates for occupied squares
              if (pieces(c) & rsq)
                  st->gatesBB[c] |= rsq;
              if ((token == 'K' || token == 'Q') && st->castlingKingSquare[c] != SQ_NONE)
                  st->gatesBB[c] |= st->castlingKingSquare[c];
              // Do not set castling rights for gates unless there are no pieces in hand,
              // which means that the file is referring to a chess960 castling right.
              else if (!seirawan_gating() || count_in_hand(c, ALL_PIECES) > 0 || captures_to_hand())
                  continue;
          }

          // Only add castling right if both king and rook are on expected squares
          if (   castling_enabled()
              && st->castlingKingSquare[c] != SQ_NONE
              && (castling_rook_pieces(c) & type_of(piece_on(rsq))) && color_of(piece_on(rsq)) == c)
              set_castling_right(c, rsq);
      }

      // Set castling rights for 960 gating variants
      if (gating() && castling_enabled())
          for (Color c : {WHITE, BLACK})
              if ((gates(c) & pieces(castling_king_piece(c))) && !castling_rights(c) && (!seirawan_gating() || count_in_hand(c, ALL_PIECES) > 0 || captures_to_hand()))
              {
                  Bitboard castling_rooks = gates(c) & pieces(c);
                  while (castling_rooks)
                  {
                      Square s = pop_lsb(castling_rooks);
                      if (castling_rook_pieces(c) & type_of(piece_on(s)))
                          set_castling_right(c, s);
                  }
              }

      // Extended FEN gating masks override implicit gate inference when provided.
      if (hasExplicitGates && gating() && !commit_gates())
          for (Color c : {WHITE, BLACK})
              st->gatesBB[c] = explicitGates[c] & pieces(c);

      // counting limit
      ss >> std::ws;
      if (counting_rule() && std::isdigit(ss.peek()))
          ss >> st->countingLimit;

      // 4. En passant square.
      // Ignore if square is invalid or not on side to move relative rank 6.
      else
      {
          std::string epSpec;
          ss >> epSpec;
          if (epSpec == "-")
              epSpec.clear();

          for (std::size_t i = 0; i < epSpec.size();)
          {
              col = epSpec[i++];
              if (col < 'a' || col > 'a' + max_file())
                  break;

              std::string rankDigits;
              while (i < epSpec.size() && std::isdigit(static_cast<unsigned char>(epSpec[i])))
              {
                  rankDigits.push_back(epSpec[i++]);
              }
              if (rankDigits.empty())
                  break;

              int rankNumber = 0;
              bool rankOverflow = false;
              for (char d : rankDigits)
              {
                  int digit = d - '0';
                  if (rankNumber > (std::numeric_limits<int>::max() - digit) / 10)
                  {
                      rankOverflow = true;
                      break;
                  }
                  rankNumber = rankNumber * 10 + digit;
              }
              if (rankOverflow)
                  continue;
              if (rankNumber < 1 || rankNumber > max_rank() + 1)
                  continue;

              Square epSquare = make_square(File(col - 'a'), Rank(rankNumber - 1));
#ifdef LARGEBOARDS
              // Consider different rank numbering in CECP
              if (max_rank() == RANK_10 && CurrentProtocol == XBOARD)
                  epSquare += NORTH;
#endif

              if (valid_en_passant_square(epSquare, sideToMove))
                  st->epSquares |= epSquare;
          }
      }
  }

  // Check counter for nCheck
  ss >> std::skipws >> token >> std::noskipws;

  if (check_counting())
  {
      if (ss.peek() == '+')
      {
          st->checksRemaining[WHITE] = CheckCount(std::max(token - '0', 0));
          ss >> token >> token;
          st->checksRemaining[BLACK] = CheckCount(std::max(token - '0', 0));
      }
      else
      {
          // If check count is not provided, assume that the next check wins
          st->checksRemaining[WHITE] = CheckCount(1);
          st->checksRemaining[BLACK] = CheckCount(1);
          ss.putback(token);
      }
  }
  else
      ss.putback(token);

  // 5-6. Halfmove clock and fullmove number
  if (sfen)
  {
      // Pieces in hand for SFEN
      int handCount = 1;
      while ((ss >> token) && !isspace(token))
      {
          if (token == '-')
              continue;
          else if (std::isdigit(static_cast<unsigned char>(token)))
          {
              handCount = token - '0';
              while (std::isdigit(ss.peek()) && ss >> token) {
                  if (handCount <= 1000)
                      handCount = 10 * handCount + (token - '0');
                  else
                      handCount = 1001;
              }
          }
          else if (Variant::is_piece_id_start(token))
          {
              std::string symbol = read_symbol(token);
              Piece pc = piece_from_symbol(symbol);
              if (pc == NO_PIECE)
                  continue;
              for (int i = 0; i < handCount; i++)
                  add_to_hand(pc);
              handCount = 1;
          }
      }
      // Move count is in ply for SFEN
      ss >> std::skipws >> gamePly;
      gamePly = std::max(gamePly - 1, 0);
  }
  else
  {
      ss >> std::skipws >> st->rule50 >> gamePly;

      // Convert from fullmove starting from 1 to gamePly starting from 0,
      // handle also common incorrect FEN with fullmove = 0.
      gamePly = std::max(2 * (gamePly - 1), 0) + (sideToMove == BLACK);
  }

  // counting rules
  if (st->countingLimit && st->rule50)
  {
      st->countingPly = st->rule50;
      st->rule50 = 0;
  }

  // Lichess-style counter for 3check
  if (check_counting())
  {
      // Peek before consuming: swallowing a non-'+' token would eat the
      // first token of a trailing {points} or potion field.
      ss >> std::ws;
      if (ss.peek() == '+')
      {
          ss >> token;
          ss >> token;
          st->checksRemaining[WHITE] = CheckCount(std::max(3 - (token - '0'), 0));
          ss >> token >> token;
          st->checksRemaining[BLACK] = CheckCount(std::max(3 - (token - '0'), 0));
      }
  }

  st->pointsCount[WHITE] = 0;
  st->pointsCount[BLACK] = 0;
  if (var->pointsCounting)
  {
      ss >> std::ws;
      if (ss.peek() == '{')
      {
          char openBrace = 0, closeBrace = 0;
          int whitePoints = 0, blackPoints = 0;
          if (ss >> openBrace >> whitePoints >> blackPoints >> closeBrace
              && openBrace == '{' && closeBrace == '}')
          {
              st->pointsCount[WHITE] = non_negative_points(whitePoints);
              st->pointsCount[BLACK] = non_negative_points(blackPoints);
          }
      }
  }

  if (potions_enabled())
  {
      ss >> std::ws;
      std::string potionSpec;
      if (ss.peek() == 'f' || ss.peek() == 'j' || ss.peek() == 'w' || ss.peek() == 'b' || ss.peek() == '-')
          ss >> potionSpec;

      if (!potionSpec.empty() && potionSpec != "-")
      {
          if (potionSpec.front() == ',' || potionSpec.back() == ',')
              ss.setstate(std::ios::failbit);
          else
          {
              Bitboard parsedPotionZones[COLOR_NB][Variant::POTION_TYPE_NB] = {};
              bool seenPotionZone[COLOR_NB][Variant::POTION_TYPE_NB] = {};
              bool potionZonesValid = true;
              std::istringstream zones(potionSpec);
              std::string zoneSpec;
              while (std::getline(zones, zoneSpec, ','))
              {
                  Color zoneColor = ~sideToMove;
                  size_t offset = 0;
                  if (zoneSpec.size() > 1 && (zoneSpec[0] == 'w' || zoneSpec[0] == 'b'))
                  {
                      zoneColor = zoneSpec[0] == 'w' ? WHITE : BLACK;
                      offset = 1;
                  }
                  if (zoneSpec.size() <= offset + 2 || zoneSpec[offset + 1] != ':'
                      || (zoneSpec[offset] != 'f' && zoneSpec[offset] != 'j'))
                  {
                      potionZonesValid = false;
                      break;
                  }
                  const Variant::PotionType potion = zoneSpec[offset] == 'f'
                                                    ? Variant::POTION_FREEZE
                                                    : Variant::POTION_JUMP;
                  if (seenPotionZone[zoneColor][potion])
                  {
                      potionZonesValid = false;
                      break;
                  }
                  seenPotionZone[zoneColor][potion] = true;

                  Square zoneCenter = parse_fen_square(*this, zoneSpec.substr(offset + 2));
                  if (!is_ok(zoneCenter))
                  {
                      potionZonesValid = false;
                      break;
                  }
                  if (potion == Variant::POTION_FREEZE)
                      parsedPotionZones[zoneColor][potion] = freeze_zone_from_square(zoneCenter);
                  else
                      parsedPotionZones[zoneColor][potion] = square_bb(zoneCenter);
              }
              if (potionZonesValid)
                  std::memcpy(st->potionZones, parsedPotionZones, sizeof(parsedPotionZones));
              else
                  ss.setstate(std::ios::failbit);
          }
      }

      ss >> std::ws;
      if (ss.peek() == '<')
      {
          char open = 0;
          ss >> open;
          std::string cooldownSpec;
          if (std::getline(ss, cooldownSpec, '>') && !ss.eof())
          {
              std::array<int, 4> vals = {0, 0, 0, 0};
              if (parse_potion_cooldowns(cooldownSpec, vals))
              {
                  int maxCooldown = (1 << POTION_COOLDOWN_BITS) - 1;
                  st->potionCooldown[WHITE][Variant::POTION_FREEZE] = std::min(vals[0], maxCooldown);
                  st->potionCooldown[WHITE][Variant::POTION_JUMP]   = std::min(vals[1], maxCooldown);
                  st->potionCooldown[BLACK][Variant::POTION_FREEZE] = std::min(vals[2], maxCooldown);
                  st->potionCooldown[BLACK][Variant::POTION_JUMP]   = std::min(vals[3], maxCooldown);
              }
              else
              {
                  std::cerr << "Invalid potion cooldown specification in FEN: '<" << cooldownSpec << ">'."
                            << std::endl;
                  ss.setstate(std::ios::failbit);
              }
          }
          else
              ss.setstate(std::ios::failbit);
      }
  }

  // Optional deferred-promotion field emitted by fen() (" D:sq,sq,...").
  // Only parsed for promotion-decline variants; absence means no deferred
  // squares (backward compatible). A malformed field is reported and drops
  // all extended history (both D: and T:): the stream is recovered so the
  // following field is still diagnosed, but neither field is trusted, since
  // a partially loaded history (e.g. valid T: after malformed D:) would
  // change Lion retaliation and promotion legality.
  bool historyOk = true;
  if (var->promotionDeclineRule && !parse_optional_square_list(*this, ss, 'D', st->promotionDeferred))
  {
      std::cerr << "Invalid deferred-promotion field in FEN; ignoring extended history." << std::endl;
      historyOk = false;
      ss.clear();
  }

  // Optional Lion-trade field emitted by fen() (" T:sq,sq,..."). Only parsed
  // for lion-capture variants; absence means no restriction (backward
  // compatible, and the normal case for a fresh FEN with no preceding move).
  if (var->lionCapturingRule && !parse_optional_square_list(*this, ss, 'T', st->lionTradeSquares))
  {
      std::cerr << "Invalid lion-trade field in FEN; ignoring extended history." << std::endl;
      historyOk = false;
      ss.clear();
  }
  if (!historyOk)
  {
      st->promotionDeferred = Bitboard(0);
      st->lionTradeSquares = Bitboard(0);
  }

  chess960 = isChess960 || v->chess960;
  tsumeMode = Options["TsumeMode"];
  thisThread = th;
  updatePawnCheckZone();
  set_state(st);

  assert(pos_is_ok());

  return *this;
}


/// Position::set_castling_right() is a helper function used to set castling
/// rights given the corresponding color and the rook starting square.

void Position::set_castling_right(Color c, Square rfrom, bool saveUndo) {

  assert(st->castlingKingSquare[c] != SQ_NONE);
  if (saveUndo && !st->castlingGeometryChanged)
  {
      std::copy(std::begin(castlingRightsMask), std::end(castlingRightsMask), std::begin(st->castlingRightsMask));
      std::copy(std::begin(castlingRookSquare), std::end(castlingRookSquare), std::begin(st->castlingRookSquare));
      std::copy(std::begin(castlingPath), std::end(castlingPath), std::begin(st->castlingPath));
      st->castlingGeometryChanged = true;
  }
  Square kfrom = st->castlingKingSquare[c];
  CastlingRights cr = c & (kfrom < rfrom ? KING_SIDE: QUEEN_SIDE);

  st->castlingRights |= cr;
  castlingRightsMask[kfrom] |= cr;
  castlingRightsMask[rfrom] |= cr;
  castlingRookSquare[cr] = rfrom;

  Square kto, rto;
  castling_destinations(c, kfrom, rfrom, kto, rto);

  castlingPath[cr] =   (between_bb(rfrom, rto) | between_bb(kfrom, kto))
                    & ~(kfrom | rfrom);

}


/// Position::set_check_info() sets king attacks to detect if a move gives check

void Position::set_check_info(StateInfo* si) const {

  std::fill_n(si->checkSquares, PIECE_TYPE_NB, Bitboard(0));
  auto init_pseudo_royal_state = [&]() {
      si->jcsaCheck = false;
      si->pseudoRoyalCandidates = 0;
      si->pseudoRoyals = 0;
      if (pseudo_royal_types())
      {
          for (PieceSet ps = pseudo_royal_types(); ps;)
          {
              PieceType pt = pop_lsb(ps);
              si->pseudoRoyalCandidates |= pieces(pt);
              if (count(sideToMove, pt) <= pseudo_royal_count())
                  si->pseudoRoyals |= pieces(sideToMove, pt);
              if (count(~sideToMove, pt) <= pseudo_royal_count())
                  si->pseudoRoyals |= pieces(~sideToMove, pt);
          }
      }
      if (var->chasingRule == ALL_ATTACKS_CHASING && var->perpetualCheckIllegal)
      {
          si->jcsaCheck = bool(si->evasionCheckersBB);
          if (allow_checks())
          {
              Bitboard royals = si->pseudoRoyalCandidates & pieces(sideToMove);
              // With both King and Prince, either may be sacrificed;
              // attacking one is not a check on the surviving royal.
              if (royals && !more_than_one(royals))
                  si->jcsaCheck |= bool(attackers_to(lsb(royals), ~sideToMove));
          }
      }
  };

  if (topology_wraps())
  {
      si->blockersForKing[WHITE] = si->blockersForKing[BLACK] = 0;
      si->pinners[WHITE] = si->pinners[BLACK] = 0;

      Square ksq = royal_square(~sideToMove);
      si->nonSlidingRiders = 0;

      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          PieceType movePt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(movePt);
          si->checkSquares[pt] = 0;

          if (ksq != SQ_NONE)
          {
              const bool reverseCandidates = pt <= KING
                  && !(pieceMap.generic_attack_assembly_types() & piece_set(movePt))
                  && !(AttackRiderTypes[movePt] & ASYMMETRICAL_RIDERS)
                  && !pi->has_lame_capture()
                  && !pi->has_hopper_like_capture()
                  && !pi->has_nonstandard_pawn_movement();
              Bitboard candidates = reverseCandidates
                                  ? attacks_from<false, false>(~sideToMove, pt, ksq, Bitboard(0)) & board_bb()
                                  : board_bb();
              while (candidates)
              {
                  Square s = pop_lsb(candidates);
                  if (attacks_from(sideToMove, pt, s) & ksq)
                      si->checkSquares[pt] |= s;
              }
          }

          if ((AttackRiderTypes[movePt] & NON_SLIDING_RIDERS) || pi->has_lame_capture() || pi->has_hopper_like_capture())
              si->nonSlidingRiders |= pieces(pt);
      }

      si->shak = si->evasionCheckersBB & (byTypeBB[KNIGHT] | byTypeBB[ROOK] | byTypeBB[BERS]);
      si->bikjang = false;
      si->chased = Bitboard(0);
      si->legalCapture = NO_VALUE;
      si->legalEnPassant = NO_VALUE;
      init_pseudo_royal_state();
      return;
  }

  si->blockersForKing[WHITE] = slider_blockers(pieces(BLACK), count<KING>(WHITE) == 1 ? square<KING>(WHITE) : SQ_NONE, si->pinners[BLACK], BLACK);
  si->blockersForKing[BLACK] = slider_blockers(pieces(WHITE), count<KING>(BLACK) == 1 ? square<KING>(BLACK) : SQ_NONE, si->pinners[WHITE], WHITE);

  Square ksq = royal_square(~sideToMove);
  Bitboard occupied = pieces();

  // For unused piece types, the check squares are left uninitialized
  if (fast_attacks())
  {
      const bool hasKing = ksq != SQ_NONE;
      const Bitboard pawnAttacks = hasKing ? pawn_attacks_bb(~sideToMove, ksq) : Bitboard(0);
      const Bitboard knightAttacks = hasKing ? this->attacks_bb<KNIGHT>(ksq) : Bitboard(0);
      const Bitboard bishopAttacks = hasKing ? this->attacks_bb<BISHOP>(ksq, occupied) : Bitboard(0);
      const Bitboard rookAttacks = hasKing ? this->attacks_bb<ROOK>(ksq, occupied) : Bitboard(0);
      const Bitboard kingAttacks = hasKing ? this->attacks_bb<KING>(ksq) : Bitboard(0);
      const Bitboard queenAttacks = bishopAttacks | rookAttacks;

      si->checkSquares[PAWN] = pawnAttacks;
      si->checkSquares[KNIGHT] = knightAttacks;
      si->checkSquares[BISHOP] = bishopAttacks;
      si->checkSquares[ROOK] = rookAttacks;
      si->checkSquares[QUEEN] = queenAttacks;
      si->checkSquares[KING] = kingAttacks;
      si->checkSquares[COMMONER] = kingAttacks;
      si->checkSquares[ARCHBISHOP] = bishopAttacks | knightAttacks;
      si->checkSquares[CHANCELLOR] = rookAttacks | knightAttacks;
      si->checkSquares[IMMOBILE_PIECE] = Bitboard(0);

      si->nonSlidingRiders = 0;
  }
  else
  {
      si->nonSlidingRiders = 0;
      if (ksq == SQ_NONE)
          for (PieceSet ps = piece_types(); ps;)
              si->checkSquares[pop_lsb(ps)] = Bitboard(0);
      else
      {
          for (PieceSet ps = piece_types(); ps;)
          {
              PieceType pt = pop_lsb(ps);
              PieceType movePt = effective_piece_type(pt);
              const PieceInfo* pi = pieceMap.get(movePt);
              if ((AttackRiderTypes[movePt] & ASYMMETRICAL_RIDERS)
                  || (pi->has_custom_lame_capture() && !topology_wraps()))
                  // For asymmetrical riders and unwrapped custom lame leapers, use true
                  // forward attack tests from retro candidates so checkSquares matches attacks_bb().
                  si->checkSquares[pt] = retro_asymmetric_check_squares(*this, sideToMove, movePt, ksq, occupied);
              else
              {
                  si->checkSquares[pt] = attacks_bb(~sideToMove, movePt, ksq, occupied);
                  if (pi->has_custom_lame_capture())
                      si->checkSquares[pt] |= retro_lame_check_squares(*this, sideToMove, pt, ksq, occupied);
              }
              // Collect special piece types that require slower check and evasion detection
              if ((AttackRiderTypes[movePt] & NON_SLIDING_RIDERS) || pi->has_lame_capture() || pi->has_hopper_like_capture())
                  si->nonSlidingRiders |= pieces(pt);
          }
      }
  }
  si->shak = si->evasionCheckersBB & (byTypeBB[KNIGHT] | byTypeBB[ROOK] | byTypeBB[BERS]);
  si->bikjang = var->bikjangRule && ksq != SQ_NONE ? bool(attacks_bb(sideToMove, ROOK, ksq, pieces()) & pieces(sideToMove, KING)) : false;
  si->chased = var->chasingRule ? chased() : Bitboard(0);
  si->legalCapture = NO_VALUE;
  si->legalEnPassant = NO_VALUE;
  init_pseudo_royal_state();

}


/// Position::set_state() computes the hash keys of the position, and other
/// data that once computed is updated incrementally as moves are made.
/// The function is only used when a new position is set up, and to verify
/// the correctness of the StateInfo data when running in debug mode.

void Position::recompute_state_hashes_and_material(StateInfo* si) const {

  si->key = si->materialKey = 0;
  si->pawnKey = Zobrist::noPawns;
  si->nonPawnMaterial[WHITE] = si->nonPawnMaterial[BLACK] = VALUE_ZERO;

  set_check_info(si);

  for (Bitboard b = pieces(); b; )
  {
      Square s = pop_lsb(b);
      Piece pc = piece_on(s);
      si->key ^= Zobrist::psq[pc][s];

      if (!pc)
          si->key ^= (si->deadSquares & s) ? Zobrist::dead[s] : Zobrist::wall[s];

      else if (type_of(pc) == PAWN)
          si->pawnKey ^= Zobrist::psq[pc][s];

      else if (type_of(pc) != KING)
          si->nonPawnMaterial[color_of(pc)] += PieceValue[MG][pc];
  }

  for (Bitboard b = si->holeSquares; b; )
      si->key ^= Zobrist::hole[pop_lsb(b)];

  for (Bitboard b = si->epSquares; b; )
      si->key ^= Zobrist::enpassant[pop_lsb(b)];

  if (sideToMove == BLACK)
      si->key ^= Zobrist::side;

  xor_crush_phase(si->key, gamePly, var->crushTurns, var->crushLimit);

  si->key ^= Zobrist::castling[si->castlingRights];

  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
      {
          Piece pc = make_piece(c, pt);

          for (int cnt = 0; cnt < pieceCount[pc]; ++cnt)
              si->materialKey ^= Zobrist::psq[pc][cnt];

          if (has_in_hand_zobrist(*this))
              si->key ^= Zobrist::inHand[pc][in_hand_zobrist_index(pieceCountInHand[c][pt])];

          if (capture_type() == PRISON || prison_pawn_promotion())
          {
              int n = std::clamp(pieceCountInPrison[~c][pt], 0, SQUARE_NB - 1);
              si->key ^= Zobrist::inPrison[pc][n];
          }
      }

  if (potions_enabled())
      for (Color c : {WHITE, BLACK})
          for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
          {
              Variant::PotionType potion = static_cast<Variant::PotionType>(pt);
              if (potion_piece(potion) == NO_PIECE_TYPE)
                  continue;

              xor_potion_zone(si->key, c, potion, si->potionZones[c][pt]);
              xor_potion_cooldown(si->key, c, potion, si->potionCooldown[c][pt]);
          }

  if (commit_gates())
      for (Color c : {WHITE, BLACK})
          for (File f = FILE_A; f <= max_file(); ++f)
              xor_committed_gate(si->key, c, f, committed_piece_type(c, f));

  if (check_counting())
      for (Color c : {WHITE, BLACK})
          si->key ^= Zobrist::checks[c][si->checksRemaining[c]];

  if (has_auto_move())
      for (Color c : {WHITE, BLACK}) {
          assert(0 <= si->autoMoveCount[c] && si->autoMoveCount[c] <= var->autoMoveN);
          si->key ^= Zobrist::autoMovePhase[c][si->autoMoveCount[c]];
      }

  if (var->pointsCounting)
      for (Color c : {WHITE, BLACK})
          xor_points_bucket(si->key, c, si->pointsCount[c]);

  if (edge_insert_opponent_ejection_lock())
      for (Color c : {WHITE, BLACK})
          xor_edge_insert_locks(si->key, c, si->edgeInsertLocks[c]);

  for (Bitboard b = si->promotionDeferred; b; )
      si->key ^= Zobrist::promotionDeferred[pop_lsb(b)];

  for (Bitboard b = si->lionTradeSquares; b; )
      si->key ^= Zobrist::lionTrade[pop_lsb(b)];

  if (var->doublePassEndsGame && !wall_or_move())
      if (int state = pass_state(si))
          si->key ^= Zobrist::passState[state];

  si->pieceStateKey = compute_piece_state_key();
  si->key ^= si->pieceStateKey;

  si->reserveKey = reserve_key();
  si->layoutKey = layout_key();
}

void Position::set_state(StateInfo* si) const {

  si->evasionCheckersBB = compute_evasion_checkers_bb(sideToMove);
  si->move = MOVE_NONE;
  si->removedGatingType = NO_PIECE_TYPE;
  si->removedCastlingGatingType = NO_PIECE_TYPE;
  si->capturedGatingType = NO_PIECE_TYPE;
  si->captured.clear();
  si->dead.clear();
  si->transforms.clear();
  si->claimedSquares = 0;
  si->pendingClaimPass = false;
  // Every played ply, including a pass, consumes one side's turn. The FEN
  // move number therefore restores the automatic-movement cycle on load.
  if (has_auto_move())
  {
      si->autoMoveCount[WHITE] = (gamePly / 2 + (gamePly & 1)) % (var->autoMoveN + 1);
      si->autoMoveCount[BLACK] = (gamePly / 2) % (var->autoMoveN + 1);
  }
  si->dropHandColor = COLOR_NB;
  si->forcedJumpSquare = SQ_NONE;
  si->forcedJumpHasFollowup = false;
  si->forcedJumpStep = 0;

  recompute_state_hashes_and_material(si);
  si->checkersBB = compute_checkers_bb(sideToMove);
  si->repetition = 0;

}

void Position::refresh_state_derived(StateInfo* si) const {

  si->evasionCheckersBB = compute_evasion_checkers_bb(sideToMove);
  recompute_state_hashes_and_material(si);
  si->checkersBB = compute_checkers_bb(sideToMove, si->evasionCheckersBB);
}

Bitboard Position::compute_checkers_bb(Color side) const {

  return compute_checkers_bb(side, compute_evasion_checkers_bb(side));
}

Bitboard Position::compute_checkers_bb(Color side, Bitboard evasionCheckers) const {

  Bitboard checkers = evasionCheckers;

  if (!allow_checks())
  {
      if (pseudo_royal_types())
          checkers |= checked_pseudo_royals(side);
      if (anti_royal_types())
          checkers |= checked_anti_royals(side);
  }

  return checkers;
}

Bitboard Position::compute_evasion_checkers_bb(Color side) const {

  // Fairy-Stockfish-X split from upstream-style broad checkersBB:
  // this tracks only king-evasion state that should drive EVASIONS, mate/stalemate,
  // null-move, and perpetual-check semantics.
  Square royalSq = royal_square(side);
  if (royalSq == SQ_NONE && var->bikjangRule && count<KING>(side) == 1)
      royalSq = square<KING>(side);
  Bitboard checkers = !allow_checks() && royalSq != SQ_NONE
                    ? attackers_to_king(royalSq, ~side)
                    : Bitboard(0);

  // Evasion machinery requires a royal square (between_bb/asserts below);
  // a royal-less side has no king-evasion state even with blast-passive types.
  if (!allow_checks() && royalSq != SQ_NONE && var->blastPassiveTypes)
      checkers |= passive_blast_checkers(side, pieces());

  return checkers;
}

std::array<Bitboard, COLOR_NB> Position::passive_blast_burners(Bitboard occupied) const {

  std::array<Bitboard, COLOR_NB> burners = { Bitboard(0), Bitboard(0) };
  PieceSet passiveTypes = var->blastPassiveTypes;

  while (passiveTypes)
  {
      PieceType pt = pop_lsb(passiveTypes);
      burners[WHITE] |= pieces(WHITE, pt) & occupied;
      burners[BLACK] |= pieces(BLACK, pt) & occupied;
  }

  return burners;
}

Bitboard Position::passive_blast_removal_mask(const std::array<Bitboard, COLOR_NB>& passiveBurners, Bitboard occupied) const {

  Bitboard removal = Bitboard(0);
  Bitboard burnImmune = blast_immune_bb();

  for (Color c : {WHITE, BLACK})
  {
      Bitboard burners = passiveBurners[c];
      while (burners)
      {
          Square sq = pop_lsb(burners);
          removal |= blast_pattern(sq) & occupied & pieces(~c) & ~burnImmune;
      }
  }

  return removal;
}


/// Position::set() is an overload to initialize the position object with
/// the given endgame code string like "KBPKN". It is mainly a helper to
/// get the material key out of an endgame code.

Position& Position::set(const string& code, Color c, StateInfo* si) {

  size_t v_pos = code.find('v');
  size_t k_pos = code.find('K', 1);
  size_t split_pos = (v_pos != string::npos) ? v_pos : (k_pos != string::npos ? k_pos : code.length());

  string sides[] = {
      (split_pos < code.length()) ? code.substr(v_pos != string::npos ? v_pos + 1 : k_pos) : "",      // Weak
      code.substr(0, split_pos) // Strong
  };

  assert(sides[0].length() > 0 && sides[0].length() < 8);
  assert(sides[1].length() > 0 && sides[1].length() < 8);

  std::transform(sides[c].begin(), sides[c].end(), sides[c].begin(), [](unsigned char ch) { return char(std::tolower(ch)); });

  string fenStr =  sides[0] + "///////" + sides[1] + " w - - 0 10";

  return set(variants.get("fairy"), fenStr, false, si, nullptr);
}


/// Position::fen() returns a FEN representation of the position. In case of
/// Chess960 the Shredder-FEN notation is used. This is mainly a debugging function.

string Position::fen(bool sfen, bool showPromoted, int countStarted, std::string holdings, Bitboard fogArea) const {

  int emptyCnt;
  std::ostringstream ss;
  Color fenSideToMove = st->pendingClaimPass ? ~sideToMove : sideToMove;
  auto append_piece_symbols = [&](Piece piece, int count) {
      const std::string& symbol = piece_symbol(piece);
      for (int i = 0; i < count; ++i)
          ss << symbol;
  };
  if(commit_gates()){
      for(File f = FILE_A; f <= max_file(); ++f){
          if(has_committed_piece(BLACK, f)) ss << piece_symbol(make_piece(BLACK, committedGates[BLACK][f]));
          else ss << "*";
      }
      ss << "/";
  }

  for (Rank r = max_rank(); r >= RANK_1; --r)
  {
      emptyCnt = 0;
      for (File f = FILE_A; f <= max_file(); ++f)
      {
          Square s = make_square(f, r);
          bool hasPiece = bool(pieces() & s);
          bool hasWall = bool(st->wallSquares & s);
          bool hasDead = bool(st->deadSquares & s);
          bool hasHole = bool(st->holeSquares & s);
          bool hidden = bool(fogArea & s);

          if (!hasPiece && !hasWall && !hasDead && !hasHole && !hidden)
          {
              ++emptyCnt;
              continue;
          }

          if (emptyCnt)
          {
              ss << emptyCnt;
              emptyCnt = 0;
          }

          if (hasDead || hasWall || hasHole || hidden)
              ss << (hasDead ? "^" : hasWall ? "*" : hasHole ? "_" : "*");
          else if (var->shogiStylePromotions && unpromoted_piece_on(s))
          {
              // Promoted shogi pieces, e.g., +r for dragon
              ss << "+" << piece_symbol(unpromoted_piece_on(s));
              PieceType pt = type_of(piece_on(s));
              if (var->is_oriented(pt))
                  ss << "(" << orientation_on(s) << ")";
          }
          else
          {
              Piece pc = piece_on(s);
              PieceType pt = type_of(pc);
              ss << piece_symbol(pc);
              if (var->is_oriented(pt))
                  ss << "(" << orientation_on(s) << ")";

              // Set promoted pieces
              Piece origin = unpromoted_piece_on(s);
              Piece fallback = make_piece(color_of(pc), main_promotion_pawn_type(color_of(pc)));
              bool showPromotion = is_promoted(s)
                                && (((captures_to_hand() && !drop_loop()) || two_boards() || showPromoted)
                                    || (origin != NO_PIECE && origin != fallback));
              if (showPromotion)
              {
                  ss << "~";
                  if (origin != NO_PIECE && origin != fallback)
                      ss << ":" << piece_symbol(origin);
              }
          }
      }

      if (emptyCnt)
          ss << emptyCnt;

      if (r > RANK_1)
          ss << '/';
  }
  if(commit_gates()){
      ss << "/";
      for(File f = FILE_A; f <= max_file(); ++f){
          if(has_committed_piece(WHITE, f)) ss << piece_symbol(make_piece(WHITE, committedGates[WHITE][f]));
          else ss << "*";
      }
  }
  // SFEN
  if (sfen)
  {
      ss << (fenSideToMove == WHITE ? " b " : " w ");
      for (Color c : {WHITE, BLACK})
          for (PieceType pt = KING; pt >= PAWN; --pt)
              if (pieceCountInHand[c][pt] > 0)
              {
                  if (pieceCountInHand[c][pt] > 1)
                      ss << pieceCountInHand[c][pt];
                  ss << piece_symbol(make_piece(c, pt));
              }
      if (count_in_hand(ALL_PIECES) == 0)
          ss << '-';
      ss << " " << gamePly + 1;
      // Extended SFEN: preserve lion-family history that standard SFEN cannot
      // represent. Appended only when set, so ordinary positions are unaffected.
      if (var->promotionDeclineRule)
          append_fen_square_list(ss, 'D', st->promotionDeferred);
      if (var->lionCapturingRule)
          append_fen_square_list(ss, 'T', st->lionTradeSquares);
      return ss.str();
  }

  // pieces in hand
  // Keep reserve state in FEN whenever it affects legality/search state, even
  // if literal drop moves are disabled (e.g. reserve-backed promotions).
  if (   !free_drops()
      && (   piece_drops()
          || seirawan_gating()
          || potions_enabled()
          || capture_type() == PRISON
          || var->promotionRequireInHand
          || var->promotionConsumeInHand)
      && !commit_gates())
  {
      ss << '[';
      if (holdings != "-") {
          ss << holdings;
      } else {
          for (Color c: {WHITE, BLACK})
              for (PieceType pt = KING; pt >= PAWN; --pt) {
                  assert(pieceCountInHand[c][pt] >= 0);
                  append_piece_symbols(make_piece(c, pt), pieceCountInHand[c][pt]);
              }
          if (capture_type() == PRISON &&
              (count_in_prison(WHITE, ALL_PIECES) > 0 || count_in_prison(BLACK, ALL_PIECES) > 0)) {
              ss << '#';
              for (Color c: {BLACK, WHITE})
                  for (PieceType pt = KING; pt >= PAWN; --pt) {
                      assert(pieceCountInPrison[c][pt] >= 0);
                      int n = pieceCountInPrison[c][pt];
                      if (n > 0)
                          append_piece_symbols(make_piece(~c, pt), n);
                  }
          }
      }
      ss << ']';
  }

  ss << (fenSideToMove == WHITE ? " w " : " b ");

  // Disambiguation for chess960 "king" square
  if (chess960 && can_castle(WHITE_CASTLING) && popcount(pieces(WHITE, castling_king_piece(WHITE)) & rank_bb(castling_rank(WHITE))) > 1)
      ss << char('A' + file_of(castling_king_square(WHITE)));

  if (can_castle(WHITE_OO))
      ss << (chess960 ? char('A' + file_of(castling_rook_square(WHITE_OO ))) : 'K');

  if (can_castle(WHITE_OOO))
      ss << (chess960 ? char('A' + file_of(castling_rook_square(WHITE_OOO))) : 'Q');

  if (gating() && !commit_gates() && gates(WHITE) && (!seirawan_gating() || count_in_hand(WHITE, ALL_PIECES) > 0 || captures_to_hand()))
      for (File f = FILE_A; f <= max_file(); ++f)
          if (   (gates(WHITE) & file_bb(f))
              // skip gating flags redundant with castling flags
              && !(!chess960 && can_castle(WHITE_CASTLING) && f == file_of(castling_king_square(WHITE)))
              && !(can_castle(WHITE_OO ) && f == file_of(castling_rook_square(WHITE_OO )))
              && !(can_castle(WHITE_OOO) && f == file_of(castling_rook_square(WHITE_OOO))))
              ss << char('A' + f);

  // Disambiguation for chess960 "king" square
  if (chess960 && can_castle(BLACK_CASTLING) && popcount(pieces(BLACK, castling_king_piece(BLACK)) & rank_bb(castling_rank(BLACK))) > 1)
      ss << char('a' + file_of(castling_king_square(BLACK)));

  if (can_castle(BLACK_OO))
      ss << (chess960 ? char('a' + file_of(castling_rook_square(BLACK_OO ))) : 'k');

  if (can_castle(BLACK_OOO))
      ss << (chess960 ? char('a' + file_of(castling_rook_square(BLACK_OOO))) : 'q');

  if (gating() && !commit_gates() && gates(BLACK) && (!seirawan_gating() || count_in_hand(BLACK, ALL_PIECES) > 0 || captures_to_hand()))
      for (File f = FILE_A; f <= max_file(); ++f)
          if (   (gates(BLACK) & file_bb(f))
              // skip gating flags redundant with castling flags
              && !(!chess960 && can_castle(BLACK_CASTLING) && f == file_of(castling_king_square(BLACK)))
              && !(can_castle(BLACK_OO ) && f == file_of(castling_rook_square(BLACK_OO )))
              && !(can_castle(BLACK_OOO) && f == file_of(castling_rook_square(BLACK_OOO))))
              ss << char('a' + f);

  if (!can_castle(ANY_CASTLING) && !(gating() && !commit_gates() && (gates(WHITE) | gates(BLACK))))
      ss << '-';

  // Preserve exact gating state in extended FEN for reliable roundtrips.
  // Keep 8x8 output backward-compatible for existing GUIs and tooling.
  if (gating() && !commit_gates() && files() > 8)
  {
      ss << "|";
      for (Color c : {WHITE, BLACK})
      {
          for (File f = FILE_A; f <= max_file(); ++f)
              ss << ((gates(c) & file_bb(f)) ? '1' : '0');
          if (c == WHITE)
              ss << "/";
      }
  }

  // Counting limit or ep-square
  if (st->countingLimit)
      ss << " " << counting_limit(countStarted) << " ";
  else if (!ep_squares())
      ss << " - ";
  else
  {
      ss << " ";
      for (Bitboard b = ep_squares(); b; )
          ss << fen_square(pop_lsb(b));
      ss << " ";
  }

  // Check count
  if (check_counting())
      ss << st->checksRemaining[WHITE] << "+" << st->checksRemaining[BLACK] << " ";

  // Counting ply or 50-move rule counter
  if (st->countingLimit)
      ss << counting_ply(countStarted);
  else
      ss << st->rule50;

  ss << " " << 1 + (gamePly - (sideToMove == BLACK)) / 2;

  if (variant()->pointsCounting)
  {
      ss << " {" << st->pointsCount[WHITE] << " " << st->pointsCount[BLACK] << "}";
  }

  if (potions_enabled())
  {
      int wf = st->potionCooldown[WHITE][Variant::POTION_FREEZE];
      int wj = st->potionCooldown[WHITE][Variant::POTION_JUMP];
      int bf = st->potionCooldown[BLACK][Variant::POTION_FREEZE];
      int bj = st->potionCooldown[BLACK][Variant::POTION_JUMP];
      bool hasCooldownState = wf || wj || bf || bj;

      std::vector<std::string> zones;
      for (Color c : {WHITE, BLACK})
          for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
          {
              Variant::PotionType potion = static_cast<Variant::PotionType>(pt);
              Bitboard zone = st->potionZones[c][pt];
              if (!zone)
                  continue;

              Square zoneCenter = SQ_NONE;
              if (potion == Variant::POTION_JUMP)
                  zoneCenter = lsb(zone);
              else
                  for (Square s = SQ_A1; s <= SQ_MAX; ++s)
                      if ((board_bb() & s) && freeze_zone_from_square(s) == zone)
                      {
                          zoneCenter = s;
                          break;
                      }

              if (is_ok(zoneCenter))
                  zones.push_back(std::string(c == WHITE ? "w" : "b")
                                  + (potion == Variant::POTION_FREEZE ? "f:" : "j:")
                                  + fen_square(zoneCenter));
          }

      if (!zones.empty() || hasCooldownState)
      {
          ss << " ";
          if (!zones.empty())
          {
              for (size_t i = 0; i < zones.size(); ++i)
              {
                  if (i)
                      ss << ",";
                  ss << zones[i];
              }
          }
          else
              ss << "-";
          ss << " <" << wf << " " << wj << " " << bf << " " << bj << ">";
      }
  }

  if (var->promotionDeclineRule)
      append_fen_square_list(ss, 'D', st->promotionDeferred);
  if (var->lionCapturingRule)
      append_fen_square_list(ss, 'T', st->lionTradeSquares);

  return ss.str();
}


/// Position::slider_blockers() returns a bitboard of all the pieces (both colors)
/// that are blocking attacks on the square 's' from 'sliders'. A piece blocks a
/// slider if removing that piece from the board would result in a position where
/// square 's' is attacked. For example, a king-attack blocking piece can be either
/// a pinned or a discovered check piece, according if its color is the opposite
/// or the same of the color of the slider.

Bitboard Position::slider_blockers(Bitboard sliders, Square s, Bitboard& pinners, Color c) const {

  Bitboard blockers = 0;
  pinners = 0;

  if (s == SQ_NONE || !sliders)
      return blockers;

  // Snipers are sliders that attack 's' when a piece and other snipers are removed
  Bitboard snipers = 0;
  Bitboard slidingSnipers = 0;

  if (var->fastAttacks)
  {
      snipers = (  (attacks_bb<  ROOK>(s) & pieces(c, QUEEN, ROOK, CHANCELLOR))
                 | (attacks_bb<BISHOP>(s) & pieces(c, QUEEN, BISHOP, ARCHBISHOP))) & sliders;
      slidingSnipers = snipers;
  }
  else
  {
      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          RiderType riderTypes = AttackRiderTypes[pt];
          const PieceInfo* pi = pieceMap.get(pt);
          Bitboard ptPieces = pieces(c, pt);
          Bitboard b = sliders & (PseudoAttacks[~c][pt][s] ^ LeaperAttacks[~c][pt][s]) & ptPieces;
          if (b)
          {
              // Consider asymmetrical moves (e.g., horse)
              if ((riderTypes & ASYMMETRICAL_RIDERS) || pi->has_custom_lame_capture())
              {
                  Bitboard asymmetricals = b;
                  while (asymmetricals)
                  {
                      Square s2 = pop_lsb(asymmetricals);
                      if (!(attacks_from(c, pt, s2) & s))
                          snipers |= s2;
                  }
              }
              else
                  snipers |= b & ~attacks_bb(~c, pt, s, pieces());
              if (((riderTypes & ~(HOPPING_RIDERS | RIDER_HORSE | RIDER_JANGGI_ELEPHANT)) && !pi->has_hopper_like_capture())
                  || !pi->tupleSlider[0][MODALITY_CAPTURE].empty()
                  || !pi->leapRider[0][MODALITY_CAPTURE].empty())
                  slidingSnipers |= snipers & ptPieces;
          }
      }
      // Diagonal rook pins in Janggi palace
      if (diagonal_lines() & s)
      {
          Bitboard diags = diagonal_lines() & PseudoAttacks[~c][BISHOP][s] & sliders & pieces(c, ROOK);
          while (diags)
          {
              Square s2 = pop_lsb(diags);
              if (!(attacks_from(c, ROOK, s2) & s))
              {
                  snipers |= s2;
                  slidingSnipers |= s2;
              }
          }
      }
  }
  Bitboard allPieces = pieces();
  Bitboard occupancy = allPieces ^ slidingSnipers;
  Bitboard pinnedColorPieces = pieces(color_of(piece_on(s)));
  Bitboard janggiCannons = pieces(JANGGI_CANNON);

  while (snipers)
  {
    Square sniperSq = pop_lsb(snipers);
    Piece sniper = piece_on(sniperSq);
    PieceType sniperType = type_of(sniper);
    if (AttackRiderTypes[sniperType] & RIDER_ROSE)
    {
        Bitboard b = rose_revealed_blockers(s, sniperSq, occupancy);
        if (b && !more_than_one(b))
            pinners |= pieces(c) & sniperSq;
        blockers |= b;
        continue;
    }
    bool isHopper = (AttackRiderTypes[sniperType] & HOPPING_RIDERS) || pieceMap.get(sniperType)->has_hopper_like_capture();
    bool isCustomLame = pieceMap.get(sniperType)->has_custom_lame_capture();
    Bitboard b = 0;
    if (isHopper)
    {
        Bitboard candidates = between_bb(s, sniperSq, sniperType) & allPieces;
        while (candidates)
        {
            Square p_sq = pop_lsb(candidates);
            if (attacks_from(c, sniperType, sniperSq, allPieces ^ p_sq) & s)
                b |= p_sq;
        }
    }
    else if (isCustomLame)
    {
        const File f1 = std::min(file_of(s), file_of(sniperSq));
        const File f2 = std::max(file_of(s), file_of(sniperSq));
        const Rank r1 = std::min(rank_of(s), rank_of(sniperSq));
        const Rank r2 = std::max(rank_of(s), rank_of(sniperSq));
        Bitboard candidates = 0;
        for (File f = f1; f <= f2; ++f)
            candidates |= file_bb(f);
        Bitboard rankMask = 0;
        for (Rank r = r1; r <= r2; ++r)
            rankMask |= rank_bb(r);
        candidates &= rankMask & allPieces & ~square_bb(s) & ~square_bb(sniperSq);
        while (candidates)
        {
            Square p_sq = pop_lsb(candidates);
            if (attacks_from(c, sniperType, sniperSq, allPieces ^ p_sq) & s)
                b |= p_sq;
        }
    }
    else
    {
        b = (between_bb(s, sniperSq, sniperType) & ~square_bb(sniperSq)) & occupancy;
        if (b && more_than_one(b))
            b = 0;
    }

    if (b)
    {
        // Janggi cannons block each other
        if ((janggiCannons & sniperSq) && (janggiCannons & b))
            b &= janggiCannons;
        blockers |= b;
        if (b & pinnedColorPieces)
            pinners |= sniperSq;
    }
  }
  return blockers;
}


/// Position::attackers_to() computes a bitboard of all pieces which attack a
/// given square. Slider attacks use the occupied bitboard to indicate occupancy.

Bitboard Position::attackers_to(Square s, Bitboard occupied, Color c, Bitboard janggiCannons) const {
  Bitboard b = attackers_to_base(s, occupied, c, janggiCannons);
  // Guard the extra walk so variants without two-leg moves pay only one
  // inlined PieceSet check on this hot path.
  if (has_two_leg_moves())
      b |= two_leg_attackers_to(s, occupied, c);
  return b;
}

Bitboard Position::attackers_to(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                                const SimulatedMoveInfo* simulated) const {
  SimulatedMoveInfoGuard simulatedView(*this);
  if (simulated)
      simulatedView.set(*simulated);
  Bitboard b = attackers_to_base(s, occupied, c, janggiCannons, simulated);
  if (has_two_leg_moves())
      b |= two_leg_attackers_to(s, occupied, c, simulated);
  return b;
}

Bitboard Position::attackers_to_base(Square s, Bitboard occupied, Color c, Bitboard janggiCannons) const {

  if (var->simpleLegality
      && !topology_wraps()
      && !(pieceMap.runtime_rider_augment_types() & var->pieceTypes)
      && !(pieceMap.simple_hopper_capture_types() & var->pieceTypes))
      return  (pawn_attacks_bb(~c, s)          & pieces(c, PAWN))
            | (attacks_bb<KNIGHT>(s)           & pieces(c, KNIGHT))
            | (attacks_bb<ROOK>(s, occupied)   & (pieces(c, ROOK) | pieces(c, QUEEN)))
            | (attacks_bb<BISHOP>(s, occupied) & (pieces(c, BISHOP) | pieces(c, QUEEN)))
            | (attacks_bb<KING>(s)             & pieces(c, KING));

  if (topology_wraps())
  {
      Bitboard b = 0;
      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          Bitboard ptPieces = pieces(c, pt);
          if (!ptPieces)
              continue;

          PieceType move_pt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(move_pt);
          if (pi->has_runtime_rider_augment()
              || pi->has_universal_hopper()
              || (pi->has_simple_hopper_capture() && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS))
              || (AttackRiderTypes[move_pt] & ASYMMETRICAL_RIDERS))
          {
              Bitboard candidates = ptPieces;
              while (candidates)
              {
                  Square from = pop_lsb(candidates);
                  if (attacks_from(c, pt, from, occupied) & s)
                      b |= from;
              }
          }
          else if (pt == JANGGI_CANNON)
              b |= attacks_from<false, false>(~c, move_pt, s, occupied)
                 & attacks_from<false, false>(~c, move_pt, s, occupied & ~janggiCannons)
                 & ptPieces;
          else
              b |= attacks_from<false, false>(~c, move_pt, s, occupied) & ptPieces;
      }
      return b;
  }

  bool hasRuntimeSpecialAttackers = false;
  for (PieceSet ps = pieceMap.runtime_rider_augment_types(); ps && !hasRuntimeSpecialAttackers;)
  {
      PieceType move_pt = pop_lsb(ps);
      if (move_pt == king_type())
          hasRuntimeSpecialAttackers = bool(pieces(c, KING));
      else
          hasRuntimeSpecialAttackers = bool(pieces(c, move_pt));
  }

  bool hasSimpleHopperAttackers = false;
  for (PieceSet ps = pieceMap.simple_hopper_capture_types(); ps && !hasSimpleHopperAttackers;)
  {
      PieceType move_pt = pop_lsb(ps);
      Bitboard candidates = pieces(c, move_pt);
      if (move_pt == king_type())
          candidates |= pieces(c, KING);
      hasSimpleHopperAttackers = candidates && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS);
  }

  // Use a faster version for variants with moderate rule variations
  if (!hasRuntimeSpecialAttackers && !hasSimpleHopperAttackers && fast_attacks())
  {
      return  (pawn_attacks_bb(~c, s)          & pieces(c, PAWN))
            | (attacks_bb<KNIGHT>(s)           & pieces(c, KNIGHT, ARCHBISHOP, CHANCELLOR))
            | (attacks_bb<  ROOK>(s, occupied) & pieces(c, ROOK, QUEEN, CHANCELLOR))
            | (attacks_bb<BISHOP>(s, occupied) & pieces(c, BISHOP, QUEEN, ARCHBISHOP))
            | (attacks_bb<KING>(s)             & pieces(c, KING, COMMONER));
  }

  if (!hasRuntimeSpecialAttackers && !hasSimpleHopperAttackers && fast_attacks2())
  {
      return  (pawn_attacks_bb(~c, s)             & pieces(c, PAWN, BREAKTHROUGH_PIECE, GOLD))
            | (attacks_bb<KNIGHT>(s)              & pieces(c, KNIGHT))
            | (attacks_bb<  ROOK>(s, occupied)    & (  pieces(c, ROOK, QUEEN, DRAGON)
                                                     | (pieces(c, LANCE) & PseudoAttacks[~c][LANCE][s])))
            | (attacks_bb<BISHOP>(s, occupied)    & pieces(c, BISHOP, QUEEN, DRAGON_HORSE))
            | (attacks_bb<KING>(s)                & pieces(c, KING, COMMONER))
            | (attacks_bb<FERS>(s)                & pieces(c, FERS, DRAGON, SILVER))
            | (attacks_bb<WAZIR>(s)               & pieces(c, WAZIR, DRAGON_HORSE, GOLD))
            | (LeaperAttacks[~c][SHOGI_KNIGHT][s] & pieces(c, SHOGI_KNIGHT))
            | (LeaperAttacks[~c][SHOGI_PAWN][s]   & pieces(c, SHOGI_PAWN, SILVER));
  }

  Bitboard b = 0;
  for (PieceSet ps = piece_types(); ps;)
  {
      PieceType pt = pop_lsb(ps);
      if (board_bb(c, pt) & s)
      {
          PieceType move_pt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(move_pt);
          if (pi->has_runtime_rider_augment()
              || pi->has_universal_hopper()
              || (pi->has_simple_hopper_capture() && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS)))
          {
              Bitboard candidates = pieces(c, pt);
              while (candidates)
              {
                  Square from = pop_lsb(candidates);
                  if (attacks_from(c, pt, from, occupied) & s)
                      b |= from;
              }
              continue;
          }
          // Consider asymmetrical moves (e.g., horse)
          if (AttackRiderTypes[move_pt] & ASYMMETRICAL_RIDERS)
          {
              Bitboard asymmetricals = PseudoAttacks[~c][move_pt][s] & pieces(c, pt);
              while (asymmetricals)
              {
                  Square s2 = pop_lsb(asymmetricals);
                  if (attacks_from(c, move_pt, s2, occupied) & s)
                      b |= s2;
              }
          }
          else if (pt == JANGGI_CANNON)
              b |= attacks_bb(~c, move_pt, s, occupied)
                 & attacks_bb(~c, move_pt, s, occupied & ~janggiCannons)
                 & (janggiCannons & pieces(c));
          else
              b |= attacks_bb(~c, move_pt, s, occupied) & pieces(c, pt);
      }
  }

  // Janggi palace moves
  if (diagonal_lines() & s)
  {
      Bitboard diags = 0;
      if (king_type() == WAZIR)
          diags |= attacks_bb(~c, FERS, s, occupied) & pieces(c, KING);
      diags |= attacks_bb(~c, FERS, s, occupied) & pieces(c, WAZIR);
      diags |= attacks_bb(~c, PAWN, s, occupied) & pieces(c, SOLDIER);
      diags |= rider_attacks_bb<RIDER_BISHOP>(s, occupied) & pieces(c, ROOK);
      diags |= janggi_cannon_diagonal_targets(s, occupied, janggiCannons) & (janggiCannons & pieces(c));
      b |= diags & diagonal_lines();
  }

  // Unpromoted soldiers
  if (b & pieces(SOLDIER) && relative_rank(c, s, max_rank()) < var->soldierPromotionRank)
      b ^= b & pieces(SOLDIER) & ~PseudoAttacks[~c][SHOGI_PAWN][s];

  return b;
}

Bitboard Position::attackers_to_base(Square s, Bitboard occupied, Color c, Bitboard janggiCannons,
                                     const SimulatedMoveInfo* simulated) const {

  SimulatedMoveInfoGuard simulatedView(*this);
  if (simulated)
      simulatedView.set(*simulated);

  auto type_pieces = [&](Color color, PieceType pt) {
      return simulated && !simulated->typeOccupancy.empty() ? simulated->type_pieces(color, pt)
                                                            : pieces(color, pt);
  };
  auto color_pieces = [&](Color color) {
      return simulated && !simulated->typeOccupancy.empty() ? simulated->type_pieces(color, ALL_PIECES)
                                                            : pieces(color);
  };
  auto all_type_pieces = [&](PieceType pt) {
      return simulated && !simulated->typeOccupancy.empty()
           ? (simulated->type_pieces(WHITE, pt) | simulated->type_pieces(BLACK, pt))
           : pieces(pt);
  };
  const Bitboard effectiveJanggiCannons = simulated && !simulated->typeOccupancy.empty()
                                        ? all_type_pieces(JANGGI_CANNON)
                                        : janggiCannons;

  if (topology_wraps())
  {
      Bitboard b = 0;
      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          Bitboard ptPieces = type_pieces(c, pt);
          if (!ptPieces)
              continue;

          PieceType move_pt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(move_pt);
          if (pi->has_runtime_rider_augment()
              || pi->has_universal_hopper()
              || (pi->has_simple_hopper_capture() && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS))
              || (AttackRiderTypes[move_pt] & ASYMMETRICAL_RIDERS))
          {
              Bitboard candidates = ptPieces;
              while (candidates)
              {
                  Square from = pop_lsb(candidates);
                  if (attacks_from(c, pt, from, occupied) & s)
                      b |= from;
              }
          }
          else if (pt == JANGGI_CANNON)
              b |= attacks_from<false, false>(~c, move_pt, s, occupied)
                 & attacks_from<false, false>(~c, move_pt, s, occupied & ~effectiveJanggiCannons)
                 & ptPieces;
          else
              b |= attacks_from<false, false>(~c, move_pt, s, occupied) & ptPieces;
      }
      return b;
  }

  bool hasRuntimeSpecialAttackers = false;
  for (PieceSet ps = pieceMap.runtime_rider_augment_types(); ps && !hasRuntimeSpecialAttackers;)
  {
      PieceType move_pt = pop_lsb(ps);
      if (move_pt == king_type())
          hasRuntimeSpecialAttackers = bool(type_pieces(c, KING));
      else
          hasRuntimeSpecialAttackers = bool(type_pieces(c, move_pt));
  }

  bool hasSimpleHopperAttackers = false;
  for (PieceSet ps = pieceMap.simple_hopper_capture_types(); ps && !hasSimpleHopperAttackers;)
  {
      PieceType move_pt = pop_lsb(ps);
      Bitboard candidates = type_pieces(c, move_pt);
      if (move_pt == king_type())
          candidates |= type_pieces(c, KING);
      hasSimpleHopperAttackers = candidates && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS);
  }

  // Use a faster version for variants with moderate rule variations
  if (!hasRuntimeSpecialAttackers && !hasSimpleHopperAttackers && fast_attacks())
  {
      return  (pawn_attacks_bb(~c, s)          & type_pieces(c, PAWN))
            | (attacks_bb<KNIGHT>(s)           & (type_pieces(c, KNIGHT) | type_pieces(c, ARCHBISHOP) | type_pieces(c, CHANCELLOR)))
            | (attacks_bb<  ROOK>(s, occupied) & (type_pieces(c, ROOK) | type_pieces(c, QUEEN) | type_pieces(c, CHANCELLOR)))
            | (attacks_bb<BISHOP>(s, occupied) & (type_pieces(c, BISHOP) | type_pieces(c, QUEEN) | type_pieces(c, ARCHBISHOP)))
            | (attacks_bb<KING>(s)             & (type_pieces(c, KING) | type_pieces(c, COMMONER)));
  }

  // Use a faster version for selected fairy pieces
  if (!hasRuntimeSpecialAttackers && !hasSimpleHopperAttackers && fast_attacks2())
  {
      return  (pawn_attacks_bb(~c, s)             & (type_pieces(c, PAWN) | type_pieces(c, BREAKTHROUGH_PIECE) | type_pieces(c, GOLD)))
            | (attacks_bb<KNIGHT>(s)              & type_pieces(c, KNIGHT))
            | (attacks_bb<  ROOK>(s, occupied)    & ((type_pieces(c, ROOK) | type_pieces(c, QUEEN) | type_pieces(c, DRAGON))
                                                     | (type_pieces(c, LANCE) & PseudoAttacks[~c][LANCE][s])))
            | (attacks_bb<BISHOP>(s, occupied)    & (type_pieces(c, BISHOP) | type_pieces(c, QUEEN) | type_pieces(c, DRAGON_HORSE)))
            | (attacks_bb<KING>(s)                & (type_pieces(c, KING) | type_pieces(c, COMMONER)))
            | (attacks_bb<FERS>(s)                & (type_pieces(c, FERS) | type_pieces(c, DRAGON) | type_pieces(c, SILVER)))
            | (attacks_bb<WAZIR>(s)               & (type_pieces(c, WAZIR) | type_pieces(c, DRAGON_HORSE) | type_pieces(c, GOLD)))
            | (LeaperAttacks[~c][SHOGI_KNIGHT][s] & type_pieces(c, SHOGI_KNIGHT))
            | (LeaperAttacks[~c][SHOGI_PAWN][s]   & (type_pieces(c, SHOGI_PAWN) | type_pieces(c, SILVER)));
  }

  Bitboard b = 0;
  for (PieceSet ps = piece_types(); ps;)
  {
      PieceType pt = pop_lsb(ps);
      if (board_bb(c, pt) & s)
      {
          PieceType move_pt = effective_piece_type(pt);
          const PieceInfo* pi = pieceMap.get(move_pt);
          if (pi->has_runtime_rider_augment()
              || pi->has_universal_hopper()
              || (pi->has_simple_hopper_capture() && !(AttackRiderTypes[move_pt] & HOPPING_RIDERS)))
          {
              Bitboard candidates = type_pieces(c, pt);
              while (candidates)
              {
                  Square from = pop_lsb(candidates);
                  if (attacks_from(c, pt, from, occupied) & s)
                      b |= from;
              }
              continue;
          }
          // Consider asymmetrical moves (e.g., horse)
          if (AttackRiderTypes[move_pt] & ASYMMETRICAL_RIDERS)
          {
              Bitboard asymmetricals = PseudoAttacks[~c][move_pt][s] & type_pieces(c, pt);
              while (asymmetricals)
              {
                  Square s2 = pop_lsb(asymmetricals);
                  if (attacks_from(c, move_pt, s2, occupied) & s)
                      b |= s2;
              }
          }
          else if (pt == JANGGI_CANNON)
              b |= attacks_bb(~c, move_pt, s, occupied)
                 & attacks_bb(~c, move_pt, s, occupied & ~effectiveJanggiCannons)
                 & (effectiveJanggiCannons & color_pieces(c));
          else
              b |= attacks_bb(~c, move_pt, s, occupied) & type_pieces(c, pt);
      }
  }

  // Janggi palace moves
  if (diagonal_lines() & s)
  {
      Bitboard diags = 0;
      if (king_type() == WAZIR)
          diags |= attacks_bb(~c, FERS, s, occupied) & type_pieces(c, KING);
      diags |= attacks_bb(~c, FERS, s, occupied) & type_pieces(c, WAZIR);
      diags |= attacks_bb(~c, PAWN, s, occupied) & type_pieces(c, SOLDIER);
      diags |= rider_attacks_bb<RIDER_BISHOP>(s, occupied) & type_pieces(c, ROOK);
      diags |= janggi_cannon_diagonal_targets(s, occupied, effectiveJanggiCannons)
             & (effectiveJanggiCannons & color_pieces(c));
      b |= diags & diagonal_lines();
  }

  // Unpromoted soldiers
  if (b & all_type_pieces(SOLDIER) && relative_rank(c, s, max_rank()) < var->soldierPromotionRank)
      b ^= b & all_type_pieces(SOLDIER) & ~PseudoAttacks[~c][SHOGI_PAWN][s];

  return b;
}

bool Position::two_leg_attacks_square(Color us, PieceType pt, Square from, Square target,
                                       Bitboard occupied, Bitboard friendly) const {
  if (from == target || !(board_bb() & from) || !(board_bb() & target))
      return false;
  // The hypothetical victim is included in `occupied` and excluded from
  // `friendly`, matching the generic attackers_to() contract.
  if (!(occupied & from))
      return false;
  auto hitsTarget = [&](const detail::TwoLegPath& path) {
      return path.via == target || path.to == target;
  };

  if (detail::TwoLegWalker::for_each_two_leg_path(*this, us, pt, from, occupied, friendly,
                                                   hitsTarget, target))
      return true;

  // A two-step mover can capture on its first leg and finish elsewhere.
  // Hooks cannot capture on the bend, so only two-step paths need this query.
  return (variant()->twoStepPieceTypes & piece_set(pt))
      && detail::TwoLegWalker::for_each_two_step_path(*this, us, pt, from, occupied, friendly,
                                                       hitsTarget, SQ_NONE, target);
}

Bitboard Position::two_leg_attackers_to(Square s, Bitboard occupied, Color c,
                                         const SimulatedMoveInfo* simulated) const {
  if (!has_two_leg_moves())
      return Bitboard(0);
  if (s == SQ_NONE || !(board_bb() & s))
      return Bitboard(0);
  // Treat `s` as a hypothetical victim so empty destinations (e.g. a king's
  // destination tested with occupied = pieces() ^ from) and stale captures
  // ((pieces() ^ from) | to still containing the victim) report attacks.
  // This matches the generic attackers_to() contract, which answers whether
  // `s` would be attacked even if empty or (stale-)friendly-occupied.
  Bitboard attackOccupied = occupied | s;
  Bitboard baseFriendly = (simulated && !simulated->typeOccupancy.empty())
                        ? simulated->type_pieces(c, ALL_PIECES)
                        : (simulated ? simulated->colorOccupancy[c] : pieces(c));
  Bitboard friendly = baseFriendly & occupied & ~square_bb(s);
  auto candidates_for = [&](PieceType pt) {
      Bitboard b = (simulated && !simulated->typeOccupancy.empty())
                     ? (simulated->type_pieces(c, pt) & occupied)
                     : (pieces(c, pt) & occupied);
      // Compact simulations do not track per-type moves; remove changed
      // squares from the old identity map before adding the resulting mover.
      if (simulated && simulated->typeOccupancy.empty())
      {
          Bitboard changed = simulated->removedByEffects;
          if (is_ok(simulated->from))
              changed |= square_bb(simulated->from);
          if (is_ok(simulated->to))
              changed |= square_bb(simulated->to);
          if (is_ok(simulated->captureSquare))
              changed |= square_bb(simulated->captureSquare);
          b &= ~changed;
      }
      if (simulated && simulated->placedPiece != NO_PIECE && color_of(simulated->placedPiece) == c
          && type_of(simulated->placedPiece) == pt && is_ok(simulated->effectiveTo)
          && (occupied & simulated->effectiveTo)
          && (simulated->colorOccupancy[c] & simulated->effectiveTo))
          b |= square_bb(simulated->effectiveTo);
      return b & occupied;
  };
  Bitboard attackers = Bitboard(0);
  for (PieceSet ps = two_leg_piece_types(); ps; )
  {
      PieceType pt = pop_lsb(ps);
      Bitboard candidates = candidates_for(pt);
      while (candidates)
      {
          Square from = pop_lsb(candidates);
          if (two_leg_attacks_square(c, pt, from, s, attackOccupied, friendly))
              attackers |= square_bb(from);
      }
  }
  return attackers;
}

bool Position::requires_full_evasion_generation() const {
  if (!evasion_checkers())
      return false;
  if (topology_wraps())
      return true;
  // Bent two-leg checks cannot be blocked geometrically like riders; generate
  // NON_EVASIONS and let legal() filter them. Ordinary checks in two-leg
  // variants still use the cheap EVASIONS path.
  if (has_two_leg_moves()
      && (evasion_checkers() & pieces(~sideToMove, two_leg_piece_types())))
      return true;
  return false;
}

detail::TwoLegPath Position::resolve_two_leg_move(Move m) const {
  detail::TwoLegPath info;
  if (!is_two_leg(m))
      return info;
  Square from = from_sq(m), via = via_sq(m), to = to_sq(m);
  Piece mover = piece_on(from);
  if (mover == NO_PIECE)
      return info;

  TwoLegKind wanted = is_two_step(m) ? TwoLegKind::TWO_STEP : TwoLegKind::HOOK;
  auto visit = [&](const detail::TwoLegPath& path) {
      if (path.kind != wanted || path.via != via || path.to != to)
          return false;
      info = path;
      info.valid = true;
      return true;
  };
  detail::TwoLegWalker::for_each_two_leg_path(*this, color_of(mover), type_of(mover), from,
                                                 pieces(), pieces(color_of(mover)), visit, to, via);
  return info;
}

Bitboard Position::attackers_to_king_without_freeze(Square s, Bitboard occupied, Color c,
                                                    Bitboard janggiCannons, PieceType pt) const {

  if (var->simpleLegality && pt == NO_PIECE_TYPE
      && !topology_wraps()
      && !(pieceMap.runtime_rider_augment_types() & var->pieceTypes)
      && !(pieceMap.simple_hopper_capture_types() & var->pieceTypes))
      return attackers_to(s, occupied, c, janggiCannons);

  Bitboard attackers = attackers_to(s, occupied, c, janggiCannons);
  attackers |= janggi_cannon_attackers_to_king(s, occupied, c, janggiCannons);
  if (pt != NO_PIECE_TYPE || piece_on(s) != NO_PIECE || (occupied & square_bb(s)))
      for (PieceSet ps = piece_types(); ps; )
      {
          PieceType apt = pop_lsb(ps);
          Bitboard candidates = pieces(c, apt) & occupied;
          if (!candidates)
              continue;

          PieceType movePt = effective_piece_type(apt);
          if (movePt == NO_PIECE_TYPE)
              continue;
          const PieceInfo* pi = pieceMap.get(movePt);
          if (!pi->has_universal_hopper())
              continue;

          bool hasLocust = false;
          for (int initial = 0; initial < 2 && !hasLocust; ++initial)
              for (const auto& [_, profile] : pi->universalHopper[initial][MODALITY_CAPTURE])
                  if (profile.captureMode != PieceInfo::CAPTURE_DEST)
                  {
                      hasLocust = true;
                      break;
                  }
          if (!hasLocust)
              continue;

          while (candidates)
          {
              Square from = pop_lsb(candidates);
              Bitboard landings = attacks_from(c, apt, from, occupied) & ~pieces(c);
              while (landings)
              {
                  Square to = pop_lsb(landings);
                  if (jump_capture_mask(from, to, occupied) & square_bb(s))
                  {
                      attackers |= square_bb(from);
                      break;
                  }
              }
          }
      }
  PieceType royalType = pt != NO_PIECE_TYPE ? pt :
                        (piece_on(s) != NO_PIECE ? type_of(piece_on(s)) : king_type());

  if (anti_royal_king_mutually_immune())
  {
      if (royalType == king_type())
          for (PieceSet ps = anti_royal_types(); ps; )
              attackers &= ~pieces(c, pop_lsb(ps));
      else if (anti_royal_types() & royalType)
          attackers &= ~pieces(c, king_type());
  }

  if (royalType != NO_PIECE_TYPE)
      for (PieceSet ps = piece_types(); ps; )
      {
          PieceType apt = pop_lsb(ps);
          if (var->captureForbiddenByColor[c][apt] & royalType)
              attackers &= ~pieces(c, apt);
      }
  return attackers;
}

Bitboard Position::attackers_to_king_without_freeze(Square s, Bitboard occupied, Color c,
                                                    Bitboard janggiCannons, PieceType pt,
                                                    const SimulatedMoveInfo* simulated) const {

  SimulatedMoveInfoGuard simulatedView(*this);
  if (simulated)
      simulatedView.set(*simulated);

  auto type_pieces = [&](PieceType type) {
      return simulated && !simulated->typeOccupancy.empty() ? simulated->type_pieces(c, type)
                                                            : pieces(c, type);
  };
  Bitboard attackers = simulated
                     ? attackers_to(s, occupied, c, janggiCannons, simulated)
                     : attackers_to(s, occupied, c, janggiCannons);
  attackers |= janggi_cannon_attackers_to_king(s, occupied, c, janggiCannons, simulated);
  // Locust-style universal hoppers capture the hurdle square and land beyond it,
  // so the hurdle square is not present in attacks_from() landing targets.
  // When `occupied` is hypothetical and already includes s, we still need to
  // consider locust attacks on that square even if it is empty on the board.
  if (pt != NO_PIECE_TYPE || piece_on(s) != NO_PIECE || (occupied & square_bb(s)))
      for (PieceSet ps = piece_types(); ps; )
      {
          PieceType apt = pop_lsb(ps);
          Bitboard candidates = type_pieces(apt) & occupied;
          if (!candidates)
              continue;

          PieceType movePt = effective_piece_type(apt);
          if (movePt == NO_PIECE_TYPE)
              continue;
          const PieceInfo* pi = pieceMap.get(movePt);
          if (!pi->has_universal_hopper())
              continue;

          bool hasLocust = false;
          for (int initial = 0; initial < 2 && !hasLocust; ++initial)
              for (const auto& [_, profile] : pi->universalHopper[initial][MODALITY_CAPTURE])
                  if (profile.captureMode != PieceInfo::CAPTURE_DEST)
                  {
                      hasLocust = true;
                      break;
                  }
          if (!hasLocust)
              continue;

          while (candidates)
          {
              Square from = pop_lsb(candidates);
              Bitboard landings = attacks_from(c, apt, from, occupied)
                                & ~(simulated && !simulated->typeOccupancy.empty()
                                  ? simulated->type_pieces(c, ALL_PIECES) : pieces(c));
              while (landings)
              {
                  Square to = pop_lsb(landings);
                  if (jump_capture_mask(from, to, occupied) & square_bb(s))
                  {
                      attackers |= square_bb(from);
                      break;
                  }
              }
          }
      }
  Piece royal = simulated && !capture_morph() ? piece_at(s, occupied) : piece_on(s);
  PieceType royalType = pt != NO_PIECE_TYPE ? pt :
                        (royal != NO_PIECE ? type_of(royal) : king_type());

  if (anti_royal_king_mutually_immune())
  {
      if (royalType == king_type())
      {
          for (PieceSet ps = anti_royal_types(); ps; )
              attackers &= ~type_pieces(pop_lsb(ps));
      }
      else if (anti_royal_types() & royalType)
          attackers &= ~type_pieces(king_type());
  }

  if (royalType != NO_PIECE_TYPE)
      for (PieceSet ps = piece_types(); ps; )
      {
          PieceType apt = pop_lsb(ps);
          if (var->captureForbiddenByColor[c][apt] & royalType)
              attackers &= ~type_pieces(apt);
      }
  return attackers;
}

Bitboard Position::attackers_to_king(Square s, Bitboard occupied, Color c,
                                     Bitboard janggiCannons, PieceType pt) const {

  if (var->simpleLegality && pt == NO_PIECE_TYPE
      && !topology_wraps()
      && !(pieceMap.runtime_rider_augment_types() & var->pieceTypes)
      && !(pieceMap.simple_hopper_capture_types() & var->pieceTypes))
      return attackers_to(s, occupied, c, janggiCannons);

  Bitboard attackers = attackers_to_king_without_freeze(s, occupied, c, janggiCannons, pt);

  // Frozen pieces cannot give check (relevant for spell-chess freeze effects).
  Bitboard restricted = freeze_squares(c);
  if (var->prisonPawnPromotion)
      restricted |= pieces(c, PAWN) & pawnCannotCheckZone[c];
  return attackers & ~restricted;
}

Bitboard Position::attackers_to_king(Square s, Bitboard occupied, Color c,
                                     Bitboard janggiCannons, PieceType pt,
                                     const SimulatedMoveInfo* simulated) const {

  Bitboard attackers = attackers_to_king_without_freeze(s, occupied, c, janggiCannons, pt, simulated);

  // Frozen pieces cannot give check (relevant for spell-chess freeze effects).
  Bitboard restricted = freeze_squares(c, simulated);
  if (var->prisonPawnPromotion)
      restricted |= (simulated && !simulated->typeOccupancy.empty()
                   ? simulated->type_pieces(c, PAWN) : pieces(c, PAWN)) & pawnCannotCheckZone[c];
  return attackers & ~restricted;
}

Bitboard Position::janggi_cannon_attackers_to_king(Square s, Bitboard occupied, Color c,
                                                   Bitboard janggiCannons) const {
  return janggi_cannon_attackers_to_king(s, occupied, c, janggiCannons,
                                         static_cast<const SimulatedMoveInfo*>(nullptr));
}

Bitboard Position::janggi_cannon_attackers_to_king(Square s, Bitboard occupied, Color c,
                                                   Bitboard janggiCannons,
                                                   const SimulatedMoveInfo* simulated) const {

  Bitboard attackers = 0;
  Bitboard cannons = (simulated && !simulated->typeOccupancy.empty()
                    ? simulated->type_pieces(c, JANGGI_CANNON)
                    : pieces(c, JANGGI_CANNON)) & occupied;
  Bitboard cannonPieces = (simulated && !simulated->typeOccupancy.empty())
                        ? (simulated->type_pieces(WHITE, JANGGI_CANNON)
                         | simulated->type_pieces(BLACK, JANGGI_CANNON)) & occupied
                        : janggiCannons;

  while (cannons)
  {
      Square from = pop_lsb(cannons);
      if (from == s)
          continue;
      int df = int(file_of(s)) - int(file_of(from));
      int dr = int(rank_of(s)) - int(rank_of(from));
      int stepF = 0;
      int stepR = 0;
      bool diagonal = false;

      if (df == 0 && dr != 0)
          stepR = dr > 0 ? 1 : -1;
      else if (dr == 0 && df != 0)
          stepF = df > 0 ? 1 : -1;
      else if (std::abs(df) == std::abs(dr) && (diagonal_lines() & from) && (diagonal_lines() & s))
      {
          stepF = df > 0 ? 1 : -1;
          stepR = dr > 0 ? 1 : -1;
          diagonal = true;
      }
      else
          continue;

      int f = int(file_of(from)) + stepF;
      int r = int(rank_of(from)) + stepR;
      bool foundScreen = false;
      bool blocked = false;

      while (f != int(file_of(s)) || r != int(rank_of(s)))
      {
          Square cur = make_square(File(f), Rank(r));
          if (diagonal && !(diagonal_lines() & cur))
          {
              blocked = true;
              break;
          }

          if (occupied & cur)
          {
              if (!foundScreen && !(cannonPieces & cur))
                  foundScreen = true;
              else
              {
                  blocked = true;
                  break;
              }
          }

          f += stepF;
          r += stepR;
      }

      if (foundScreen && !blocked)
          attackers |= from;
  }

  return attackers;
}


Bitboard Position::attackers_to(Square s, Bitboard occupied) const {
  return attackers_to(s, occupied, WHITE) | attackers_to(s, occupied, BLACK);
}

bool Position::has_forced_jump_followup() const {

  if (!forced_jump_continuation() || st->forcedJumpSquare == SQ_NONE)
      return false;

  return st->forcedJumpHasFollowup;
}

bool Position::compute_forced_jump_followup(Square s, int step) const {

  Piece mover = piece_on(s);
  if (mover == NO_PIECE)
      return false;
  if (freeze_squares() & s)
      return false;

  PieceType movePt = type_of(mover) == KING ? king_type() : type_of(mover);
  const PieceInfo* pi = pieceMap.get(movePt);
  if (!(pi->has_universal_capture_hopper()))
      return false;

  Color c = color_of(mover);
  PieceType pt = type_of(mover);
  Bitboard candidates = (attacks_from(c, pt, s) | moves_from(c, pt, s)) & ~pieces();
  while (candidates)
  {
      Square to = pop_lsb(candidates);
      if (step && forced_jump_step(*this, s, to) != step)
          continue;
      if (jump_capture_square(s, to) != SQ_NONE)
          return true;
  }
  return false;
}

bool Position::has_legal_jump_continuation() const {

  // Call only with the pseudo-legal continuation bit set: movegen then
  // restricts to the forced piece's jumps, so any non-pass legal move is a
  // legal continuation witness. Pass moves don't continue the chain.
  for (const auto& m : MoveList<LEGAL>(*this))
      if (!is_pass(m))
          return true;
  return false;
}

// Deterministic automatic move: step the given side's auto-moving piece one
// move toward the nearest enemy piece of its configured target type,
// preferring the first lowest-indexed destination among ties. Without
// sidestepping only the geometrically best step resolves, so a blocked best
// step yields MOVE_NONE even when other squares are playable. Returns
// MOVE_NONE when the rule is off or no step can be resolved.
Move Position::forced_auto_move_for(Color us) const {

  if (!has_auto_move())
      return MOVE_NONE;

  const Square from = auto_move_piece_square(us);
  if (from == SQ_NONE)
      return MOVE_NONE;
  const Piece pc = piece_on(from);
  if (pc == NO_PIECE || color_of(pc) != us)
      return MOVE_NONE;
  // Frozen pieces cannot make the selected automatic step. Treat this as a
  // blocked turn so the normal forced-pass path can consume the ply.
  if (freeze_squares(us) & from)
      return MOVE_NONE;

  const PieceType pt = type_of(pc);
  PieceType targetPt = var->autoMoveTarget[pt];
  if (targetPt == NO_PIECE_TYPE)
      return MOVE_NONE;

  Bitboard targets = pieces(~us, targetPt);
  if (!targets && targetPt == KING && king_type() != KING)
      targets = pieces(~us, king_type());
  if (!targets)
      return MOVE_NONE;

  auto best_step = [&](Bitboard candidates) {
      int bestDist = 1000;
      Square best = SQ_NONE;
      for (; candidates;)
      {
          const Square to = pop_lsb(candidates);
          int dist = 1000;
          for (Bitboard ts = targets; ts;)
          {
              const Square target = pop_lsb(ts);
              dist = std::min(dist, std::max(std::abs(file_of(to) - file_of(target)),
                                             std::abs(rank_of(to) - rank_of(target))));
          }
          if (dist < bestDist)
          {
              bestDist = dist;
              best = to;
          }
      }
      return best;
  };

  const Bitboard steps = (attacks_from(us, pt, from) | moves_from(us, pt, from)) & board_bb();
  Bitboard reach = steps & ~pieces(us);
  // The forced step may crush any friendly piece, including its own royal.
  if (self_capture(pt))
      reach |= pieces(us) & attacks_bb<KING>(from) & board_bb();
  // Drop destinations whose occupant this piece is forbidden to capture.
  for (Bitboard cand = reach; cand;)
  {
      const Square to = pop_lsb(cand);
      const Piece victim = piece_on(to);
      if (victim != NO_PIECE && (var->captureForbiddenByColor[us][pt] & type_of(victim)))
          reach &= ~square_bb(to);
  }

  if (!var->autoMoveSidestep)
  {
      const Square bestAll = best_step(steps);
      if (bestAll == SQ_NONE || !(reach & bestAll))
          return MOVE_NONE;
  }

  const Square best = best_step(reach);
  return best == SQ_NONE ? MOVE_NONE : make_move(from, best);
}

Move Position::forced_auto_move() const {
  return forced_auto_move_for(sideToMove);
}


/// Position::checked_pseudo_royals computes a bitboard of
/// all pseudo-royal pieces of a particular color that are in check
Bitboard Position::checked_pseudo_royals(Color c) const {
  assert(pseudo_royal_types());
  const bool blastOnCapture = blast_on_capture();
  Bitboard checked = 0;
  Bitboard occupied = pieces();
  Bitboard pseudoRoyals = st->pseudoRoyals & pieces(c);
  Bitboard pseudoRoyalCandidates = var->dupleCheck ? st->pseudoRoyalCandidates & pieces(c) : Bitboard(0);
  if (!pseudoRoyals && !pseudoRoyalCandidates)
      return checked;
  Bitboard pseudoRoyalsTheirs = (blastOnCapture && !blast_promotion())
                              ? st->pseudoRoyals & pieces(~c)
                              : Bitboard(0);
  const bool blastRelevant = bool(pseudoRoyalsTheirs);

  // If royal pieces are immune to blasts, then their checks remain threats even
  // when the attacker is inside the blast radius. Build a bitboard of such
  // blast-immune pieces.
  Bitboard blastImmune = blastRelevant ? blast_immune_bb() : Bitboard(0);
  Bitboard vulnerablePseudoRoyalsTheirs = pseudoRoyalsTheirs & ~blastImmune;

  auto is_checked = [&](Square sr) {
      return (!blastRelevant || !(vulnerablePseudoRoyalsTheirs & blast_pattern(sr)))
          && (attackers_to(sr, occupied, ~c) & ~freeze_squares(~c));
  };

  while (pseudoRoyals)
  {
      Square sr = pop_lsb(pseudoRoyals);
      if (is_checked(sr))
          checked |= sr;
  }

  // Look for duple check
  if (var->dupleCheck)
  {
      Bitboard allAttacked = 0;
      while (pseudoRoyalCandidates)
      {
          Square sr = pop_lsb(pseudoRoyalCandidates);
          if (is_checked(sr))
              allAttacked |= sr;
          else
              // If at least one isn't attacked, it is not a duple check
              return checked;
      }
      checked |= allAttacked;
  }
  return checked;
}

/// Position::checked_anti_royals computes a bitboard of
/// all anti-royal pieces of a particular color that are NOT attacked
Bitboard Position::checked_anti_royals(Color c) const {
  assert(anti_royal_types());
  const bool blastOnCapture = blast_on_capture();

  Bitboard occupied = pieces();
  Bitboard vulnerableEnemyRoyals = 0;
  if (blastOnCapture)
      vulnerableEnemyRoyals = ((st->pseudoRoyals | pieces(king_type())) & pieces(~c) & occupied) & ~blast_immune_bb();

  Bitboard checked = 0;
  for (PieceSet ps = anti_royal_types(); ps; )
  {
      PieceType pt = pop_lsb(ps);
      if (count(c, pt) <= anti_royal_count())
      {
          if (count(c, pt) > 0)
          {
              Bitboard antiRoyals = pieces(c, pt);
              while (antiRoyals)
              {
                  Square sr = pop_lsb(antiRoyals);
                  Bitboard attackers = attackers_to(sr, occupied, ~c)
                                     & ~freeze_squares(~c);
                  if (anti_royal_king_mutually_immune())
                      attackers &= ~pieces(~c, king_type());
                  if (!attackers
                      || (blastOnCapture && (vulnerableEnemyRoyals & blast_pattern(sr))))
                      checked |= sr;
              }
          }
          else
              checked = board_bb(); // Check can't be resolved if piece is gone
      }
  }
  return checked;
}


Bitboard Position::compute_surround_capture_mask(Square moverSq, Bitboard usPieces, Bitboard themPieces, Bitboard occupied) const {
  Bitboard mask = 0;
  if (!(surround_capture_opposite() || surround_capture_intervene() || surround_capture_edge()))
      return mask;

  // connectDirections only holds the eight unit steps (see Variant::conclude()),
  // so every hop must stay on the variant's board and remain adjacent to its
  // predecessor: raw square arithmetic would wrap h5 + EAST into a6 on boards
  // filling the capacity grid, and step off capacity-only squares on sub-capacity
  // boards (breaking surroundCaptureEdge, which relies on "beyond" being off-board).
  auto stepped_ok = [this](Square from, Square to) {
      return is_ok(to) && (square_bb(to) & board_bb()) && distance(from, to) == 1;
  };

  for (int sign : {-1, 1})
  {
      for (const Direction& d : var->connectDirections)
      {
          Direction mod_d = d * sign;
          Square s = moverSq + mod_d;
          if (!stepped_ok(moverSq, s) || !(square_bb(s) & themPieces & occupied))
              continue;

          if (s & surround_capture_max_region())
          {
              bool surrounded = true;
              Bitboard adj = attacks_bb<WAZIR>(s, occupied) & board_bb();
              while (adj)
              {
                  Square s2 = pop_lsb(adj);
                  if (!((s2 & surround_capture_hostile_region()) || (s2 & usPieces & occupied) || (s2 == moverSq)))
                  {
                      surrounded = false;
                      break;
                  }
              }
              if (surrounded)
                  mask |= s;
              else
                  continue;
          }

          Square oppSquare = s + mod_d;
          if (!stepped_ok(s, oppSquare))
          {
              if (surround_capture_edge())
                  mask |= s;
          }
          else if (surround_capture_opposite())
          {
              Bitboard captured = 0;
              Square end = s;
              for (int i = 0; i < var->surroundCaptureCount; ++i)
              {
                  if (!(square_bb(end) & themPieces & occupied))
                  {
                      captured = 0;
                      break;
                  }
                  captured |= square_bb(end);
                  Square next = Square(end + mod_d);
                  if (!stepped_ok(end, next))
                  {
                      end = SQ_NONE;
                      break;
                  }
                  end = next;
              }

              if (captured && is_ok(end)
                  && ((usPieces & end & occupied) || end == moverSq
                      || (surround_capture_hostile_region() & end)))
                  mask |= captured;
          }
      }
  }
  if (surround_capture_intervene())
  {
      for (const Direction& d : var->connectDirections)
      {
          Square s1 = moverSq + d;
          Square s2 = moverSq - d;
          if (stepped_ok(moverSq, s1) && stepped_ok(moverSq, s2) && (themPieces & s1 & occupied) && (themPieces & s2 & occupied))
              mask |= square_bb(s1) | s2;
      }
  }
  return mask;
}

Bitboard Position::compute_liberty_group(Square root, Bitboard groupPieces, Bitboard occupied,
                                         bool& hasLiberty) const {
  Bitboard group = 0, fringe = square_bb(root);
  hasLiberty = false;

  while (fringe)
  {
      Square s = pop_lsb(fringe);
      group |= s;
      Bitboard adjacent = attacks_bb<WAZIR>(s, occupied) & board_bb();
      if (adjacent & ~occupied)
          hasLiberty = true;
      fringe |= adjacent & groupPieces & ~group;
  }

  return group;
}

Bitboard Position::compute_liberty_capture_mask(Square placed, Color us, Bitboard occupied) const {
  Bitboard mask = 0;
  Bitboard candidates = attacks_bb<WAZIR>(placed, occupied) & board_bb() & pieces(~us);

  while (candidates)
  {
      Square root = lsb(candidates);
      bool hasLiberty;
      Bitboard group = compute_liberty_group(root, pieces(~us), occupied, hasLiberty);
      candidates &= ~group;
      if (!hasLiberty)
          mask |= group;
  }

  return mask;
}

bool Position::liberty_drop_legal(Move m, Color us) const {
  assert(var->libertyCapture != LibertyAction::NONE
      || var->libertySelfCapture != LibertyAction::NONE);

  Square to = is_gating(m) && !laser_game() && !is_drop_move(m) ? gating_square(m) : to_sq(m);
  Square to2 = paired_drop(m) ? secondary_drop_square(m) : SQ_NONE;
  Bitboard placed = square_bb(to);
  if (to2 != SQ_NONE)
      placed |= square_bb(to2);

  Bitboard occupied = pieces() | placed;
  Bitboard captured = compute_liberty_capture_mask(to, us, occupied);
  if (to2 != SQ_NONE)
      captured |= compute_liberty_capture_mask(to2, us, occupied);
  if (captured && var->libertyCapture == LibertyAction::FORBID)
      return false;
  if (var->libertyCapture == LibertyAction::REMOVE)
      occupied &= ~captured;

  Bitboard placedGroups = placed;
  Bitboard groupPieces = pieces(us) | placed;
  bool anyLiberty = false;
  while (placedGroups)
  {
      Square root = pop_lsb(placedGroups);
      bool groupHasLiberty;
      Bitboard group = compute_liberty_group(root, groupPieces, occupied, groupHasLiberty);
      placedGroups &= ~group;
      if (!groupHasLiberty && var->libertySelfCapture == LibertyAction::FORBID)
          return false;
      anyLiberty |= groupHasLiberty;
  }

  return anyLiberty || var->libertySelfCapture != LibertyAction::FORBID;
}


bool Position::placement_rules_legal(Move m, Color us) const {
  const bool dropMove = is_drop_move(m);
  const bool pairedGating = !dropMove && paired_drop(m) && is_gating(m) && !laser_game()
                         && gating_type(m) != NO_PIECE_TYPE
                         && gating_move_blocks_occupancy(m);

  auto hopper_potential_after_move = [&](Square sq) {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      Piece placed = piece_on(sq);
      if (placed == NO_PIECE || color_of(placed) != us)
          return true;
      return bool(hopper_immobility_potential(us, type_of(placed), sq));
  };

  auto mover_immobility_legal = [&]() {
      PieceType pt = type_of(moved_piece(m));
      bool moverRemovedByBlast = false;
      if (!(blast_immune_types() & pt))
      {
          bool rifleShot = rifle_capture(m) && capture(m) && type_of(m) != CASTLING;
          Square effectiveTo = rifleShot ? from_sq(m) : to_sq(m);
          Square shotSq = capture(m) ? capture_square(m) : to_sq(m);
          Square captureBlastCenter = blast_on_capture_mover_center() ? effectiveTo : shotSq;
          if ((capture(m) || rifleShot) && blast_on_capture(m))
          {
              moverRemovedByBlast = (blast_on_capture(moved_piece(m), captured_piece(m))
                                     && blast_center() && !blast_has_noncenter())
                                 || (blast_center() && effectiveTo == captureBlastCenter);
          }
          else if ((blast_on_move() && !capture(m) && !is_self_destruct(m))
                || (blast_on_self_destruct() && is_self_destruct(m)))
              moverRemovedByBlast = blast_center();
      }

      if (moverRemovedByBlast)
          return true;

      PieceType movePt = effective_piece_type(pt);
      const PieceInfo* pInfo = pieceMap.get(movePt);
      bool hasPotentialMove = PseudoMoves[0][us][movePt][to_sq(m)] & board_bb();
      if (pInfo->has_hopper_like_movement())
          hasPotentialMove = pInfo->has_typed_universal_hopper()
                           ? hopper_potential_after_move(to_sq(m))
                           : bool(hopper_immobility_potential(us, movePt, to_sq(m)));
      return hasPotentialMove;
  };

  if (!dropMove && !pairedGating)
  {
      if (!immobility_illegal() || type_of(m) != NORMAL)
          return true;
      return mover_immobility_legal();
  }

  SimulatedMoveGuard guard(*this, m);
  SimulatedMoveInfo simulated = simulated_move_info(m, false);
  SimulatedMoveInfoGuard simulatedView(*this);
  simulatedView.set(simulated);
  Bitboard occupied = simulated.placementOccupancy;

  std::array<Square, 2> placementSquares = {SQ_NONE, SQ_NONE};
  std::array<Piece, 2> placementPieces = {NO_PIECE, NO_PIECE};
  int placementCount = 0;
  if (dropMove)
  {
      placementSquares[placementCount] = to_sq(m);
      placementPieces[placementCount++] = moved_piece(m);
      if (paired_drop(m))
      {
          placementSquares[placementCount] = secondary_drop_square(m);
          placementPieces[placementCount++] = moved_piece(m);
      }
  }
  else
  {
      placementSquares[placementCount] = gating_square(m);
      placementPieces[placementCount++] = make_piece(us, gating_type(m));
      placementSquares[placementCount] = secondary_drop_square(m);
      placementPieces[placementCount++] = make_piece(us, gating_type(m));
  }

  auto piece_after = [&](Square sq) {
      for (int i = 0; i < placementCount; ++i)
          if (placementSquares[i] == sq)
              return placementPieces[i];
      return piece_at(sq, occupied);
  };

  if ((var->libertyCapture != LibertyAction::NONE
       || var->libertySelfCapture != LibertyAction::NONE)
      && !liberty_drop_legal(m, us))
      return false;

  PieceType placedType = type_of(placementPieces[0]);
  if (dropMove && !(var->isPriorityDrop & piece_set(placedType)) && priorityDropCountInHand[us] > 0)
      return false;
  if (pairedGating && gating_from_hand()
      && !(var->isPriorityDrop & piece_set(placedType)) && priorityDropCountInHand[us] > 0)
      return false;

  // Illegal placement creating an alternating 2x2 checker pattern (Crossway-style).
  if (var->alternating2x2DropIllegal)
      for (int i = 0; i < placementCount; ++i)
      {
          Square target = placementSquares[i];
          int tf = int(file_of(target));
          int tr = int(rank_of(target));
          for (int f = tf - 1; f <= tf; ++f)
              for (int r = tr - 1; r <= tr; ++r)
              {
                  if (f < int(FILE_A) || r < int(RANK_1)
                      || f + 1 > int(max_file()) || r + 1 > int(max_rank()))
                      continue;

                  Square s00 = make_square(File(f), Rank(r));
                  Square s10 = make_square(File(f + 1), Rank(r));
                  Square s01 = make_square(File(f), Rank(r + 1));
                  Square s11 = make_square(File(f + 1), Rank(r + 1));
                  Piece p00 = piece_after(s00);
                  Piece p10 = piece_after(s10);
                  Piece p01 = piece_after(s01);
                  Piece p11 = piece_after(s11);

                  if (p00 == NO_PIECE || p10 == NO_PIECE || p01 == NO_PIECE || p11 == NO_PIECE)
                      continue;

                  Color c00 = color_of(p00);
                  Color c10 = color_of(p10);
                  Color c01 = color_of(p01);
                  Color c11 = color_of(p11);
                  if (c00 == c11 && c10 == c01 && c00 != c10)
                      return false;
              }
      }

  // Pathway-style placement legality:
  // either no orthogonal adjacencies, or exactly one friendly orthogonal adjacency.
  if (var->pathwayDropRule)
      for (int i = 0; i < placementCount; ++i)
      {
          Square target = placementSquares[i];
          int friendly = 0;
          int enemy = 0;
          int tf = int(file_of(target));
          int tr = int(rank_of(target));

          auto count_adjacent = [&](int f, int r) {
              if (f < int(FILE_A) || r < int(RANK_1)
                  || f > int(max_file()) || r > int(max_rank()))
                  return;
              Piece p = piece_after(make_square(File(f), Rank(r)));
              if (p == NO_PIECE)
                  return;
              if (color_of(p) == us)
                  ++friendly;
              else
                  ++enemy;
          };

          count_adjacent(tf, tr + 1);
          count_adjacent(tf, tr - 1);
          count_adjacent(tf + 1, tr);
          count_adjacent(tf - 1, tr);
          if (friendly != 1 && friendly + enemy != 0)
              return false;
      }

  if (var->reciprocalWeakConnectionDrop
      || var->weakCrosscutDropIllegal
      || var->weakConnectionNobiImpossible)
  {
      auto has_color_at = [&](Color c, Square sq, Color placedColor, Square hypotheticalSq) {
          if (sq == hypotheticalSq)
              return c == placedColor;
          Piece p = piece_after(sq);
          return p != NO_PIECE && color_of(p) == c;
      };

      auto weak_link_between = [&](Color c, Color placedColor, Square hypotheticalSq, Square a, Square b) {
          if (!is_ok(a) || !is_ok(b))
              return false;
          if (!has_color_at(c, a, placedColor, hypotheticalSq)
              || !has_color_at(c, b, placedColor, hypotheticalSq))
              return false;
          int df = std::abs(int(file_of(a)) - int(file_of(b)));
          int dr = std::abs(int(rank_of(a)) - int(rank_of(b)));
          if (df != 1 || dr != 1)
              return false;

          Square bridge1 = make_square(file_of(a), rank_of(b));
          Square bridge2 = make_square(file_of(b), rank_of(a));
          return !has_color_at(c, bridge1, placedColor, hypotheticalSq)
              && !has_color_at(c, bridge2, placedColor, hypotheticalSq);
      };

      auto created_weak_link_anchor_count = [&](Color c, Color placedColor, Square target,
                                                Square hypotheticalSq, std::array<Square, 4>& anchors) {
          int anchorCount = 0;
          static constexpr int dfile[4] = {1, -1, 1, -1};
          static constexpr int drank[4] = {1, 1, -1, -1};
          for (int i = 0; i < 4; ++i)
          {
              int nf = int(file_of(target)) + dfile[i];
              int nr = int(rank_of(target)) + drank[i];
              if (nf < int(FILE_A) || nf > int(max_file())
                  || nr < int(RANK_1) || nr > int(max_rank()))
                  continue;

              Square diag = make_square(File(nf), Rank(nr));
              if (weak_link_between(c, placedColor, hypotheticalSq, target, diag))
                  anchors[anchorCount++] = diag;
          }
          return anchorCount;
      };

      auto strong_nonweak_followup_exists = [&](Square anchor) {
          // Raw square arithmetic wraps across file/rank seams and accepts
          // squares off a sub-capacity board. Step like a real move instead.
          auto step_to = [&](Square from, int df, int dr) -> Square {
              Square to = SQ_NONE;
              return advance_square(*this, from, df, dr, to) && (board_bb() & to) ? to : SQ_NONE;
          };
          auto on_board = [&](Square sq) { return sq != SQ_NONE; };
          auto occupied_any = [&](Square sq) { return bool(occupied & sq); };
          auto friend_at = [&](Square sq) {
              Piece p = piece_after(sq);
              return p != NO_PIECE && color_of(p) == us;
          };
          auto enemy_at = [&](Square sq) {
              Piece p = piece_after(sq);
              return p != NO_PIECE && color_of(p) == ~us;
          };
          auto not_friend_at = [&](Square sq) { return !friend_at(sq); };

          auto pattern_blocked = [&](Square q) {
              Square north = step_to(anchor, 0, 1);
              if (on_board(north) && q == north)
              {
                  Square nn = step_to(q, 0, 1), nne = step_to(q, 1, 1), nnw = step_to(q, -1, 1);
                  Square aNE = step_to(anchor, 1, 1), aNW = step_to(anchor, -1, 1);
                  return (on_board(nne) && friend_at(nne) && on_board(nn) && not_friend_at(nn) && on_board(aNE) && not_friend_at(aNE))
                      || (on_board(nnw) && friend_at(nnw) && on_board(nn) && not_friend_at(nn) && on_board(aNW) && not_friend_at(aNW))
                      || (on_board(nn) && friend_at(nn) && on_board(nne) && enemy_at(nne) && on_board(aNE) && enemy_at(aNE))
                      || (on_board(nn) && friend_at(nn) && on_board(nnw) && enemy_at(nnw) && on_board(aNW) && enemy_at(aNW));
              }
              Square south = step_to(anchor, 0, -1);
              if (on_board(south) && q == south)
              {
                  Square ss = step_to(q, 0, -1), sse = step_to(q, 1, -1), ssw = step_to(q, -1, -1);
                  Square aSE = step_to(anchor, 1, -1), aSW = step_to(anchor, -1, -1);
                  return (on_board(sse) && friend_at(sse) && on_board(ss) && not_friend_at(ss) && on_board(aSE) && not_friend_at(aSE))
                      || (on_board(ssw) && friend_at(ssw) && on_board(ss) && not_friend_at(ss) && on_board(aSW) && not_friend_at(aSW))
                      || (on_board(ss) && friend_at(ss) && on_board(sse) && enemy_at(sse) && on_board(aSE) && enemy_at(aSE))
                      || (on_board(ss) && friend_at(ss) && on_board(ssw) && enemy_at(ssw) && on_board(aSW) && enemy_at(aSW));
              }
              Square east = step_to(anchor, 1, 0);
              if (on_board(east) && q == east)
              {
                  Square ee = step_to(q, 1, 0), nee = step_to(q, 1, 1), see = step_to(q, 1, -1);
                  Square aNE = step_to(anchor, 1, 1), aSE = step_to(anchor, 1, -1);
                  return (on_board(nee) && friend_at(nee) && on_board(ee) && not_friend_at(ee) && on_board(aNE) && not_friend_at(aNE))
                      || (on_board(see) && friend_at(see) && on_board(ee) && not_friend_at(ee) && on_board(aSE) && not_friend_at(aSE))
                      || (on_board(ee) && friend_at(ee) && on_board(nee) && enemy_at(nee) && on_board(aNE) && enemy_at(aNE))
                      || (on_board(ee) && friend_at(ee) && on_board(see) && enemy_at(see) && on_board(aSE) && enemy_at(aSE));
              }
              Square west = step_to(anchor, -1, 0);
              if (on_board(west) && q == west)
              {
                  Square ww = step_to(q, -1, 0), nww = step_to(q, -1, 1), sww = step_to(q, -1, -1);
                  Square aNW = step_to(anchor, -1, 1), aSW = step_to(anchor, -1, -1);
                  return (on_board(nww) && friend_at(nww) && on_board(ww) && not_friend_at(ww) && on_board(aNW) && not_friend_at(aNW))
                      || (on_board(sww) && friend_at(sww) && on_board(ww) && not_friend_at(ww) && on_board(aSW) && not_friend_at(aSW))
                      || (on_board(ww) && friend_at(ww) && on_board(nww) && enemy_at(nww) && on_board(aNW) && enemy_at(aNW))
                      || (on_board(ww) && friend_at(ww) && on_board(sww) && enemy_at(sww) && on_board(aSW) && enemy_at(aSW));
              }
              return true;
          };

          static constexpr int orth[4][2] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}};
          for (const auto& d : orth)
          {
              Square q = step_to(anchor, d[0], d[1]);
              if (!on_board(q) || occupied_any(q))
                  continue;
              if (!pattern_blocked(q))
                  return true;
          }
          return false;
      };

      for (int i = 0; i < placementCount; ++i)
      {
          Square target = placementSquares[i];
          std::array<Square, 4> weakFriendlyAnchors{};
          int weakFriendlyAnchorCount = created_weak_link_anchor_count(us, us, target, SQ_NONE, weakFriendlyAnchors);
          if (!weakFriendlyAnchorCount)
              continue;

          if (var->reciprocalWeakConnectionDrop)
          {
              std::array<Square, 4> opponentAnchors{};
              if (!created_weak_link_anchor_count(~us, ~us, target, target, opponentAnchors))
                  return false;
          }

          if (var->weakConnectionNobiImpossible)
              for (int idx = 0; idx < weakFriendlyAnchorCount; ++idx)
                  if (strong_nonweak_followup_exists(weakFriendlyAnchors[idx]))
                      return false;

          if (var->weakCrosscutDropIllegal)
          {
              const struct { int of1, or1, of2, or2, dff, drr; } patterns[] = {
                  {0, 1, 1, 0, 1, 1}, {0, 1, -1, 0, -1, 1},
                  {0, -1, 1, 0, 1, -1}, {0, -1, -1, 0, -1, -1},
              };
              for (const auto& p : patterns)
              {
                  int f1 = int(file_of(target)) + p.of1;
                  int r1 = int(rank_of(target)) + p.or1;
                  int f2 = int(file_of(target)) + p.of2;
                  int r2 = int(rank_of(target)) + p.or2;
                  int fd = int(file_of(target)) + p.dff;
                  int rd = int(rank_of(target)) + p.drr;
                  if (f1 < int(FILE_A) || f1 > int(max_file()) || r1 < int(RANK_1) || r1 > int(max_rank())
                      || f2 < int(FILE_A) || f2 > int(max_file()) || r2 < int(RANK_1) || r2 > int(max_rank())
                      || fd < int(FILE_A) || fd > int(max_file()) || rd < int(RANK_1) || rd > int(max_rank()))
                      continue;

                  Piece p1 = piece_after(make_square(File(f1), Rank(r1)));
                  Piece p2 = piece_after(make_square(File(f2), Rank(r2)));
                  Piece pd = piece_after(make_square(File(fd), Rank(rd)));
                  if (p1 != NO_PIECE && p2 != NO_PIECE && pd != NO_PIECE
                      && color_of(p1) == ~us && color_of(p2) == ~us && color_of(pd) == us)
                      return false;
              }
          }
      }
  }

  if (immobility_illegal())
  {
      if (pairedGating && type_of(m) == NORMAL && !mover_immobility_legal())
          return false;

      for (int i = 0; i < placementCount; ++i)
      {
          PieceType pt = type_of(placementPieces[i]);
          bool moverRemovedByBlast = false;
          if (dropMove && !(blast_immune_types() & pt))
          {
              bool rifleShot = rifle_capture(m) && capture(m) && type_of(m) != CASTLING;
              Square effectiveTo = rifleShot ? from_sq(m) : to_sq(m);
              if ((capture(m) || rifleShot) && blast_on_capture(m))
              {
                  Square captureBlastCenter = blast_on_capture_mover_center()
                                            ? (rifleShot ? from_sq(m) : to_sq(m))
                                            : capture_square(m);
                  moverRemovedByBlast = (blast_on_capture(moved_piece(m), captured_piece(m))
                                         && blast_center() && !blast_has_noncenter())
                                     || (blast_center() && placementSquares[i] == captureBlastCenter
                                         && placementSquares[i] == effectiveTo);
              }
              else if ((blast_on_move() && !capture(m) && !is_self_destruct(m))
                    || (blast_on_self_destruct() && is_self_destruct(m)))
                  moverRemovedByBlast = blast_center();
          }

          if (!moverRemovedByBlast)
          {
              PieceType movePt = effective_piece_type(pt);
              const PieceInfo* pInfo = pieceMap.get(movePt);
              bool hasPotentialMove = PseudoMoves[0][us][movePt][placementSquares[i]] & board_bb();
              if (pInfo->has_hopper_like_movement())
                  hasPotentialMove = pInfo->has_typed_universal_hopper()
                                   ? hopper_potential_after_move(placementSquares[i])
                                   : bool(hopper_immobility_potential(us, movePt, placementSquares[i]));
              if (!hasPotentialMove)
                  return false;
          }
      }
  }

  return true;
}


Bitboard Position::compute_remove_connect_n_mask(
    const std::vector<Bitboard>& baseLines,
    Bitboard alreadyRemoved,
    Bitboard blastMask,
    Bitboard& connectMask,
    const SimulatedMoveInfo* simulated) const
{
    Bitboard removalMask = 0;

    auto piece_at = [&](Square sq) {
        if (!simulated || simulated->typeOccupancy.empty())
            return piece_on(sq);
        return simulated->piece_on(sq);
    };

    if (blast_promotion() && blastMask)
    {
        Bitboard b = blastMask;
        while (b)
        {
            Square sq = pop_lsb(b);
            Piece p = piece_at(sq);
            if (p != NO_PIECE && promoted_piece_type(type_of(p)) != NO_PIECE_TYPE)
                alreadyRemoved &= ~square_bb(sq);
        }
    }

    auto mark_line = [&](Bitboard line) {
        for (Direction d : var->connectDirections)
        {
            if (topology_wraps())
            {
                auto [dr, df] = decode_direction(d);
                Bitboard lineSquares = line;
                while (lineSquares)
                {
                    Square end = pop_lsb(lineSquares);
                    Bitboard seq = square_bb(end);
                    Square cur = end;
                    bool ok = true;

                    for (int i = 1; i < remove_connect_n(); ++i)
                    {
                        Square prev = SQ_NONE;
                        if (!wrapped_destination_square(cur, -df, -dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), prev))
                        {
                            ok = false;
                            break;
                        }

                        Bitboard prev_bb = square_bb(prev);
                        if (!(line & prev_bb))
                        {
                            ok = false;
                            break;
                        }

                        seq |= prev_bb;
                        cur = prev;
                    }

                    if (ok)
                    {
                        removalMask |= seq;
                        connectMask |= seq;
                    }
                }
            }
            else
            {
                Bitboard temp = line;
                for (int i = 1; i < remove_connect_n(); ++i)
                    temp &= shift(d, temp);
                Bitboard lineStarts = temp;
                while (lineStarts)
                {
                    Square start = pop_lsb(lineStarts);
                    for (int i = 0; i < remove_connect_n(); ++i)
                    {
                        Square sq = start - i * d;
                        if (is_ok(sq))
                        {
                            removalMask |= sq;
                            connectMask |= sq;
                        }
                    }
                }
            }
        }
    };

    if (remove_connect_n_by_type())
    {
        for (PieceSet ps = variant()->pieceTypes; ps; )
        {
            PieceType pt = pop_lsb(ps);
            Bitboard line = baseLines[pt];
            if (blast_promotion() && blastMask)
            {
                Bitboard b = blastMask;
                while (b)
                {
                    Square sq = pop_lsb(b);
                    Piece p = piece_at(sq);
                    if (p == NO_PIECE)
                        continue;
                    PieceType fromPt = type_of(p);
                    PieceType toPt = promoted_piece_type(fromPt);
                    if (fromPt == pt)
                        line &= ~square_bb(sq);
                    if (toPt == pt)
                        line |= square_bb(sq);
                }
            }
            line &= ~(alreadyRemoved & ~connectMask);
            mark_line(line);
        }
    }
    else
    {
        Bitboard whiteLine = baseLines[WHITE];
        Bitboard blackLine = baseLines[BLACK];
        if (blast_promotion() && blastMask)
        {
            Bitboard b = blastMask;
            while (b)
            {
                Square sq = pop_lsb(b);
                Piece p = piece_at(sq);
                if (p == NO_PIECE)
                    continue;
                if (promoted_piece_type(type_of(p)) == NO_PIECE_TYPE)
                {
                    if (color_of(p) == WHITE)
                        whiteLine &= ~square_bb(sq);
                    else
                        blackLine &= ~square_bb(sq);
                }
            }
        }
        whiteLine &= ~(alreadyRemoved & ~connectMask);
        blackLine &= ~(alreadyRemoved & ~connectMask);
        mark_line(whiteLine);
        mark_line(blackLine);
    }

    return removalMask;
}


SimulatedMoveInfo Position::simulated_move_info(Move m, bool withEffects) const {
  SimulatedMoveInfo info;
  info.colorOccupancy[WHITE] = pieces(WHITE);
  info.colorOccupancy[BLACK] = pieces(BLACK);
  if (gravity() != NO_GRAVITY
      || blast_promotion()
      || var->changingColorPieceTypes
      || var->blastPassiveTypes
      || var->captureMorph
      || var->hasMoveMorph
      || var->stackingPieceTypes
      || var->stackedPieceTypes
      || commit_gates()
      || (var->surroundClaimPiece != NO_PIECE_TYPE && var->surroundClaimRegion)
      || flip_enclosed_pieces())
  {
      info.typeOccupancy.resize(COLOR_NB * PIECE_TYPE_NB);
      info.type_pieces(WHITE, ALL_PIECES) = pieces(WHITE);
      info.type_pieces(BLACK, ALL_PIECES) = pieces(BLACK);
      for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
      {
          info.type_pieces(WHITE, pt) = pieces(WHITE, pt);
          info.type_pieces(BLACK, pt) = pieces(BLACK, pt);
      }
  }
  info.freezerOccupancy[WHITE] = pieces(WHITE, var->freezePieceTypes);
  info.freezerOccupancy[BLACK] = pieces(BLACK, var->freezePieceTypes);
  info.freezeImmuneOccupancy[WHITE] = pieces(WHITE, var->freezeImmunePieceTypes);
  info.freezeImmuneOccupancy[BLACK] = pieces(BLACK, var->freezeImmunePieceTypes);
  info.pawnOccupancy = pieces(PAWN);
  for (PieceSet ps = blast_immune_types(); ps; )
      info.blastImmuneOccupancy |= pieces(pop_lsb(ps));
  info.from = from_sq(m);
  info.to = to_sq(m);
  info.castling = type_of(m) == CASTLING;
  info.enPassant = type_of(m) == EN_PASSANT;
  info.clone = is_clone_move(m);
  info.paired = paired_drop(m);

  if (is_pass(m))
  {
      info.relocatedOccupancy = info.effectOccupancy = info.placementOccupancy = pieces();
      info.occupiedAfterEffects = pieces();
      return info;
  }

  const bool dropMove = is_drop_move(m);
  const bool stackMove = is_stack_move(m);
  const bool unstackMove = is_unstack_move(m);
  const bool isCapture = capture(m);
  info.captureSquare = isCapture ? capture_square(m) : SQ_NONE;
  const bool primaryPieceCapture = is_ok(info.captureSquare) && piece_on(info.captureSquare) != NO_PIECE;
  Bitboard extraCapture = 0;
  if (isCapture && is_jump_capture(m))
      extraCapture = jump_capture_mask(info.from, info.to) & ~square_bb(info.captureSquare);
  else if (is_two_leg(m))
  {
      detail::TwoLegPath captures = resolve_two_leg_move(m);
      // A quiet two-leg move has no primary capture square; keep all
      // (here: no) victims as extra captures instead of masking with SQ_NONE.
      extraCapture = captures.captures;
      if (is_ok(info.captureSquare))
          extraCapture &= ~square_bb(info.captureSquare);
  }
  info.rifle = rifle_capture(m) && isCapture && !info.castling;
  info.stationary = info.rifle;
  info.effectiveTo = info.rifle ? info.from : info.to;
  info.secondarySquare = info.paired ? secondary_drop_square(m) : SQ_NONE;
  const bool wallPlacement = is_gating(m) && !laser_game() && is_ok(gating_square(m))
                          && walling(sideToMove) && (!wall_or_move() || info.from == info.to);
  const bool pureWallMove = wallPlacement && wall_or_move() && info.from == info.to;

  // Enclosed pieces are flipped before the mover is placed, after any primary
  // capture has been removed. Keep that ordering for simulated effects too.
  if (flip_enclosed_pieces())
  {
      std::array<Bitboard, COLOR_NB> beforeMove = info.colorOccupancy;
      Bitboard removed = extraCapture;
      if (is_ok(info.captureSquare))
          removed |= square_bb(info.captureSquare);
      beforeMove[WHITE] &= ~removed;
      beforeMove[BLACK] &= ~removed;

      Bitboard flipped = 0;
      if (flip_enclosed_pieces() == REVERSI)
      {
          Bitboard anchors = attacks_bb(sideToMove, QUEEN, info.to, ~beforeMove[~sideToMove])
                           & ~PseudoAttacks[sideToMove][KING][info.to]
                           & beforeMove[sideToMove];
          while (anchors)
              flipped |= between_bb(pop_lsb(anchors), info.to) ^ info.to;
      }
      else
      {
          assert((flip_enclosed_pieces() == ATAXX) || (flip_enclosed_pieces() == QUADWRANGLE));
          if (flip_enclosed_pieces() == ATAXX
              || (flip_enclosed_pieces() == QUADWRANGLE
                  && (PseudoAttacks[sideToMove][KING][info.to] & beforeMove[sideToMove]
                      || type_of(m) == NORMAL)))
              flipped = PseudoAttacks[sideToMove][KING][info.to] & beforeMove[~sideToMove];
      }

      flipped &= beforeMove[~sideToMove];
      info.colorOccupancy[~sideToMove] &= ~flipped;
      info.colorOccupancy[sideToMove] |= flipped;
      if (!info.typeOccupancy.empty())
      {
          info.type_pieces(~sideToMove, ALL_PIECES) &= ~flipped;
          info.type_pieces(sideToMove, ALL_PIECES) |= flipped;
          for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
          {
              Bitboard flippedType = info.type_pieces(~sideToMove, pt) & flipped;
              info.type_pieces(~sideToMove, pt) &= ~flipped;
              info.type_pieces(sideToMove, pt) |= flippedType;
          }
      }
      info.freezerOccupancy[~sideToMove] &= ~flipped;
      info.freezerOccupancy[sideToMove] |= flipped & pieces(~sideToMove, var->freezePieceTypes);
      info.freezeImmuneOccupancy[~sideToMove] &= ~flipped;
      info.freezeImmuneOccupancy[sideToMove] |= flipped & pieces(~sideToMove, var->freezeImmunePieceTypes);
  }

  auto final_piece_type = [&]() {
      if (dropMove)
          return dropped_piece_type(m);

      PieceType pt = type_of(moved_piece(m));
      if (is_promotion_move(m))
          return promotion_type(m);
      if (type_of(m) == PIECE_PROMOTION || is_two_leg_promotion(m))
          return promoted_piece_type(pt);
      if (type_of(m) == PIECE_DEMOTION)
      {
          Piece unpromoted = unpromoted_piece_on(info.from);
          if (unpromoted != NO_PIECE)
              pt = type_of(unpromoted);
      }
      if (capture_morph() && isCapture && is_ok(info.captureSquare))
      {
          Piece captured = piece_on(info.captureSquare);
          if (captured != NO_PIECE
              && !(rex_exclusive_morph() && type_of(moved_piece(m)) == KING))
              pt = type_of(captured);
      }
      if (pt < PIECE_TYPE_NB && var->moveMorphPieceType[pt] != NO_PIECE_TYPE)
          pt = var->moveMorphPieceType[pt];
      return pt;
  };
  PieceType placedType = final_piece_type();
  if (stackMove)
  {
      placedType = var->combined_piece_type(type_of(moved_piece(m)), type_of(piece_on(info.to)));
      if (placedType < PIECE_TYPE_NB && var->moveMorphPieceType[placedType] != NO_PIECE_TYPE)
          placedType = var->moveMorphPieceType[placedType];
  }
  else if (unstackMove)
  {
      placedType = var->unstackedPieceType[type_of(moved_piece(m))];
      if (placedType < PIECE_TYPE_NB && var->moveMorphPieceType[placedType] != NO_PIECE_TYPE)
          placedType = var->moveMorphPieceType[placedType];
  }

  // Keep ordinary chess-like moves on the compact occupancy path.  The
  // metadata maintained here is still complete for callers that inspect the
  // simulated mover or color occupancy; variants with additional piece
  // classification state use the full path below.
  const bool simpleSimulation = var->simpleSimulationBase
                             && gravity() == NO_GRAVITY
                             && !pieceMap.runtime_rider_augment_types()
                             && !pieceMap.simple_hopper_capture_types()
                             && !blast_on_capture(m)
                             && !extraCapture
                             && !info.rifle
                             && !info.clone
                             && !stackMove
                             && !unstackMove
                             && !is_pull_move(m)
                             && !is_swap_move(m)
                             && !is_self_destruct(m)
                             && !info.paired;

#ifndef NDEBUG
  const bool referenceSimpleSimulation = gravity() == NO_GRAVITY
                                      && !var->trapRegion
                                      && var->pieceToCharTable == "-"
                                      && var->pieceTypes == CHESS_PIECES
                                      && !pieceMap.runtime_rider_augment_types()
                                      && !pieceMap.simple_hopper_capture_types()
                                      && !var->blastPassiveTypes
                                      && !var->blastPromotion
                                      && !var->surroundCaptureOpposite
                                      && !var->surroundCaptureIntervene
                                      && !var->surroundCaptureEdge
                                      && !var->removeConnectN
                                      && !var->petrifyOnCaptureTypes
                                      && !var->crushTurns
                                      && !(var->surroundClaimPiece != NO_PIECE_TYPE && var->surroundClaimRegion)
                                      && var->libertyCapture == LibertyAction::NONE
                                      && var->libertySelfCapture == LibertyAction::NONE
                                      && !potions_enabled()
                                      && !gating()
                                      && !commit_gates()
                                      && !walling_rule()
                                      && !var->hasPushing
                                      && !has_adjacent_swapping()
                                      && !blast_on_capture(m)
                                      && !blast_on_move()
                                      && !blast_on_self_destruct()
                                      && !extraCapture
                                      && !info.rifle
                                      && !info.clone
                                      && !stackMove
                                      && !unstackMove
                                      && !is_pull_move(m)
                                      && !is_swap_move(m)
                                      && !is_self_destruct(m)
                                      && !info.paired
                                      && !capture_morph()
                                      && !var->hasMoveMorph
                                      && !var->deathOnCaptureTypes
                                      && !var->changingColorPieceTypes
                                      && !var->freezePieceTypes
                                      && !var->freezeImmunePieceTypes
                                      && !flip_enclosed_pieces()
                                      && !blast_immune_types();
  assert(simpleSimulation == referenceSimpleSimulation);
#endif

  if (simpleSimulation)
  {
      auto remove_color_square = [&](Square sq) {
          if (is_ok(sq))
          {
              Bitboard bb = square_bb(sq);
              info.colorOccupancy[WHITE] &= ~bb;
              info.colorOccupancy[BLACK] &= ~bb;
              if (piece_on(sq) != NO_PIECE && type_of(piece_on(sq)) == PAWN)
                  info.pawnOccupancy &= ~bb;
          }
      };
      auto add_color_piece = [&](Color c, PieceType pt, Square sq) {
          if (is_ok(sq) && pt != NO_PIECE_TYPE)
          {
              Bitboard bb = square_bb(sq);
              info.colorOccupancy[c] |= bb;
              if (pt == PAWN)
                  info.pawnOccupancy |= bb;
          }
      };

      if (info.castling)
      {
          Square kto, rto;
          castling_destinations(sideToMove, info.from, info.to, kto, rto);
          Piece rook = piece_on(info.to);
          info.relocatedOccupancy = (pieces() ^ square_bb(info.from) ^ square_bb(info.to))
                                 | square_bb(kto) | square_bb(rto);
          info.effectiveTo = kto;
          info.castlingKingPiece = make_piece(sideToMove, type_of(moved_piece(m)));
          info.castlingRookPiece = make_piece(sideToMove, rook == NO_PIECE ? ROOK : type_of(rook));
          remove_color_square(info.from);
          remove_color_square(info.to);
          add_color_piece(sideToMove, type_of(moved_piece(m)), kto);
          add_color_piece(sideToMove, rook == NO_PIECE ? ROOK : type_of(rook), rto);
          info.placedPiece = make_piece(sideToMove, type_of(moved_piece(m)));
      }
      else
      {
          info.relocatedOccupancy = pieces();
          if (!dropMove && is_ok(info.from))
          {
              info.relocatedOccupancy &= ~square_bb(info.from);
              remove_color_square(info.from);
          }
          if (is_ok(info.captureSquare))
          {
              info.relocatedOccupancy &= ~square_bb(info.captureSquare);
              remove_color_square(info.captureSquare);
          }
          if (is_ok(info.to))
          {
              info.relocatedOccupancy |= square_bb(info.to);
              Color dropColor = dropMove ? drop_hand_color(sideToMove, in_hand_piece_type(m)) : sideToMove;
              add_color_piece(dropColor, placedType, info.to);
              info.placedPiece = make_piece(dropColor, placedType);
          }
      }
      info.effectOccupancy = info.placementOccupancy = info.relocatedOccupancy;
      info.occupiedAfterEffects = info.relocatedOccupancy;
      return info;
  }

  if (info.castling)
  {
      Square kto, rto;
      castling_destinations(sideToMove, info.from, info.to, kto, rto);
      info.relocatedOccupancy = (pieces() ^ square_bb(info.from) ^ square_bb(info.to))
                             | square_bb(kto) | square_bb(rto);
      info.effectiveTo = kto;
  }
  else if (info.rifle)
  {
      info.relocatedOccupancy = pieces();
      if (is_ok(info.captureSquare) && (!is_jump_capture(m) || primaryPieceCapture))
          info.relocatedOccupancy ^= square_bb(info.captureSquare);
  }
  else if (is_self_destruct(m))
      info.relocatedOccupancy = pieces() & ~square_bb(info.from);
  else if (stackMove)
      info.relocatedOccupancy = pieces() & ~square_bb(info.from);
  else if (unstackMove)
      info.relocatedOccupancy = pieces() | square_bb(info.to);
  else if (pureWallMove)
      info.relocatedOccupancy = pieces();
  else if (is_two_leg(m))
  {
      info.relocatedOccupancy = pieces();
      if (is_ok(info.from))
          info.relocatedOccupancy &= ~square_bb(info.from);
      if (is_ok(info.captureSquare))
          info.relocatedOccupancy &= ~square_bb(info.captureSquare);
      if (extraCapture)
          info.relocatedOccupancy &= ~extraCapture;
      if (is_ok(info.to))
          info.relocatedOccupancy |= square_bb(info.to);
  }
  else
  {
      info.relocatedOccupancy = pieces();
      if (!dropMove && !info.clone && is_ok(info.from))
          info.relocatedOccupancy ^= square_bb(info.from);
      if (is_ok(info.captureSquare) && (!is_jump_capture(m) || primaryPieceCapture))
          info.relocatedOccupancy ^= square_bb(info.captureSquare);
      if (is_ok(info.to))
          info.relocatedOccupancy |= square_bb(info.to);
  }
  info.effectOccupancy = info.relocatedOccupancy;
  if (info.paired && is_ok(info.secondarySquare))
      info.effectOccupancy |= square_bb(info.secondarySquare);

  const Color us = sideToMove;
  const Color them = ~us;
  const Color dropColor = dropMove ? drop_hand_color(us, in_hand_piece_type(m)) : us;
  auto add_color_piece = [&](Color color, PieceType pt, Square sq) {
      if (!is_ok(sq) || pt == NO_PIECE_TYPE)
          return;
      Bitboard bb = square_bb(sq);
      info.colorOccupancy[color] |= bb;
      if (!info.typeOccupancy.empty())
          info.type_pieces(color, ALL_PIECES) |= bb;
      if (pt < PIECE_TYPE_NB)
          if (!info.typeOccupancy.empty())
              info.type_pieces(color, pt) |= bb;
      if (var->freezePieceTypes & piece_set(pt))
          info.freezerOccupancy[color] |= bb;
      if (var->freezeImmunePieceTypes & piece_set(pt))
          info.freezeImmuneOccupancy[color] |= bb;
      if (blast_immune_types() & piece_set(pt))
          info.blastImmuneOccupancy |= bb;
      if (pt == PAWN)
          info.pawnOccupancy |= bb;
  };
  auto remove_color_square = [&](Square sq) {
      if (is_ok(sq))
      {
          info.colorOccupancy[WHITE] &= ~square_bb(sq);
          info.colorOccupancy[BLACK] &= ~square_bb(sq);
          if (!info.typeOccupancy.empty())
          {
              info.type_pieces(WHITE, ALL_PIECES) &= ~square_bb(sq);
              info.type_pieces(BLACK, ALL_PIECES) &= ~square_bb(sq);
              for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
              {
                  info.type_pieces(WHITE, pt) &= ~square_bb(sq);
                  info.type_pieces(BLACK, pt) &= ~square_bb(sq);
              }
          }
          info.freezerOccupancy[WHITE] &= ~square_bb(sq);
          info.freezerOccupancy[BLACK] &= ~square_bb(sq);
          info.freezeImmuneOccupancy[WHITE] &= ~square_bb(sq);
          info.freezeImmuneOccupancy[BLACK] &= ~square_bb(sq);
          info.blastImmuneOccupancy &= ~square_bb(sq);
          info.pawnOccupancy &= ~square_bb(sq);
      }
  };
  auto remove_color_squares = [&](Bitboard squares) {
      while (squares)
          remove_color_square(pop_lsb(squares));
  };
  if (info.castling)
  {
      Square kto, rto;
      castling_destinations(us, info.from, info.to, kto, rto);
      Piece rook = piece_on(info.to);
      info.castlingKingPiece = make_piece(us, type_of(moved_piece(m)));
      info.castlingRookPiece = make_piece(us, rook == NO_PIECE ? ROOK : type_of(rook));
      remove_color_square(info.from);
      remove_color_square(info.to);
      add_color_piece(us, type_of(moved_piece(m)), kto);
      add_color_piece(us, rook == NO_PIECE ? ROOK : type_of(rook), rto);
  }
  else if (stackMove)
  {
      remove_color_square(info.from);
      remove_color_square(info.to);
      add_color_piece(us, placedType, info.to);
      info.placedPiece = make_piece(us, placedType);
  }
  else if (unstackMove)
  {
      remove_color_square(info.from);
      info.sourcePiece = make_piece(us, var->unstackedPieceType[type_of(moved_piece(m))]);
      add_color_piece(us, type_of(info.sourcePiece), info.from);
      add_color_piece(us, placedType, info.to);
      info.placedPiece = make_piece(us, placedType);
  }
  else if (info.rifle)
  {
      remove_color_square(info.captureSquare);
      remove_color_square(info.from);
      add_color_piece(us, placedType, info.from);
      info.placedPiece = make_piece(us, placedType);
  }
  else if (is_self_destruct(m))
  {
      remove_color_square(info.from);
  }
  else if (is_two_leg(m))
  {
      remove_color_square(info.from);
      if (is_ok(info.captureSquare))
          remove_color_square(info.captureSquare);
      remove_color_squares(extraCapture);
      add_color_piece(us, placedType, info.to);
      info.placedPiece = make_piece(us, placedType);
  }
  else if (!pureWallMove)
  {
      if (!dropMove && !info.clone && is_ok(info.from))
          remove_color_square(info.from);
      if (is_ok(info.captureSquare) && (!is_jump_capture(m) || primaryPieceCapture))
          remove_color_square(info.captureSquare);
      if (type_of(m) == EN_PASSANT && potions_enabled() && (pieces(~us) & square_bb(info.to)))
          remove_color_square(info.to);
      if (is_ok(info.to))
      {
          add_color_piece(dropColor, placedType, info.to);
          info.placedPiece = make_piece(dropColor, placedType);
      }
  }
  if (info.paired && is_ok(info.secondarySquare))
  {
      add_color_piece(dropColor, dropped_piece_type(m), info.secondarySquare);
      info.secondaryPiece = make_piece(dropColor, dropped_piece_type(m));
  }

  Bitboard latePlacements = 0;

  // Ordinary gating pieces participate in move effects. Walls are installed
  // afterward, while spell-potion targets never occupy the board.
  if (is_gating(m) && !laser_game() && is_ok(gating_square(m)))
  {
      info.gatingSquare = gating_square(m);
      const bool ordinaryGate = gating_type(m) != NO_PIECE_TYPE
                             && gating_move_blocks_occupancy(m) && !info.rifle;
      if (ordinaryGate)
      {
          Bitboard gates = square_bb(info.gatingSquare);
          if (info.paired && is_ok(info.secondarySquare))
              gates |= square_bb(info.secondarySquare);
          info.effectOccupancy |= gates;
          info.addedPlacements |= gates;
          add_color_piece(us, gating_type(m), info.gatingSquare);
          info.gatingPiece = make_piece(us, gating_type(m));
          if (info.paired && is_ok(info.secondarySquare))
          {
              add_color_piece(us, gating_type(m), info.secondarySquare);
              info.secondaryPiece = make_piece(us, gating_type(m));
          }
      }

      if (wallPlacement)
      {
          latePlacements |= square_bb(info.gatingSquare);
          info.addedPlacements |= latePlacements;
      }
      if (walling_rule() == DUCK && wallPlacement)
          info.removedWalls = st->wallSquares;
  }

  // Musketeer committed gates are installed on the source square after the
  // move relocates its piece, before any blast, structural, or trap effects.
  // Castling can release both the king-source and rook-source commitments.
  if (commit_gates() && !info.rifle)
  {
      auto add_committed_gate = [&](File file) {
          if (!has_committed_piece(us, file))
              return;
          PieceType gateType = committed_piece_type(us, file);
          Square gateSq = make_square(file, us == WHITE ? RANK_1 : max_rank());
          Bitboard gate = square_bb(gateSq);
          info.effectOccupancy |= gate;
          info.addedPlacements |= gate;
          add_color_piece(us, gateType, gateSq);
      };

      Rank homeRank = us == WHITE ? RANK_1 : max_rank();
      if (is_ok(info.from) && rank_of(info.from) == homeRank)
          add_committed_gate(file_of(info.from));
      if (info.castling && is_ok(info.to) && rank_of(info.to) == homeRank)
          add_committed_gate(file_of(info.to));
  }

  auto piece_after_move = [&](Square sq) {
      if (!is_ok(sq))
          return NO_PIECE;

      if (!info.typeOccupancy.empty())
          return info.piece_on(sq);

      if (info.castling)
      {
          Square kto, rto;
          castling_destinations(us, info.from, info.to, kto, rto);
          if (sq == kto)
              return make_piece(us, type_of(moved_piece(m)));
          if (sq == rto)
          {
              Piece rook = piece_on(info.to);
              return make_piece(us, rook == NO_PIECE ? ROOK : type_of(rook));
          }
          if (sq == info.from || sq == info.to)
              return NO_PIECE;
      }

      if (stackMove)
      {
          if (sq == info.from)
              return NO_PIECE;
          if (sq == info.to)
              return make_piece(us, placedType);
      }
      else if (unstackMove)
      {
          if (sq == info.from)
              return make_piece(us, var->unstackedPieceType[type_of(moved_piece(m))]);
          if (sq == info.to)
              return make_piece(us, placedType);
      }

      const bool ordinaryGate = is_gating(m) && !laser_game()
                             && gating_type(m) != NO_PIECE_TYPE
                             && gating_move_blocks_occupancy(m) && !info.rifle;
      if (ordinaryGate && (sq == info.gatingSquare
                           || (info.paired && sq == info.secondarySquare)))
          return make_piece(us, gating_type(m));

      if (info.rifle)
      {
          if (sq == info.from)
              return make_piece(us, placedType);
          if (is_ok(info.captureSquare) && sq == info.captureSquare)
              return NO_PIECE;
      }
      else
      {
          if (!dropMove && !info.clone && is_ok(info.from) && sq == info.from)
              return NO_PIECE;
          if (is_ok(info.captureSquare) && sq == info.captureSquare && sq != info.to)
              return NO_PIECE;
          if (!pureWallMove && !is_self_destruct(m) && sq == info.to)
              return make_piece(dropColor, placedType);
          if (info.paired && sq == info.secondarySquare)
              return make_piece(dropColor, dropped_piece_type(m));
      }

      return piece_on(sq);
  };

  info.placementOccupancy = (info.effectOccupancy & ~info.removedWalls) | latePlacements;
  if (!withEffects)
  {
      info.occupiedAfterEffects = info.placementOccupancy & ~extraCapture;
      return info;
  }

  info.removedByEffects = 0;
  info.structuralRemoval = 0;
  Bitboard trapRemoval = 0;
  const Piece mover = moved_piece(m);
  const PieceType movePt = mover == NO_PIECE ? NO_PIECE_TYPE : type_of(mover);
  const Square shotSq = isCapture ? info.captureSquare : info.to;
  const Square captureBlastCenter = blast_on_capture_mover_center() ? info.effectiveTo : shotSq;
  Bitboard blastMask = 0;
  Bitboard connectMask = 0;

  if (((isCapture || info.rifle) && blast_on_capture(m))
      || (blast_on_move() && !isCapture && !is_self_destruct(m))
      || (blast_on_self_destruct() && is_self_destruct(m)))
  {
      Square blastCenter = (isCapture || info.rifle) ? captureBlastCenter : info.effectiveTo;
      Bitboard blastRelevant = (info.colorOccupancy[WHITE] | info.colorOccupancy[BLACK])
                             & ~info.blastImmuneOccupancy;
      blastMask = blast_pattern(blastCenter) & blastRelevant;
      info.removedByEffects |= blastMask & ~info.pawnOccupancy;
      if (blast_center())
      {
          Bitboard center = square_bb(blastCenter) & blastRelevant;
          blastMask |= center;
          info.removedByEffects |= center;
      }
      if (blast_on_capture(m) && (blast_immune_types() & placedType))
      {
          blastMask &= ~square_bb(info.effectiveTo);
          info.removedByEffects &= ~square_bb(info.effectiveTo);
      }
      else if (blast_on_capture(moved_piece(m), captured_piece(m)) && blast_center()
               && !blast_has_noncenter())
          info.removedByEffects |= square_bb(info.effectiveTo);
  }

  if ((isCapture || info.rifle) && (var->petrifyOnCaptureTypes & movePt))
      info.removedByEffects |= square_bb(info.effectiveTo);

  // Passive burners destroyed by the active effect do not burn. Conversely,
  // surround/connect removals happen after passive burning in do_move().
  if (var->blastPassiveTypes)
  {
      Bitboard occupiedForPassive = info.effectOccupancy & ~info.removedByEffects;
      std::array<Bitboard, COLOR_NB> passiveBurners = {};
      if (!info.typeOccupancy.empty())
      {
          for (PieceSet ps = var->blastPassiveTypes; ps; )
          {
              PieceType pt = pop_lsb(ps);
              passiveBurners[WHITE] |= info.type_pieces(WHITE, pt);
              passiveBurners[BLACK] |= info.type_pieces(BLACK, pt);
          }
      }
      else
      {
          passiveBurners = passive_blast_burners(occupiedForPassive);
          if (is_ok(info.captureSquare))
          {
              passiveBurners[WHITE] &= ~square_bb(info.captureSquare);
              passiveBurners[BLACK] &= ~square_bb(info.captureSquare);
          }
          if (!dropMove && !info.clone)
              passiveBurners[us] &= ~square_bb(info.from);
      }

      passiveBurners[WHITE] &= occupiedForPassive;
      passiveBurners[BLACK] &= occupiedForPassive;
      Bitboard passiveRemoval = 0;
      for (Color c : {WHITE, BLACK})
      {
          Bitboard burners = passiveBurners[c];
          while (burners)
          {
              Square sq = pop_lsb(burners);
              passiveRemoval |= blast_pattern(sq) & occupiedForPassive
                              & info.colorOccupancy[~c] & ~info.blastImmuneOccupancy;
          }
      }
      info.removedByEffects |= passiveRemoval;
  }

  if (surround_capture_opposite() || surround_capture_intervene() || surround_capture_edge())
  {
      Bitboard usPostMove = info.colorOccupancy[us];
      Bitboard themPostMove = info.colorOccupancy[~us] & ~square_bb(shotSq);
      Bitboard surroundMask = compute_surround_capture_mask(info.effectiveTo, usPostMove,
                                                              themPostMove,
                                                              info.effectOccupancy);
      info.removedByEffects |= surroundMask;
      info.structuralRemoval |= surroundMask;
  }

  if (dropMove && (var->libertyCapture == LibertyAction::REMOVE
                   || var->libertySelfCapture == LibertyAction::REMOVE))
  {
      Bitboard libertyCaptureRemoval = 0;
      Bitboard occupied = info.effectOccupancy;
      auto liberty_capture_mask = [&](Square placed) {
          Bitboard mask = 0;
          Bitboard candidates = attacks_bb<WAZIR>(placed, occupied) & board_bb()
                              & info.colorOccupancy[~us];
          while (candidates)
          {
              Square root = lsb(candidates);
              bool hasLiberty;
              Bitboard group = compute_liberty_group(root, info.colorOccupancy[~us],
                                                     occupied, hasLiberty);
              candidates &= ~group;
              if (!hasLiberty)
                  mask |= group;
          }
          return mask;
      };

      if (var->libertyCapture == LibertyAction::REMOVE)
      {
          libertyCaptureRemoval = liberty_capture_mask(info.effectiveTo);
          info.removedByEffects |= libertyCaptureRemoval;
      }

      if (var->libertySelfCapture == LibertyAction::REMOVE)
      {
          Bitboard selfOccupied = occupied & ~libertyCaptureRemoval;
          bool hasLiberty;
          Bitboard group = compute_liberty_group(info.effectiveTo, info.colorOccupancy[us],
                                                 selfOccupied, hasLiberty);
          if (!hasLiberty)
              info.removedByEffects |= group;
      }
  }

  // locust_all bycatch is applied after passive and surround effects in do_move,
  // but before connect-removal and final occupancy are resolved.
  info.removedByEffects |= extraCapture;

  if (remove_connect_n() > 0)
  {
      std::vector<Bitboard> baseLines;
      if (remove_connect_n_by_type())
      {
          baseLines.resize(PIECE_TYPE_NB, 0);
          for (PieceSet ps = variant()->pieceTypes; ps; )
          {
              PieceType pt = pop_lsb(ps);
              if (!info.typeOccupancy.empty())
                  baseLines[pt] = info.type_pieces(WHITE, pt) | info.type_pieces(BLACK, pt);
              else
              {
                  Bitboard line = pieces(pt);
                  if (!dropMove && !info.clone)
                      line &= ~square_bb(info.from);
                  if (movePt == pt)
                      line |= square_bb(info.effectiveTo);
                  if (isCapture && captured_piece(m) != NO_PIECE && type_of(captured_piece(m)) == pt)
                      line &= ~square_bb(shotSq);
                  baseLines[pt] = line;
              }
          }
      }
      else
      {
          baseLines.resize(COLOR_NB, 0);
          if (!info.typeOccupancy.empty())
          {
              baseLines[WHITE] = info.colorOccupancy[WHITE];
              baseLines[BLACK] = info.colorOccupancy[BLACK];
          }
          else
          {
              Bitboard whiteLine = pieces(WHITE), blackLine = pieces(BLACK);
              if (!dropMove && !info.clone)
              {
                  if (us == WHITE) whiteLine &= ~square_bb(info.from);
                  else             blackLine &= ~square_bb(info.from);
              }
              if (us == WHITE) whiteLine |= square_bb(info.effectiveTo);
              else             blackLine |= square_bb(info.effectiveTo);
              if (isCapture)
              {
                  if (us == WHITE) blackLine &= ~square_bb(shotSq);
                  else             whiteLine &= ~square_bb(shotSq);
              }
              baseLines[WHITE] = whiteLine;
              baseLines[BLACK] = blackLine;
          }
      }

      Bitboard removalMask = compute_remove_connect_n_mask(baseLines, info.removedByEffects,
                                                           blastMask, connectMask, &info);
      info.removedByEffects |= removalMask;
      info.structuralRemoval |= removalMask;
      info.blastPromotionExcluded = connectMask;
  }

  if (blast_promotion())
  {
      Bitboard candidates = blastMask & info.removedByEffects & ~info.blastPromotionExcluded;
      while (candidates)
      {
          Square sq = pop_lsb(candidates);
          Piece victim = piece_after_move(sq);
          if (victim == NO_PIECE)
              continue;
          PieceType promoted = promoted_piece_type(type_of(victim));
          if (promoted == NO_PIECE_TYPE)
              continue;

          Bitboard bit = square_bb(sq);
          Color color = color_of(victim);
          info.blastPromotionOccupancy |= bit;
          info.type_pieces(color, type_of(victim)) &= ~bit;
          info.type_pieces(color, promoted) |= bit;
          info.freezerOccupancy[color] &= ~bit;
          info.freezeImmuneOccupancy[color] &= ~bit;
          info.blastImmuneOccupancy &= ~bit;
          if (var->freezePieceTypes & piece_set(promoted))
              info.freezerOccupancy[color] |= bit;
          if (var->freezeImmunePieceTypes & piece_set(promoted))
              info.freezeImmuneOccupancy[color] |= bit;
          if (blast_immune_types() & piece_set(promoted))
              info.blastImmuneOccupancy |= bit;
      }
  }

  Bitboard occupiedAfterStructural = info.effectOccupancy & ~info.structuralRemoval;
  info.removedByEffects &= ~info.blastPromotionOccupancy;

  const Square moverSq = info.rifle ? info.from : info.to;
  const PieceType movedType = moved_piece(m) == NO_PIECE ? NO_PIECE_TYPE : type_of(moved_piece(m));
  const bool capturedDeadSquare = !dropMove && info.from != info.to
                               && (st->deadSquares & square_bb(info.to));
  const bool diesOnCapture = primaryPieceCapture
                          && !capturedDeadSquare
                          && !stackMove
                          && !dropMove
                          && movedType != NO_PIECE_TYPE
                          && (death_on_capture_types() & piece_set(movedType));
  if (diesOnCapture)
  {
      info.removedByEffects |= square_bb(moverSq);
      info.addedDeadSquares |= square_bb(moverSq);
  }

  info.occupiedAfterEffects = (occupiedAfterStructural & ~info.removedByEffects & ~info.removedWalls)
                            | latePlacements
                            | (info.blastPromotionOccupancy & ~info.removedByEffects)
                            | info.addedDeadSquares;
  const Bitboard pieceOccupancyBeforeTrap = info.occupiedAfterEffects & ~info.addedDeadSquares;

  PieceType finalMoverType = info.placedPiece == NO_PIECE ? NO_PIECE_TYPE : type_of(info.placedPiece);
  if (!info.typeOccupancy.empty() && (pieceOccupancyBeforeTrap & square_bb(moverSq)))
      for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
          if (info.type_pieces(us, pt) & square_bb(moverSq))
          {
              finalMoverType = pt;
              break;
          }

  const bool captureHappened = (primaryPieceCapture && !stackMove)
                            || bool((info.removedByEffects & ~trapRemoval)
                                  & (blast_pattern(moverSq) | square_bb(moverSq)));
  const bool colorChange = var->changingColorTrigger == ColorChangeTrigger::ALWAYS
                        || (var->changingColorTrigger == ColorChangeTrigger::ON_CAPTURE && captureHappened)
                        || (var->changingColorTrigger == ColorChangeTrigger::ON_NON_CAPTURE && !captureHappened);
  if (finalMoverType != NO_PIECE_TYPE
      && (pieceOccupancyBeforeTrap & square_bb(moverSq))
      && colorChange
      && !is_pass(m)
      && (!dropMove || captureHappened)
      && (var->changingColorPieceTypes & piece_set(finalMoverType)))
  {
      remove_color_square(moverSq);
      add_color_piece(them, finalMoverType, moverSq);
      info.placedPiece = make_piece(them, finalMoverType);
  }

  // Trap protection is evaluated after all other move effects, including a
  // capturer that dies on capture and a mover that changes color.
  if (var->trapRegion)
  {
      std::array<Bitboard, COLOR_NB> colorAfterEffects = info.colorOccupancy;
      colorAfterEffects[WHITE] &= pieceOccupancyBeforeTrap;
      colorAfterEffects[BLACK] &= pieceOccupancyBeforeTrap;
      colorAfterEffects[WHITE] |= info.blastPromotionOccupancy & info.colorOccupancy[WHITE];
      colorAfterEffects[BLACK] |= info.blastPromotionOccupancy & info.colorOccupancy[BLACK];
      Bitboard trapOccupied = pieceOccupancyBeforeTrap | info.blastPromotionOccupancy;
      trapRemoval = compute_trap_removal_mask(*this, var, colorAfterEffects,
                                              trapOccupied);
      info.removedByEffects |= trapRemoval;
      info.occupiedAfterEffects &= ~trapRemoval;
  }

  const Bitboard pieceOccupancyAfterEffects = info.occupiedAfterEffects & ~info.addedDeadSquares;
  info.colorOccupancy[WHITE] &= pieceOccupancyAfterEffects;
  info.colorOccupancy[BLACK] &= pieceOccupancyAfterEffects;
  if (!info.typeOccupancy.empty())
  {
      info.type_pieces(WHITE, ALL_PIECES) &= pieceOccupancyAfterEffects;
      info.type_pieces(BLACK, ALL_PIECES) &= pieceOccupancyAfterEffects;
      for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
      {
          info.type_pieces(WHITE, pt) &= pieceOccupancyAfterEffects;
          info.type_pieces(BLACK, pt) &= pieceOccupancyAfterEffects;
      }
  }
  info.freezerOccupancy[WHITE] &= pieceOccupancyAfterEffects;
  info.freezerOccupancy[BLACK] &= pieceOccupancyAfterEffects;
  info.freezeImmuneOccupancy[WHITE] &= pieceOccupancyAfterEffects;
  info.freezeImmuneOccupancy[BLACK] &= pieceOccupancyAfterEffects;
  info.pawnOccupancy &= pieceOccupancyAfterEffects;
  info.blastImmuneOccupancy &= pieceOccupancyAfterEffects;

  // Surround claims are committed after all removal effects.  Keep them in
  // the projected board, including their piece identities, so simulation and
  // do_move() agree when a claim fills a square cleared by a trap.
  if (var->surroundClaimPiece != NO_PIECE_TYPE && var->surroundClaimRegion)
  {
      Bitboard occupied = info.occupiedAfterEffects;
      Bitboard claimable = var->surroundClaimRegion & ~occupied;
      while (claimable)
      {
          Square sq = pop_lsb(claimable);
          if (file_of(sq) == FILE_A || file_of(sq) == max_file()
              || rank_of(sq) == RANK_1 || rank_of(sq) == max_rank())
              continue;

          Square north = sq + NORTH;
          Square south = sq + SOUTH;
          Square east = sq + EAST;
          Square west = sq + WEST;
          if (!(occupied & north) || !(occupied & south)
              || !(occupied & east) || !(occupied & west))
              continue;

          Bitboard bit = square_bb(sq);
          info.claimedSquares |= bit;
          info.effectOccupancy |= bit;
          info.occupiedAfterEffects |= bit;
          info.colorOccupancy[sideToMove] |= bit;
          info.type_pieces(sideToMove, ALL_PIECES) |= bit;
          info.type_pieces(sideToMove, var->surroundClaimPiece) |= bit;
          if (var->freezePieceTypes & piece_set(var->surroundClaimPiece))
              info.freezerOccupancy[sideToMove] |= bit;
          if (var->freezeImmunePieceTypes & piece_set(var->surroundClaimPiece))
              info.freezeImmuneOccupancy[sideToMove] |= bit;
          if (var->surroundClaimPiece == PAWN)
              info.pawnOccupancy |= bit;
          if (blast_immune_types() & piece_set(var->surroundClaimPiece))
              info.blastImmuneOccupancy |= bit;
          occupied |= bit;
          claimable &= ~bit;
      }

      // A claim replaces an effect-removed piece on the same square.  It is
      // therefore not a removed square in the final projected position.
      info.removedByEffects &= ~info.claimedSquares;
  }
  return info;
}

/// Position::legal() tests whether a pseudo-legal move is legal

bool Position::lion_capture_legal(Move m, const detail::TwoLegPath& twoLegInfo,
                                  bool isCapture) const {
  if (!var->lionCapturingRule || is_drop_move(m) || is_pass(m) || !isCapture)
      return true;

  Color them = ~sideToMove;
  Square from = from_sq(m);
  Piece mover = piece_on(from);
  const bool movingIsLion = mover != NO_PIECE
                         && (var->lionMoveTypes & piece_set(type_of(mover)));
  // All capture squares of this move, for victim scan and post-move occupancy.
  // For ordinary moves this is the single victim square; for two-leg moves
  // both legs.
  const Bitboard allCaptures = is_two_leg(m) ? twoLegInfo.captures : capture_squares(m);
  Bitboard lionCaptures = 0;
  Bitboard captures = allCaptures;
  while (captures)
  {
      Square victimSq = pop_lsb(captures);
      Piece victim = piece_on(victimSq);
      if (victim != NO_PIECE && color_of(victim) == them
          && (var->lionMoveTypes & piece_set(type_of(victim))))
          lionCaptures |= square_bb(victimSq);
  }

  if (!lionCaptures)
      return true;

  const Square to = to_sq(m);

  if (movingIsLion)
  {
      Bitboard targets = lionCaptures;
      while (targets)
      {
          Square victimSq = pop_lsb(targets);
          int distance = std::max(std::abs(int(file_of(from)) - int(file_of(victimSq))),
                                  std::abs(int(rank_of(from)) - int(rank_of(victimSq))));
          if (distance <= 1)
              continue;

          bool significantOtherCapture = is_two_leg(m)
                                      && victimSq == twoLegInfo.to
                                      && twoLegInfo.captures_via()
                                      && !(var->lionInsignificantPieces
                                           & piece_set(type_of(piece_on(twoLegInfo.via))));
          // Protection holds if the victim is defended either before the
          // capture (victim removed) or after it (mover vacated, victims
          // removed, mover placed). The after-state matters when the moving
          // Lion was shielding the destination square: e.g. White Lion b3,
          // Black rook a3, Black Lion d3 -- b3c3d3 vacates b3 and uncovers
          // the rook's x-ray on d3, so the capture is illegal.
          Bitboard before = pieces() & ~square_bb(victimSq);
          Bitboard after = pieces() & ~square_bb(from) & ~allCaptures;
          if (is_ok(to))
              after |= square_bb(to);
          const bool protectedBefore = bool(attackers_to(victimSq, before, them));
          const bool protectedAfter = bool(attackers_to(victimSq, after, them));
          if ((protectedBefore || protectedAfter) && !significantOtherCapture)
              return false;
      }
  }

  // Immediate Lion-trading restriction, read from current state (set by
  // do_move() and hashed into the key): after a non-Lion captures an enemy
  // Lion, a non-Lion retaliation on a Lion is illegal (First Lion).
  // A Lion victim on a stored trade square is the promoted piece now
  // occupying it (e.g. a Kirin that captured a Lion and promoted to a Lion
  // there): JCSA treats that Lion as establishing First Lion when it has
  // protection, so the protection test applies to it in every mode, while
  // retaliation on a different Lion square is always illegal in the strict
  // reading and protection-tested otherwise.
  if (!movingIsLion && bool(st->lionTradeSquares) && bool(lionCaptures))
  {
      Bitboard newTargets = lionCaptures & ~st->lionTradeSquares;
      Bitboard sameTargets = lionCaptures & st->lionTradeSquares;
      // Strict reading: retaliation on a different Lion is always illegal.
      if (bool(newTargets) && !var->lionCounterstrikeIfUnprotected)
          return false;
      // Remaining victims need the protection test: different-square Lions
      // in the counterstrike mode, and same-square promoted Lions (e.g. a
      // Kirin that captured a Lion and promoted to a Lion there) in every
      // mode. Protected = a defender of the target's owner, either before
      // the capture (victim removed) or after it (mover vacated, victims
      // removed, mover placed): the before-state matters when the moving
      // piece was shielding the target, the after-state when vacating
      // reveals an x-ray.
      Bitboard tested = var->lionCounterstrikeIfUnprotected ? (newTargets | sameTargets)
                                                            : sameTargets;
      while (tested)
      {
          Square targetSq = pop_lsb(tested);
          Bitboard before = pieces() & ~square_bb(targetSq);
          Bitboard after = pieces() & ~square_bb(from) & ~allCaptures;
          if (is_ok(to))
              after |= square_bb(to);
          if (attackers_to(targetSq, before, them)
              || attackers_to(targetSq, after, them))
              return false;
      }
  }

  return true;
}

bool Position::legal(Move m) const {
  if (!legal_without_mate_only_probe(m))
      return false;

  if (!mate_only_checks() || allow_checks() || !gives_check(m))
      return true;

  StateInfo nextState;
  SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
  ScopedProbeMove probe(*this, m, nextState);
  static thread_local std::vector<Key> mateTestHistory;
  const Key probeKey = st->key;
  if (std::find(mateTestHistory.begin(), mateTestHistory.end(), probeKey)
      != mateTestHistory.end())
      return false;

  mateTestHistory.push_back(probeKey);
  const bool isMate = bool(evasion_checkers()) && !has_legal_move_ignoring_immediate_end();
  mateTestHistory.pop_back();
  return isMate;
}

bool Position::legal_without_mate_only_probe(Move m) const {
  SimulatedMoveGuard guard(*this, m);

  assert(is_ok(m));
  assert(!is_drop_move(m) || piece_drops());

  Color us = sideToMove;
  Color them = ~us;
  bool dropMove = is_drop_move(m);
  bool stackMove = is_stack_move(m);
  bool unstackMove = is_unstack_move(m);
  bool swapMove = is_swap_move(m);
  bool insertMove = is_insert_move(m);
  bool passMove = is_pass(m);
  Square from = from_sq(m);
  Square to = to_sq(m);
  Square pullFrom = pull_square(m);
  detail::TwoLegPath twoLegInfo;
  if (is_two_leg(m))
  {
      twoLegInfo = resolve_two_leg_move(m);
      if (!twoLegInfo.valid)
          return false;
  }
  const bool isCapture = is_two_leg(m) ? bool(twoLegInfo.captures) : capture(m);
  const Square captureSq = isCapture
                         ? (is_two_leg(m) ? twoLegInfo.primary_capture(from) : capture_square(m))
                         : SQ_NONE;

  if (!lion_capture_legal(m, twoLegInfo, isCapture))
      return false;

  if (in_opening_self_removal_phase())
      return is_opening_self_removal_move(m);

  if (passMove && !pass(us))
      return false;
  const bool scheduledAutoPass = passMove && has_auto_move() && auto_move_turn(us);

  if (has_auto_move() && auto_move_turn(us))
  {
      // The owner's every (autoMoveN+1)th turn is the forced automatic step
      // instead of a normal move, or a pass when the step cannot be resolved.
      // Anything else is rejected here; the selected move still runs through
      // ordinary legality validation below.
      Move forced = forced_auto_move();
      if (forced != MOVE_NONE)
      {
          if (m != forced && !(passMove && pass(us)))
              return false;
      }
      else if (!passMove)
          return false;
  }
  else if (has_auto_move() && !passMove && !dropMove)
  {
      // Auto-movers are autonomous: they only ever move via the automatic step.
      const Piece p = piece_on(from);
      if (p != NO_PIECE && (var->autoMoveTypes & piece_set(type_of(p))))
          return false;
  }

  if (is_two_leg(m))
  {
      PromotionStatus promo = move_promotion_status(moved_piece(m), from, to, isCapture);
      if ((is_two_leg_promotion(m) && !promo.allowed)
          || (!is_two_leg_promotion(m) && promo.mandatory))
          return false;
  }

  if (insertMove)
  {
      if (!(edge_insert_types() & type_of(moved_piece(m))))
          return false;
      if (!(edge_insert_region(us) & to))
          return false;
      if (edge_insert_opponent_ejection_lock() && (edge_insert_locks(us) & to))
          return false;

      if (!edge_insert_direction_ok(us, from, to))
          return false;

      if (!empty(to) && !push_move(m))
          return false;
  }
  else if (dropMove && edge_insert_only() && (edge_insert_types() & in_hand_piece_type(m)))
      return false;

  if (pass_until_setup() && must_drop()
      && !has_setup_drop(us)
      && has_setup_drop(them)
      && !passMove)
      return false;

  PotionContext potCtx = setup_potion_context(m, us);
  if (!potCtx.valid)
      return false;

  const bool pureWallMove = is_gating(m) && potCtx.potion == Variant::POTION_TYPE_NB
                         && walling(us) && wall_or_move() && from == to;
  ScopedSpellContext spellScope(potCtx.freezeExtra, potCtx.jumpRemoved);

  {
      SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
      if (!dropMove && !passMove && !pureWallMove && (freeze_squares() & from))
          return false;
      if (laser_game() && is_gating(m))
      {
          Square rotateSq = rotation_square(m);
          if (rotateSq != from && rotateSq != to && (freeze_squares() & rotateSq))
              return false;
      }
      // Castling is also blocked if the participating rook is frozen.
      if (type_of(m) == CASTLING)
      {
          Square rookFrom = to;
          if (piece_on(rookFrom) == NO_PIECE
              || color_of(piece_on(rookFrom)) != us
              || !(castling_rook_pieces(us) & type_of(piece_on(rookFrom))))
              rookFrom = castling_rook_square(us & (to > from ? KING_SIDE : QUEEN_SIDE));
          if (freeze_squares() & rookFrom)
              return false;
      }
  }
  if (potCtx.jumpRemoved && (square_bb(to) & potCtx.jumpRemoved))
      return false;

  const Square shotSq = isCapture ? captureSq : to;

  if (type_of(m) == CASTLING && gamePly < var->castlingForbiddenPlies)
      return false;

  if (from == to && !(passMove || is_laser_fire(m) || is_self_destruct(m) || is_two_leg(m) || (is_promotion_move(m) && sittuyin_promotion()) || pureWallMove || (laser_game() && is_gating(m))))
      return false;

  if (st->pendingClaimPass)
      return passMove;

  if (is_self_destruct(m))
  {
      Piece mover = moved_piece(m);
      if (dropMove || mover == NO_PIECE || color_of(mover) != us)
          return false;
      if (!(self_destruct_types() & piece_set(type_of(mover))))
          return false;
      if (!(self_destruct_region(us) & from))
          return false;
  }

  bool rifleShot = rifle_capture(m) && isCapture && type_of(m) != CASTLING;
  bool cloneMove = is_clone_move(m);
  bool pullMove = is_pull_move(m);
  if (cloneMove && !(clone_targets_from(us, from) & to))
      return false;
  if (pullMove && !(pull_targets_from(us, from, pullFrom) & to))
      return false;
  if (swapMove && !(adjacent_swap_targets_from(us, from) & to))
      return false;
  if (swapMove && gamePly < swap_forbidden_plies())
      return false;
  if (swapMove && swap_no_immediate_return())
  {
      Move prev = st->move;
      if (is_ok(prev) && is_swap_move(prev))
      {
          Square prevFrom = from_sq(prev);
          Square prevTo = to_sq(prev);
          if ((from == prevFrom && to == prevTo) || (from == prevTo && to == prevFrom))
              return false;
      }
  }
  Bitboard removedAttackers = rifleShot ? square_bb(shotSq) : Bitboard(0);
  Square effectiveTo = rifleShot ? from : to;
  Square captureBlastCenter = blast_on_capture_mover_center() ? effectiveTo : shotSq;
  Piece moverPiece = moved_piece(m);
  PieceType movePt = type_of(moverPiece);
  PieceType finalMovePt = movePt;

  Bitboard janggiCannons = pieces(JANGGI_CANNON);
  if (!passMove)
  {
      if (type_of(moverPiece) == JANGGI_CANNON)
          janggiCannons = rifleShot ? (janggiCannons & ~square_bb(shotSq))
                                    : ((!dropMove ? janggiCannons ^ from : janggiCannons) | to);
      else if (janggiCannons & (rifleShot ? square_bb(shotSq) : square_bb(to)))
          janggiCannons ^= (rifleShot ? square_bb(shotSq) : square_bb(to));
  }

  Bitboard janggiCannonsAfter = janggiCannons;

  if (is_promotion_move(m))
      finalMovePt = promotion_type(m);
  else if (type_of(m) == PIECE_PROMOTION || is_two_leg_promotion(m))
      finalMovePt = promoted_piece_type(movePt);
  else if (type_of(m) == PIECE_DEMOTION)
  {
      Piece unpromoted = unpromoted_piece_on(from);
      if (unpromoted != NO_PIECE)
          finalMovePt = type_of(unpromoted);
  }
  if (stackMove)
      finalMovePt = var->combined_piece_type(type_of(moverPiece), type_of(piece_on(to)));
  else if (unstackMove)
      finalMovePt = var->unstackedPieceType[type_of(moverPiece)];

  // Promotions determine the resulting piece; morphs must not apply on top.
  if (   !dropMove
      && type_of(m) != CASTLING
      && !is_any_promotion(m)
      && !passMove)
  {
      if (capture_morph() && isCapture)
      {
          Piece captured = piece_on(shotSq);
          if (captured != NO_PIECE
              && !(rex_exclusive_morph() && type_of(moverPiece) == KING))
              finalMovePt = type_of(captured);
      }

      PieceType moveMorphType = var->moveMorphPieceType[finalMovePt];
      if (moveMorphType != NO_PIECE_TYPE)
          finalMovePt = moveMorphType;
  }

  if (is_promotion_move(m) && !promotion_allowed(us, promotion_type(m), to))
      return false;
  if ((type_of(m) == PIECE_PROMOTION || is_two_leg_promotion(m))
      && (is_promoted(from) || !promotion_allowed(us, promoted_piece_type(type_of(moved_piece(m))))))
      return false;
  // Ordinary shogi-style promotions must honour the decline rule too, so
  // hand-constructed/TT moves cannot bypass it. Scoped to decline-rule
  // variants: without that setting the pre-existing promotion checks above
  // are the complete legality test.
  if (var->promotionDeclineRule && !is_two_leg(m) && type_of(m) == PIECE_PROMOTION
      && !dropMove && !passMove
      && !move_promotion_status(moverPiece, from, to, isCapture).allowed)
      return false;
  if (is_two_leg(m) && isCapture)
  {
      // A double capture removes two victims, but blast, petrification
      // and capture-morph effects are defined for a single capture
      // square. Reject such combinations instead of silently applying
      // the effect to one victim and dropping the other.
      if (twoLegInfo.captures_via() && twoLegInfo.captures_to(from)
          && (blast_on_capture(m) || capture_morph()
              || (var->petrifyOnCaptureTypes & movePt)))
          return false;
  }
  if (rifleShot && is_any_promotion(m))
      return false;
  // Rifle captures leave the mover in place, so there is no gating
  // destination to resolve. Reject instead of silently dropping the gate.
  // Laser rotations share the gating payload but never place a piece, so
  // they remain legal with rifle captures.
  if (rifleShot && !var->laserGame && is_gating(m) && gating_type(m) != NO_PIECE_TYPE)
      return false;
  if (!dropMove && !is_any_promotion(m))
  {
      Piece mover = moved_piece(m);
      Bitboard mandatoryZone = mover == NO_PIECE ? Bitboard(0) : mandatory_promotion_zone(mover);
      if ((mandatoryZone & effectiveTo) && !(mandatoryZone & from))
          return false;
  }

  [[maybe_unused]] Color movedPieceColor = dropMove ? drop_hand_color(us, in_hand_piece_type(m)) : us;
  assert(passMove || pureWallMove || color_of(moved_piece(m)) == movedPieceColor);
  assert(royal_square(us) == SQ_NONE || piece_on(royal_square(us)) == make_piece(us, royal_piece_type(us)));
  assert(passMove || pureWallMove || (board_bb() & to));

  const Square royalSquare = royal_square(us);
  const bool hasRoyal = royalSquare != SQ_NONE;
  const bool autoRoyalCapture = hasRoyal && has_auto_move() && auto_move_turn(us)
                             && !passMove && to == royalSquare;
  if (!passMove && !hasRoyal && royal_piece_type(us) != NO_PIECE_TYPE && is_actual_runtime_royal(us, king_type()))
      return false;

  const bool moverIsRoyal = hasRoyal && from == royalSquare;

  // Physical kings stay uncapturable whenever royal check legality is
  // enforced. checking=false only forbids giving check ("you may not give
  // check", not "kings are non-royal"); allowChecks alone governs whether
  // kings may remain in check or be captured.
  if (!allow_checks() && (pieces(them) & to) && type_of(piece_on(to)) == KING)
      return false;
  // A two-leg move can capture a royal on the bend: apply the same
  // uncapturable-king rule to the intermediate victim.
  if (is_two_leg(m) && !allow_checks())
  {
      Square viaForKing = via_sq(m);
      if (viaForKing != to && (pieces(them) & viaForKing) && type_of(piece_on(viaForKing)) == KING)
          return false;
  }

  const bool simpleLegality = var->simpleLegality
                           && !dropMove
                           && type_of(m) != CASTLING
                           && !passMove
                           && gravity() == NO_GRAVITY
                           && !st->pendingClaimPass
                           && !(pieceMap.runtime_rider_augment_types() & var->pieceTypes)
                           && !(pieceMap.simple_hopper_capture_types() & var->pieceTypes)
                           && !is_gating(m)
                           && !must_capture()
                           && !must_capture_en_passant()
                           && !topology_wraps()
                           && !rifleShot
                           && !cloneMove
                           && !pullMove
                           && !swapMove
                           && !is_self_destruct(m)
                           && !is_stack_move(m)
                           && !is_unstack_move(m)
                           && !paired_drop(m)
                           && !is_promotion_move(m)
                           && !is_two_leg(m)
                           && type_of(m) != PIECE_PROMOTION
                           && type_of(m) != PIECE_DEMOTION;
  if (simpleLegality)
  {
      Bitboard occupied = pieces();
      if (type_of(m) == EN_PASSANT)
          occupied = (pieces() ^ from ^ square_bb(capture_square(to))) | to;
      else if (!dropMove)
          occupied = (pieces() ^ from) | to;

      if (!hasRoyal)
          return !violates_same_player_board_repetition(m);

      Square kingSquareAfterMove = moverIsRoyal ? to : royalSquare;
      if (!allow_checks() && moverIsRoyal)
          return !attackers_to_king(kingSquareAfterMove, occupied, ~us, janggiCannonsAfter)
              && !violates_same_player_board_repetition(m);

      Bitboard postMoveAttackers = attackers_to_king(kingSquareAfterMove, occupied,
                                                     ~us, janggiCannonsAfter);
      return (allow_checks() || !(postMoveAttackers & occupied & ~square_bb(to)))
          && !violates_same_player_board_repetition(m);
  }

  SimulatedMoveInfo simulated;
  bool simulatedReady = false;
  SimulatedMoveInfoGuard simulatedView(*this);
  auto ensure_simulated = [&]() {
      if (!simulatedReady)
      {
          simulated = simulated_move_info(m);
          simulatedView.set(simulated);
          simulatedReady = true;
      }
  };
  auto projected_original_piece_survives = [&](Square sq) {
      ensure_simulated();
      Bitboard bit = square_bb(sq);
      return (simulated.occupiedAfterEffects & bit) && !(simulated.claimedSquares & bit);
  };
  auto royal_survives = [&](Square sq) {
      return !hasRoyal || projected_original_piece_survives(sq);
  };

  if (pureWallMove)
  {
      if (must_capture())
      {
          SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
          if (has_capture())
              return false;
      }
      if (!royal_survives(royalSquare))
          return false;

      Bitboard occupied = pieces() | gating_square(m);
      return (allow_checks() || !hasRoyal || !attackers_to_king(royalSquare, occupied, them, janggiCannonsAfter))
          && !violates_same_player_board_repetition(m);
  }

  if (forced_jump_continuation() && st->forcedJumpSquare != SQ_NONE)
  {
      Piece forcedPiece = piece_on(st->forcedJumpSquare);
      if (forcedPiece != NO_PIECE && st->forcedJumpHasFollowup)
      {
          if (color_of(forcedPiece) != us)
          {
              Piece passPiece = moved_piece(m);
              return passMove && passPiece != NO_PIECE && color_of(passPiece) == us;
          }
          if (passMove || from != st->forcedJumpSquare || !is_jump_capture(m))
              return false;
          if (forced_jump_same_direction() && st->forcedJumpStep
              && forced_jump_step(*this, from, to) != st->forcedJumpStep)
              return false;
      }
  }
  // Universal-hopper semantics are fully encoded in attacks/moves generation and
  // jump_capture_square() capture-square resolution; avoid legacy pre-filters here.
  if ((pieces(us) & to) && !passMove && !is_self_destruct(m) && !is_stack_move(m) && !is_two_leg(m)
      && is_uncapturable_royal_square(us, to) && !autoRoyalCapture)
      return false;
  if (!dropMove && violates_mutual_hop_restriction(from, to, movePt))
      return false;

  OptBool gives = NO_VALUE;
  auto move_gives_check = [&]() {
      if (gives == NO_VALUE)
          gives = gives_check(m) ? VALUE_TRUE : VALUE_FALSE;
      return gives == VALUE_TRUE;
  };

  // Illegal checks
  if (((!checking_permitted() && !allow_checks()) || (sittuyin_promotion() && is_promotion_move(m)) || (!drop_checks() && dropMove)) && move_gives_check())
      return false;

  // gives_check() does not see checks of pseudo-royal pieces. Drops can not
  // give discovered checks, so only the dropped piece's own attacks matter
  // (upstream #1056, fixes pseudo-royal drop checks).
  if (!drop_checks() && dropMove && pseudo_royal_types())
  {
      Bitboard occupied = pieces() | to;
      if (paired_drop(m))
          occupied |= secondary_drop_square(m);
      PieceType dropPt = type_of(moved_piece(m));
      Bitboard dropAttacks = attacks_bb(us, dropPt, to, occupied);
      if (paired_drop(m))
          dropAttacks |= attacks_bb(us, dropPt, secondary_drop_square(m), occupied);
      Bitboard pseudoRoyalsOurs = st->pseudoRoyals & pieces(us);
      if (pseudo_royal_types() & dropPt)
      {
          if (count(us, dropPt) + (paired_drop(m) ? 2 : 1) > pseudo_royal_count())
              pseudoRoyalsOurs &= ~pieces(us, dropPt);
          else
          {
              pseudoRoyalsOurs |= to;
              if (paired_drop(m))
                  pseudoRoyalsOurs |= secondary_drop_square(m);
          }
      }
      // Touching pseudo-royal pieces are immune.
      Bitboard vulnerablePseudoRoyalsOurs = 0;
      if (blast_on_capture() && !blast_promotion() && pseudoRoyalsOurs)
      {
          vulnerablePseudoRoyalsOurs = pseudoRoyalsOurs & ~blast_immune_bb();
          if (blast_immune_types() & dropPt)
          {
              vulnerablePseudoRoyalsOurs &= ~square_bb(to);
              if (paired_drop(m))
                  vulnerablePseudoRoyalsOurs &= ~square_bb(secondary_drop_square(m));
          }
      }
      Bitboard attackedTheirs = dropAttacks & st->pseudoRoyals & pieces(~us);
      while (attackedTheirs)
      {
          Square sr = pop_lsb(attackedTheirs);
          if (!(vulnerablePseudoRoyalsOurs && (vulnerablePseudoRoyalsOurs & blast_pattern(sr))))
              return false;
      }
      // Look for duple check.
      if (var->dupleCheck)
      {
          Bitboard pseudoRoyalCandidates = st->pseudoRoyalCandidates & pieces(~us);
          bool allCheck = bool(pseudoRoyalCandidates);
          while (allCheck && pseudoRoyalCandidates)
          {
              Square sr = pop_lsb(pseudoRoyalCandidates);
              if (   (vulnerablePseudoRoyalsOurs && (vulnerablePseudoRoyalsOurs & blast_pattern(sr)))
                  || !((dropAttacks & sr) || attackers_to(sr, occupied, us)))
                  allCheck = false;
          }
          if (allCheck)
              return false;
      }
  }

  // Optional rule: disallow checkmate by drops.
  // The piece-specific drop-mate ban is a stricter version of the blanket rule.
  if (   dropMove
      && move_gives_check()
      && (   !drop_mates()
          || (drop_no_checkmate_types() & piece_set(type_of(moved_piece(m))))))
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      if (evasion_checkers() && !has_legal_move_ignoring_immediate_end())
          return false;
  }

  // Illegal quiet moves
  if (must_capture() && !isCapture && !scheduledAutoPass)
  {
      SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
      if (has_capture())
          return false;
  }

  if (must_capture_en_passant() && type_of(m) != EN_PASSANT && !scheduledAutoPass)
  {
      SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
      if (has_en_passant_capture())
          return false;
  }

  if (isCapture && type_of(m) != CASTLING && !is_stack_move(m))
  {
      const PieceSet forbidden = var->captureForbiddenByColor[us][type_of(moved_piece(m))];
      if (forbidden)
      {
          Bitboard victims = is_two_leg(m) ? twoLegInfo.captures : square_bb(captureSq);
          if (!is_two_leg(m) && captureSq != to && is_jump_capture(m))
              victims = jump_capture_mask(from, to);
          while (victims)
              if (forbidden & type_of(piece_on(pop_lsb(victims))))
                  return false;
      }
  }

  if (var->pseudoRoyalCaptureIllegal && pseudo_royal_types())
  {
      ensure_simulated();
      Bitboard protectedPseudoRoyals = st->pseudoRoyals;
      if ((isCapture || rifleShot) && (protectedPseudoRoyals & square_bb(shotSq)))
          return false;
      if ((simulated.removedByEffects | simulated.claimedSquares) & protectedPseudoRoyals)
          return false;
  }

  // Pushes relocate a chain of pieces, so the ordinary simulated occupancy
  // path is not authoritative for their king-safety consequences.  Probe the
  // committed move after the push analyzer has accepted it.
  if (var->hasPushing && push_move(m))
  {
      if (violates_same_player_board_repetition(m))
          return false;

      const bool crushCollapse = var->crushTurns > 0 && crush_due_next();
      const PieceType royalType = hasRoyal ? type_of(piece_on(royalSquare)) : NO_PIECE_TYPE;
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      Square probeRoyal = royal_square(us);
      const bool royalCrushed = royalType != NO_PIECE_TYPE && was_crushed(us, royalType);
      if (hasRoyal && probeRoyal == SQ_NONE
          && !(allow_checks() && crushCollapse && royalCrushed))
          return false;
      if (!allow_checks() && probeRoyal != SQ_NONE
          && attackers_to_king(probeRoyal, pieces(), ~us))
          return false;
      return (allow_checks() || !pseudo_royal_types() || !checked_pseudo_royals(us))
          && (!anti_royal_types() || !checked_anti_royals(us));
  }

  // Illegal non-drop moves
  PieceType requiredDropType = must_drop_type();
  bool requiredDropAvailable =
      requiredDropType == ALL_PIECES
          ? can_drop(us, ALL_PIECES)
          : can_drop(us, requiredDropType);

  if (must_drop() && requiredDropAvailable)
  {
      if (dropMove)
      {
          if (requiredDropType != ALL_PIECES && requiredDropType != in_hand_piece_type(m))
              return false;
      }
      else if (evasion_checkers())
      {
          SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
          MoveList<EVASION_CANDIDATES> evasions(*this);
          for (const auto& evasion : evasions)
              if (is_drop_move(evasion) && legal(evasion))
                  return false;
      }
      else
      {
          SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
          // Capture drops are generated only outside QUIETS, so scan all
          // non-evasion moves to find an available drop.
          for (const auto& mquiet : MoveList<NON_EVASIONS>(*this))
              if (is_drop_move(mquiet) && legal(mquiet))
                  return false;
      }
  }

  if (swapMove || pullMove)
  {
      if (violates_same_player_board_repetition(m))
          return false;

      // Swap/pull have their own occupancy, so the ordinary checks below this
      // early return cannot see the exchanged pieces. Apply the rules that do
      // apply here instead of letting them bypass legality entirely.
      if (var->multimoveOffset || var->progressiveMultimove)
      {
          if (passMove != multimove_pass(gamePly))
              return false;
          if (multimove_pass(gamePly + 1)
              && ((!var->multimoveCapture && isCapture) || (!var->multimoveCheck && gives_check(m))))
              return false;
      }

      const bool crushCollapse = var->crushTurns > 0 && crush_due_next();
      const PieceType royalType = hasRoyal ? type_of(piece_on(royalSquare)) : NO_PIECE_TYPE;
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      Square probeRoyal = royal_square(us);
      const bool royalCrushed = royalType != NO_PIECE_TYPE && was_crushed(us, royalType);
      if (hasRoyal && probeRoyal == SQ_NONE
          && !(allow_checks() && crushCollapse && royalCrushed))
          return false;
      if (!allow_checks() && probeRoyal != SQ_NONE && attackers_to_king(probeRoyal, them))
          return false;
      return (allow_checks() || !pseudo_royal_types() || !checked_pseudo_royals(us))
          && (!anti_royal_types() || !checked_anti_royals(us));
  }

  // Illegal drop move
  if (dropMove && !insertMove)
  {
      Bitboard legalDropTargets = ~pieces();
      legalDropTargets |= opening_swap_drop_targets(us, in_hand_piece_type(m));
      if (!paired_drop(m) && (capture_drop_types() & in_hand_piece_type(m)))
      {
          legalDropTargets |= pieces(them);
          if (self_capture(in_hand_piece_type(m)))
          {
              Bitboard ownRoyal = royal_square(us) != SQ_NONE ? square_bb(royal_square(us)) : Bitboard(0);
              legalDropTargets |= pieces(us) & ~ownRoyal;
          }
      }

      if (!(drop_region(us, type_of(moved_piece(m))) & legalDropTargets & to))
          return false;
  }

  if (!placement_rules_legal(m, us))
      return false;

  PieceSet oppositeColorDrops = drop_opposite_color_types(us);
  if (oppositeColorDrops != NO_PIECE_SET && dropMove)
  {
      for (PieceSet ps = oppositeColorDrops; ps; )
      {
          PieceType constrained = pop_lsb(ps);
          if (type_of(moved_piece(m)) != constrained)
          {
              Bitboard remaining = drop_region(us, constrained) & ~pieces() & ~square_bb(to);
              if (paired_drop(m))
                  remaining &= ~square_bb(secondary_drop_square(m));
              // Are enough squares available to drop constrained pieces on opposite colors?
              if (   popcount( DarkSquares & (pieces(us, constrained) | remaining)) < count_with_hand(us, constrained) / 2
                  || popcount(~DarkSquares & (pieces(us, constrained) | remaining)) < count_with_hand(us, constrained) / 2)
                  return false;
          }
          else
          {
              // Drop resulting in same-colored constrained pieces
              Bitboard constrainedAfter = pieces(us, constrained) | square_bb(to);
              if (paired_drop(m))
                  constrainedAfter |= square_bb(secondary_drop_square(m));
              if (   popcount( DarkSquares & constrainedAfter) > (count_with_hand(us, constrained) + 1) / 2
                  || popcount(~DarkSquares & constrainedAfter) > (count_with_hand(us, constrained) + 1) / 2)
                  return false;
          }
      }
  }
  if (dropMove && pay_points_to_drop())
  {
      int count = paired_drop(m) ? 2 : 1;
      if (st->pointsCount[us] < count * var->piecePoints[type_of(moved_piece(m))])
          return false;
  }

  if (gravity() != NO_GRAVITY && !passMove)
  {
      if (var->multimoveOffset || var->progressiveMultimove)
      {
          if (multimove_pass(gamePly))
              return false;
          if (multimove_pass(gamePly + 1)
              && ((!var->multimoveCapture && isCapture) || (!var->multimoveCheck && move_gives_check())))
              return false;
      }

      // Gravity needs a committed-move probe for the resulting royal safety,
      // but castling still has to validate the king's transit squares before
      // the rook lands on its final square or gravity settles the board.
      if (type_of(m) == CASTLING)
      {
          Square rookFrom = to;
          if (piece_on(rookFrom) == NO_PIECE
              || color_of(piece_on(rookFrom)) != us
              || !(castling_rook_pieces(us) & type_of(piece_on(rookFrom))))
              rookFrom = castling_rook_square(us & (to > from ? KING_SIDE : QUEEN_SIDE));

          Square kingTo, rookTo;
          castling_destinations(us, from, rookFrom, kingTo, rookTo);
          if (!royal_survives(moverIsRoyal ? kingTo : royalSquare))
              return false;

          if (is_gating(m) && !laser_game()
              && (gating_square(m) == kingTo || gating_square(m) == rookTo))
              return false;

          bool royalLikeCastler = type_of(piece_on(from)) == KING
                               || type_of(piece_on(from)) == royal_piece_type(us)
                               || (potions_enabled() && type_of(piece_on(from)) == castling_king_piece(us));
          bool spellLikeCastler = type_of(piece_on(from)) != KING && potions_enabled();
          if (royalLikeCastler)
          {
              // Transit checks describe the pre-move position; clear the
              // outer post-move simulation just like the normal castling path.
              SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
              auto attacked = [&](Square s) {
                  Bitboard attackers = spellLikeCastler
                                     ? attackers_to(s, pieces(), ~us, janggiCannonsAfter)
                                     : attackers_to_king(s, pieces(), ~us, janggiCannonsAfter);
                  attackers &= pieces() & ~removedAttackers;
                  if (spellLikeCastler)
                      attackers &= ~freeze_squares(~us);
                  return attackers;
              };

              if (((!allow_checks() && !var->castlingIgnoreCheck) || spellLikeCastler)
                  && attacked(from))
                  return false;

              Direction step = kingTo > from ? WEST : EAST;
              if (kingTo != from)
                  for (Square s = kingTo + step; s != from; s += step)
                  {
                      if (((!allow_checks() && !var->castlingIgnoreCheck) || spellLikeCastler)
                          && attacked(s))
                          return false;
                      if (var->flyingGeneral
                          && (attacks_bb(~us, ROOK, s, pieces() ^ from) & pieces(~us, KING)))
                          return false;
                      if (var->diagonalGeneral
                          && (attacks_bb(~us, BISHOP, s, pieces() ^ from) & pieces(~us, KING)))
                          return false;
                  }
          }
      }

      if (violates_same_player_board_repetition(m))
          return false;

      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      Square probeRoyal = royal_square(us);
      if (hasRoyal && probeRoyal == SQ_NONE)
          return false;
      if (!allow_checks() && probeRoyal != SQ_NONE
          && attackers_to_king(probeRoyal, pieces(), them))
          return false;
      return (allow_checks() || !pseudo_royal_types() || !checked_pseudo_royals(us))
          && (!anti_royal_types() || !checked_anti_royals(us));
  }

  // Illegal king passing move
  if (pass_on_stalemate(us) && passMove && !evasion_checkers())
  {
      SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
      for (const auto& move : MoveList<NON_EVASIONS>(*this))
          if (!is_pass(move) && legal(move))
              return false;
  }

  // Multimoves
  if (var->multimoveOffset || var->progressiveMultimove)
  {
      if (passMove != multimove_pass(gamePly))
          return false;
      if (multimove_pass(gamePly + 1) && ((!var->multimoveCapture && isCapture) || (!var->multimoveCheck && gives_check(m))))
          return false;
  }

  if (passMove)
  {
      Bitboard occupied = pieces();
      return (st->bikjang
           || allow_checks()
           || !hasRoyal
           || !(attackers_to_king(royalSquare, occupied, them, janggiCannonsAfter) & occupied & ~removedAttackers))
          && !violates_same_player_board_repetition(m);
  }

  ensure_simulated();
  Bitboard postMoveOccupied = simulated.effectOccupancy & ~simulated.structuralRemoval;
  Bitboard removedByEffects = simulated.removedByEffects;
  if (!simulated.typeOccupancy.empty())
      janggiCannonsAfter = (simulated.type_pieces(WHITE, JANGGI_CANNON)
                          | simulated.type_pieces(BLACK, JANGGI_CANNON))
                          & simulated.occupiedAfterEffects;

  // Check for attacks to pseudo-royal pieces
  if (pseudo_royal_types() && !allow_checks())
  {
      const bool blastOnCapture = blast_on_capture(m);
      Square kto = rifleShot ? from : to;
      Square blastCenter = (isCapture || rifleShot) ? captureBlastCenter : kto;
      Bitboard occupied = rifleShot ? pieces() : (!dropMove && !cloneMove ? pieces() ^ from : pieces());
      Bitboard blastImmune = blastOnCapture ? blast_immune_bb() : Bitboard(0);
      if (walling_rule() == DUCK)
          occupied ^= st->wallSquares;
      // Ordinary gating pieces and placed walls participate in occupancy;
      // spell-potion targets and laser rotations never do. Mirrors the
      // canonical gating_move_blocks_occupancy() sites; a raw is_gating(m)
      // test (or a bare walling(us) test) would inject the spell square or
      // SquareBB[SQ_NONE] for ordinary moves of a walling side.
      if (gating_move_blocks_occupancy(m) && !laser_game() && is_ok(gating_square(m)))
          occupied |= gating_square(m);
      if (type_of(m) == CASTLING)
      {
          // After castling, the rook and king final positions are the same in
          // Chess960 as they would be in standard chess.
          Square castlingRto;
          castling_destinations(us, from, to, kto, castlingRto);
          Direction step = kto > from ? EAST : WEST;
          // Pseudo-royal king
          if (st->pseudoRoyals & from)
          {
              SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
              // Loop over squares between the king and its final position
              // Ensure to include the initial square if from == kto
              for (Square s = from; from != kto ? s != kto : s == from; s += step)
                  if (  !(blastOnCapture && (blast_pattern(s) & st->pseudoRoyals & pieces(~sideToMove) & ~blastImmune))
                      && ((attackers_to(s, occupied, ~us, janggiCannonsAfter)
                           & ~freeze_squares(~us) & occupied & ~removedAttackers)))
                      return false;
          }
          // Move the rook
          occupied ^= to | castlingRto;
      }
      if (!rifleShot)
          occupied |= kto;
      if (type_of(m) == EN_PASSANT)
      {
          occupied &= ~square_bb(capture_square(to));
          if (potions_enabled() && (pieces(~us) & to))
              occupied = (occupied & ~square_bb(to)) | kto;
      }
      else if (rifleShot)
          occupied &= ~square_bb(shotSq);
      if (isCapture && blastOnCapture)
      {
          occupied &= ~blast_squares(blastCenter);
          if (blast_immune_types() & finalMovePt)
              occupied |= square_bb(kto);
      }
      occupied &= ~removedByEffects;
      // Petrifying a pseudo-royal piece is illegal
      if (isCapture && (var->petrifyOnCaptureTypes & type_of(moved_piece(m))) && (st->pseudoRoyals & from))
          return false;
      Bitboard pseudoRoyals = 0;
      Bitboard pseudoRoyalsTheirs = 0;
      Bitboard pseudoRoyalCandidates = 0;
      if (!simulated.typeOccupancy.empty())
      {
          for (PieceSet ps = pseudo_royal_types(); ps; )
          {
              PieceType pt = pop_lsb(ps);
              Bitboard white = simulated.type_pieces(WHITE, pt);
              Bitboard black = simulated.type_pieces(BLACK, pt);
              Bitboard ours = sideToMove == WHITE ? white : black;
              Bitboard theirs = sideToMove == WHITE ? black : white;
              pseudoRoyalCandidates |= ours;
              if (popcount(ours) <= pseudo_royal_count())
                  pseudoRoyals |= ours;
              if (popcount(theirs) <= pseudo_royal_count())
                  pseudoRoyalsTheirs |= theirs;
          }
          occupied = simulated.occupiedAfterEffects;
      }
      else
      {
          pseudoRoyals = st->pseudoRoyals & pieces(sideToMove);
          pseudoRoyalCandidates = st->pseudoRoyalCandidates & pieces(sideToMove);
          // Add dropped pseudo-royal
          if (dropMove && (pseudo_royal_types() & piece_set(type_of(moved_piece(m)))))
          {
              pseudoRoyals |= square_bb(to);
              if (paired_drop(m))
                  pseudoRoyals |= square_bb(secondary_drop_square(m));
          }
          pseudoRoyalsTheirs = st->pseudoRoyals & pieces(~sideToMove);
          if (cloneMove && (pseudo_royal_types() & piece_set(movePt)))
              pseudoRoyals |= kto;
          else if (!rifleShot && is_ok(from) && (pseudoRoyals & from))
              pseudoRoyals ^= square_bb(from) ^ kto;
          if (cloneMove && (pseudo_royal_types() & piece_set(movePt)))
              pseudoRoyalCandidates |= kto;
          else if (!rifleShot && is_ok(from) && (pseudoRoyalCandidates & from))
              pseudoRoyalCandidates ^= square_bb(from) ^ kto;
          // Piece type after promotion/demotion (shogi-style promotions
          // have no PROMOTION move type; upstream #1094). This covers
          // plain-PROMOTION moves as well via the first branch.
          PieceType newRoyalType = is_promotion_move(m) ? promotion_type(m)
                                 : type_of(m) == PIECE_PROMOTION ? promoted_piece_type(type_of(moved_piece(m)))
                                 : type_of(m) == PIECE_DEMOTION ? type_of(unpromoted_piece_on(from))
                                                               : NO_PIECE_TYPE;
          if (newRoyalType != NO_PIECE_TYPE && (pseudo_royal_types() & newRoyalType))
          {
              if (count(sideToMove, newRoyalType) >= pseudo_royal_count())
                  // increase in count leads to loss of pseudo-royalty
                  pseudoRoyals &= ~pieces(sideToMove, newRoyalType);
              else
                  // promoted piece is pseudo-royal
                  pseudoRoyals |= kto;
          }
          if (newRoyalType != NO_PIECE_TYPE && (pseudo_royal_types() & newRoyalType))
              pseudoRoyalCandidates |= kto;
      }
      // Self-explosions are illegal
      if (pseudoRoyals & ~occupied)
          return false;
      // Petrifiable pseudo-royals can't capture
      Bitboard attackerCandidatesTheirs = occupied & ~square_bb(kto);
      for (PieceSet ps = var->petrifyOnCaptureTypes & pseudo_royal_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          attackerCandidatesTheirs &= ~(simulated.typeOccupancy.empty()
                                       ? pieces(~us, pt)
                                       : simulated.type_pieces(~us, pt));
      }
      // Check for legality unless we capture a pseudo-royal piece
      if (!(pseudoRoyalsTheirs & ~occupied))
          while (pseudoRoyals)
          {
              Square sr = pop_lsb(pseudoRoyals);
              PieceType pt = (sr == kto) ? finalMovePt
                                         : type_of(simulated.typeOccupancy.empty()
                                                   ? piece_on(sr) : simulated.piece_on(sr));
              // Touching pseudo-royal pieces are immune
              if (  !(blastOnCapture && (pseudoRoyalsTheirs & blast_pattern(sr) & ~blastImmune))
                  && (attackers_to_king(sr, occupied, ~us, janggiCannonsAfter, pt, &simulated)
                      & occupied & ~removedAttackers & attackerCandidatesTheirs))
                  return false;
          }
      // Look for duple check
      if (var->dupleCheck)
      {
          bool allCheck = bool(pseudoRoyalCandidates);
          while (allCheck && pseudoRoyalCandidates)
          {
              Square sr = pop_lsb(pseudoRoyalCandidates);
              PieceType pt = (sr == kto) ? finalMovePt
                                         : type_of(simulated.typeOccupancy.empty()
                                                   ? piece_on(sr) : simulated.piece_on(sr));
              // Touching pseudo-royal pieces are immune
              if (!(  !(blastOnCapture && (pseudoRoyalsTheirs & blast_pattern(sr) & ~blastImmune))
                    && (attackers_to_king(sr, occupied, ~us, janggiCannonsAfter, pt, &simulated)
                        & occupied & ~removedAttackers & attackerCandidatesTheirs)))
                  allCheck = false;
          }
          if (allCheck)
              return false;
      }
  }

  // Anti-royal pieces must remain under attack.
      if (anti_royal_types())
      {
          const bool blastOnCapture = blast_on_capture(m);
          Square kto = rifleShot ? from : to;
          Square blastCenter = (isCapture || rifleShot) ? captureBlastCenter : kto;
          Square rfrom = SQ_NONE, rto = SQ_NONE;
          Bitboard occupied = rifleShot ? pieces() : (!dropMove && !cloneMove ? pieces() ^ from : pieces());
          Bitboard blastImmune = blastOnCapture ? blast_immune_bb() : Bitboard(0);
      if (walling_rule() == DUCK)
          occupied ^= st->wallSquares;
      // See the pseudo-royal block: keep occupancy simulation consistent with
      // gating_move_blocks_occupancy() (no spell-square or SQ_NONE injection).
      if (gating_move_blocks_occupancy(m) && !laser_game() && is_ok(gating_square(m)))
          occupied |= gating_square(m);
      if (type_of(m) == CASTLING)
      {
          Square castlingRto;
          castling_destinations(us, from, to, kto, castlingRto);
          rfrom = to;
          rto = castlingRto;
          occupied ^= to | castlingRto;
      }
      if (!rifleShot)
          occupied |= kto;
      else
          occupied &= ~square_bb(shotSq);
      if (type_of(m) == EN_PASSANT)
      {
          occupied &= ~square_bb(capture_square(to));
          if (potions_enabled() && (pieces(~us) & to))
              occupied = (occupied & ~square_bb(to)) | kto;
      }
      if (isCapture && blastOnCapture)
      {
          occupied &= ~blast_squares(blastCenter);
          if (blast_immune_types() & finalMovePt)
              occupied |= square_bb(kto);
      }
      occupied &= ~removedByEffects;

      Bitboard antiRoyals = 0;
      for (PieceSet ps = anti_royal_types(); ps; )
      {
          PieceType pt = pop_lsb(ps);
          int countAfter = count(sideToMove, pt);
          if (!dropMove && !cloneMove && movePt == pt)
              --countAfter;
          if (finalMovePt == pt)
          {
              ++countAfter;
              if (dropMove && paired_drop(m))
                  ++countAfter;
          }

          if (countAfter <= anti_royal_count())
          {
              if (countAfter <= 0)
                  return false; // Anti-royal piece is missing and not replaced

              Bitboard antiRoyalsByType = pieces(sideToMove, pt);
              if (!dropMove && !cloneMove && is_ok(from) && movePt == pt)
                  antiRoyalsByType &= ~square_bb(from);
              antiRoyals |= antiRoyalsByType;
              if (finalMovePt == pt)
              {
                  antiRoyals |= square_bb(kto);
                  if (dropMove && paired_drop(m))
                      antiRoyals |= square_bb(secondary_drop_square(m));
              }
          }
          }
          if (is_ok(rfrom) && (antiRoyals & rfrom))
              antiRoyals ^= square_bb(rfrom) ^ rto;

          Bitboard vulnerableEnemyRoyals = blastOnCapture
                                         ? ((st->pseudoRoyals | pieces(king_type())) & pieces(~us) & occupied) & ~blastImmune
                                         : Bitboard(0);
      while (antiRoyals)
      {
          Square sr = pop_lsb(antiRoyals);
          // Capture morphs deliberately retain the established anti-royal
          // attack semantics here; the captured piece is not an additional
          // attacker merely because the mover acquired its type.
          const SimulatedMoveInfo* antiRoyalSimulation = capture_morph() ? nullptr : &simulated;
          Bitboard attackers = attackers_to(sr, occupied, ~us, janggiCannonsAfter, antiRoyalSimulation)
                              & ~freeze_squares(~us, &simulated) & occupied;
          if (anti_royal_king_mutually_immune())
              attackers &= ~pieces(~us, king_type());
          if (!(occupied & sr)
              || (blastOnCapture && (vulnerableEnemyRoyals & blast_pattern(sr)))
              || !(attackers & ~removedAttackers))
              return false;
      }
  }

  // En passant captures are a tricky special case. Because they are rather
  // uncommon, we do it simply by testing whether the king is attacked after
  // the move is made.
  if (!allow_checks() && type_of(m) == EN_PASSANT && hasRoyal)
  {
      if (!royal_survives(moverIsRoyal ? to : royalSquare))
          return false;

      Square ksq = moverIsRoyal ? to : royalSquare;
      Bitboard occupied = simulated.occupiedAfterEffects;

      assert(ep_squares() & to);
      assert(piece_on(to) == NO_PIECE || (potions_enabled() && (pieces(~us) & to)));

      return !((attackers_to_king(ksq, occupied, ~us, janggiCannonsAfter,
                                  moverIsRoyal ? finalMovePt : NO_PIECE_TYPE, &simulated)
                & ~removedAttackers) & occupied)
          && !violates_same_player_board_repetition(m);
  }

  // Castling moves generation does not check if the castling path is clear of
  // enemy attacks, it is delayed at a later time: now!
  if (type_of(m) == CASTLING)
  {
      Square rookFrom = to;
      if (piece_on(rookFrom) == NO_PIECE
          || color_of(piece_on(rookFrom)) != us
          || !(castling_rook_pieces(us) & type_of(piece_on(rookFrom))))
          rookFrom = castling_rook_square(us & (to > from ? KING_SIDE : QUEEN_SIDE));
      // After castling, the rook and king final positions are the same in
      // Chess960 as they would be in standard chess.
      Square castlingRto;
      castling_destinations(us, from, rookFrom, to, castlingRto);
      Direction step = to > from ? WEST : EAST;

      if (!royal_survives(moverIsRoyal ? to : royalSquare))
          return false;

      // Will the gate be blocked by king or rook?
      if (is_gating(m) && !laser_game()
          && (gating_square(m) == to || gating_square(m) == castlingRto))
          return false;

      // Non-royal castlers are not impeded by attacked transit squares.
      // Spell Chess uses a COMMONER as castling king while still requiring
      // king-like castling safety checks.
      bool royalLikeCastler = type_of(piece_on(from)) == KING
                           || type_of(piece_on(from)) == royal_piece_type(us)
                           || (potions_enabled() && type_of(piece_on(from)) == castling_king_piece(us));
      if (!royalLikeCastler)
          return !violates_same_player_board_repetition(m);

      // Spell-chess uses COMMONER as castling king and still requires
      // "cannot castle through attack", with frozen attackers ignored.
      bool spellLikeCastler = type_of(piece_on(from)) != KING && potions_enabled();
      auto attackers_for_castling = [&](Square s, Bitboard occ, bool finalPosition) {
          auto calculate = [&]() {
              Bitboard att = finalPosition
                           ? (spellLikeCastler
                              ? attackers_to(s, occ, ~us, janggiCannonsAfter, &simulated)
                              : attackers_to_king(s, occ, ~us, janggiCannonsAfter,
                                                   NO_PIECE_TYPE, &simulated))
                           : (spellLikeCastler
                              ? attackers_to(s, occ, ~us, janggiCannonsAfter)
                              : attackers_to_king(s, occ, ~us, janggiCannonsAfter));
              att &= occ & ~removedAttackers;
              if (spellLikeCastler)
                  att &= ~freeze_squares(~us, finalPosition ? &simulated : nullptr);
              return att;
          };
          if (finalPosition)
          {
              SimulatedMoveGuard postMove(*this, m, &simulated);
              return calculate();
          }
          SimulatedMoveGuard currentPosition(*this, MOVE_NONE);
          return calculate();
      };

      if (((!allow_checks() && !var->castlingIgnoreCheck) || spellLikeCastler) && attackers_for_castling(from, pieces(), false))
          return false;

      if (to != from)
          for (Square s = to + step; s != from; s += step)
              if (   (((!allow_checks() && !var->castlingIgnoreCheck) || spellLikeCastler) && attackers_for_castling(s, pieces(), false))
                  || (var->flyingGeneral && (attacks_bb(~us, ROOK, s, pieces() ^ from) & pieces(~us, KING)))
                  || (var->diagonalGeneral && (attacks_bb(~us, BISHOP, s, pieces() ^ from) & pieces(~us, KING))))
                  return false;

      // In case of Chess960, verify if the Rook blocks some checks
      // For instance an enemy queen in SQ_A1 when castling rook is in SQ_B1.
      return ((allow_checks() && !spellLikeCastler)
          || !attackers_for_castling(to, simulated.occupiedAfterEffects, true))
          && !violates_same_player_board_repetition(m);
  }

  Bitboard occupiedAfterEffects = simulated.occupiedAfterEffects;

  // Gated kings and pseudo-royals must not be introduced onto attacked squares.
  // If the move captures an attacker on its way, ignore that disappearing attack.
  if (is_gating(m) && !laser_game() && gating_type(m) != NO_PIECE_TYPE)
  {
      PieceType gateType = gating_type(m);
      if (gateType == KING
          || is_actual_runtime_royal(us, gateType)
          || (pseudo_royal_types() & piece_set(gateType)))
      {
          auto gate_safe = [&](Square gate) {
              if (!is_ok(gate)
                  || !projected_original_piece_survives(gate))
                  return false;
              Bitboard occ = occupiedAfterEffects | square_bb(gate);
              const SimulatedMoveInfo* attackSimulation = &simulated;
              Bitboard attackers = gateType == KING || is_actual_runtime_royal(us, gateType)
                                 ? attackers_to_king(gate, occ, ~us, janggiCannonsAfter,
                                                     NO_PIECE_TYPE, attackSimulation)
                                 : attackers_to(gate, occ, ~us, janggiCannonsAfter,
                                                attackSimulation);
              if (gateType != KING && !is_actual_runtime_royal(us, gateType))
                  attackers &= ~freeze_squares(~us, &simulated);
              attackers &= ~(removedAttackers | removedByEffects);
              return !attackers;
          };

          if (!gate_safe(gating_square(m))
              || (paired_drop(m) && !gate_safe(secondary_drop_square(m))))
              return false;
      }
  }

  // Flying general rule and bikjang
  // In case of bikjang passing is always allowed, even when in check
  if (st->bikjang && passMove)
      return !violates_same_player_board_repetition(m);
  if ((var->flyingGeneral && hasRoyal) || st->bikjang)
  {
      Square generalSquare = st->bikjang && count<KING>(us) == 1 ? square<KING>(us) : royalSquare;
      Square s = from == generalSquare ? (rifleShot ? from : to) : generalSquare;
      if (attacks_bb(~us, ROOK, s, occupiedAfterEffects) & pieces(~us, KING) & ~square_bb(to))
          return false;
  }
  if (var->diagonalGeneral && hasRoyal)
  {
      Square s = moverIsRoyal ? (rifleShot ? from : to) : royalSquare;
      if (attacks_bb(~us, BISHOP, s, occupiedAfterEffects) & pieces(~us, KING) & ~square_bb(to))
          return false;
  }

  // Makpong rule
  if (var->makpongRule && evasion_checkers() && moverIsRoyal && (evasion_checkers() ^ to))
      return false;

  if (var->royalPieceNoThroughCheck && moverIsRoyal)
  {
      Bitboard traversed = is_two_leg(m) ? twoLegInfo.transit
                                         : between_bb(from, to) & ~square_bb(to);
      Bitboard currentJanggiCannons = pieces(JANGGI_CANNON) & ~square_bb(from);
      while (traversed)
      {
          Square s = pop_lsb(traversed);
          Bitboard pathOccupied = (pieces() ^ from) | s;
          if (attackers_to_king(s, pathOccupied, ~us, currentJanggiCannons)
              & ~removedAttackers)
              return false;
      }
  }

  if (hasRoyal && !autoRoyalCapture)
  {
      Square kingSquareAfterMove = moverIsRoyal ? (rifleShot ? from : to)
                                                : royalSquare;
      if (!projected_original_piece_survives(kingSquareAfterMove))
          return false;
  }

  // If the moving piece is a king, check whether the destination square is
  // attacked by the opponent.
  if (!allow_checks() && moverIsRoyal)
      return !(attackers_to_king(rifleShot ? from : to, occupiedAfterEffects, ~us,
                                 janggiCannonsAfter, finalMovePt, &simulated)
               & ~(removedAttackers | removedByEffects))
          && !violates_same_player_board_repetition(m);

  // Return early when without king
  if (!hasRoyal)
      return !violates_same_player_board_repetition(m);

  // A non-king move is legal if the king is not under attack after the move.
  Bitboard postMoveAttackers = attackers_to_king(royalSquare, occupiedAfterEffects, ~us,
                                                 janggiCannonsAfter, NO_PIECE_TYPE, &simulated);
  // The destination is normally occupied by the moving side's piece and is
  // excluded from this safety test.  A color-changing move can instead leave
  // an enemy piece there, which must remain a valid attacker of our royal.
  Bitboard ownMoverSquare = (!rifleShot && (simulated.colorOccupancy[us] & square_bb(to)))
                          ? square_bb(to) : Bitboard(0);
  bool blockedByPostMove = (postMoveAttackers
                         & postMoveOccupied
                         & ~(removedAttackers | removedByEffects)
                         & ~ownMoverSquare) != Bitboard(0);
  return (allow_checks() || !blockedByPostMove)
      && !violates_same_player_board_repetition(m);
}


/// Position::has_legal_move() tests whether there is at least one legal move

bool Position::has_legal_move() const {

  if (is_immediate_game_end())
      return false;

  return has_legal_move_ignoring_immediate_end();
}

bool Position::has_legal_move_ignoring_immediate_end() const {

  if (evasion_checkers())
  {
      MoveList<EVASION_CANDIDATES> evasions(*this);
      for (const auto& evasion : evasions)
          if (legal(evasion) && !virtual_drop(evasion))
              return true;
  }
  else
  {
      for (const auto& move : MoveList<CAPTURES>(*this))
          if (legal(move) && !virtual_drop(move))
              return true;

      for (const auto& move : MoveList<QUIETS>(*this))
          if (legal(move) && !virtual_drop(move))
              return true;
  }

  return false;
}


/// Position::pseudo_legal() takes a random move and tests whether the move is
/// pseudo legal. It is used to validate moves from TT that can be corrupted
/// due to SMP concurrent access or hash position key aliasing.

bool Position::pseudo_legal(const Move m) const {

  Color us = sideToMove;
  Color them = ~us;
  bool dropMove = is_drop_move(m);
  bool insertMove = is_insert_move(m);
  bool passMove = is_pass(m);
  Square from = from_sq(m);
  Square to = to_sq(m);
  Square pullFrom = pull_square(m);
  Piece pc = moved_piece(m);
  detail::TwoLegPath twoLegInfo;
  if (is_two_leg(m))
  {
      twoLegInfo = resolve_two_leg_move(m);
      if (!twoLegInfo.valid)
          return false;
  }
  const bool isCapture = is_two_leg(m) ? bool(twoLegInfo.captures) : capture(m);
  const Square captureSq = isCapture
                         ? (is_two_leg(m) ? twoLegInfo.primary_capture(from) : capture_square(m))
                         : SQ_NONE;
  Color dropColor = dropMove ? drop_hand_color(us, in_hand_piece_type(m)) : us;
  bool rifleShot = rifle_capture(m) && isCapture && type_of(m) != CASTLING;
  Square effectiveTo = rifleShot ? from : to;
  Bitboard removedAttackers = isCapture ? square_bb(captureSq) : Bitboard(0);
  if (isCapture && is_jump_capture(m))
      removedAttackers |= jump_capture_mask(from, to);
  Variant::PotionType pseudoPotion = Variant::POTION_TYPE_NB;
  if (is_gating(m) && !laser_game())
      pseudoPotion = potion_type_from_piece(var, gating_type(m));
  bool pureWallMove = is_gating(m) && pseudoPotion == Variant::POTION_TYPE_NB
                   && walling(us) && wall_or_move() && from == to;

  if (in_opening_self_removal_phase())
      return is_opening_self_removal_move(m);

  if (passMove && !pass(us))
      return false;

  if (pass_until_setup() && must_drop()
      && !has_setup_drop(us)
      && has_setup_drop(them)
      && !passMove)
      return false;

  if (laser_game() && is_gating(m))
  {
      Square rotateSq = rotation_square(m);
      if (!is_ok(rotateSq))
          return false;
      if (rotateSq != from && rotateSq != to && (freeze_squares() & rotateSq))
          return false;
      Piece rotatePc = rotateSq == to ? piece_on(from) : piece_on(rotateSq);
      bool promotionMove = is_promotion_move(m) || type_of(m) == PIECE_PROMOTION;
      PieceType rotateType = promotionMove && rotateSq == to
                           ? (is_promotion_move(m) ? promotion_type(m)
                                                   : promoted_piece_type(type_of(pc)))
                           : type_of(rotatePc);
      // The modulo below needs a positive orientation count; a non-oriented
      // rotate type has count 0. Reject it before dividing, and before any
      // piece_on(rotateSq) on a square outside the board.
      if (promotionMove && (!var->rotationDelta || !is_oriented(rotateType)))
          return false;
      int targetOrient;
      if (promotionMove)
      {
          int current = rotateSq == to
                      && var->hasLaserPromotionOrientation[us][rotateType]
                      ? var->laserPromotionOrientation[us][rotateType]
                      : orientation_on(rotateSq == to ? from : rotateSq);
          targetOrient = (current + var->rotationDelta) % var->orientation_count(rotateType);
      }
      else
          targetOrient = rotation_value(m);

      if (from == to)
      {
          Piece pcFrom = piece_on(from);
          if (rotateSq != from && !(is_laser_fire(m) && var->laserFireAnyRotation))
              return false;
          if (pcFrom == NO_PIECE || color_of(pcFrom) != us
              || rotatePc == NO_PIECE || color_of(rotatePc) != us
              || !is_oriented(rotateType))
              return false;
          int current_orient = orientation_on(rotateSq);
          if (targetOrient < 0 || targetOrient >= var->orientation_count(rotateType))
              return false;
          if (targetOrient == current_orient)
              return false;
          if (!var->rotation_allowed(us, rotateType, current_orient, targetOrient,
                                     var->orientation_count(rotateType)))
              return false;
      }
      else
      {
          if (rotateSq != to && (rotatePc == NO_PIECE || color_of(rotatePc) != us))
              return false;
          if (!is_oriented(rotateType))
              return false;
          int current_orient = promotionMove && rotateSq == to
                             && var->hasLaserPromotionOrientation[us][rotateType]
                             ? var->laserPromotionOrientation[us][rotateType]
                             : orientation_on(rotateSq == to ? from : rotateSq);
          if (targetOrient < 0 || targetOrient >= var->orientation_count(rotateType))
              return false;
          if (targetOrient == current_orient)
              return false;
          if (!var->rotation_allowed(us, rotateType, current_orient, targetOrient,
                                     var->orientation_count(rotateType)))
              return false;
      }
  }

  if (from == to && !(passMove || is_laser_fire(m) || is_self_destruct(m) || is_two_leg(m) || (is_promotion_move(m) && sittuyin_promotion()) || pureWallMove || (laser_game() && is_gating(m))))
      return false;

  if (st->pendingClaimPass)
      return passMove;

  if (!dropMove && !passMove && !pureWallMove && (freeze_squares() & from))
      return false;

  if (is_self_destruct(m))
  {
      if (dropMove || pc == NO_PIECE || color_of(pc) != us)
          return false;
      if (!(self_destruct_types() & piece_set(type_of(pc))))
          return false;
      if (!(self_destruct_region(us) & from))
          return false;
  }

  if (is_promotion_move(m) && !promotion_allowed(us, promotion_type(m), to))
      return false;
  if ((type_of(m) == PIECE_PROMOTION || is_two_leg_promotion(m))
      && (is_promoted(from) || !promotion_allowed(us, promoted_piece_type(type_of(pc)))))
      return false;
  if (!dropMove && !is_any_promotion(m))
  {
      Bitboard mandatoryZone = pc == NO_PIECE ? Bitboard(0) : mandatory_promotion_zone(pc);
      if ((mandatoryZone & effectiveTo) && !(mandatoryZone & from))
          return false;
  }

  if (forced_jump_continuation() && st->forcedJumpSquare != SQ_NONE)
  {
      Piece forcedPiece = piece_on(st->forcedJumpSquare);
      if (forcedPiece != NO_PIECE && st->forcedJumpHasFollowup)
      {
          if (color_of(forcedPiece) != us)
          {
              Piece passPiece = moved_piece(m);
              return passMove && passPiece != NO_PIECE && color_of(passPiece) == us;
          }
          if (passMove)
              return false;
          if (from != st->forcedJumpSquare || !is_jump_capture(m))
              return false;
          if (forced_jump_same_direction() && st->forcedJumpStep
              && forced_jump_step(*this, from, to) != st->forcedJumpStep)
              return false;
      }
  }

  if (has_auto_move() && auto_move_turn(us))
  {
      Move forced = forced_auto_move();
      if (m != forced && !(passMove && pass(us)))
          return false;
  }
  else if (has_auto_move() && !passMove && !dropMove)
  {
      const Piece p = piece_on(from);
      if (p != NO_PIECE && (var->autoMoveTypes & piece_set(type_of(p))))
          return false;
  }

  if (is_laser_fire(m))
      return laser_game() && !var->laserAutoFire && pc != NO_PIECE && color_of(pc) == us
          && type_of(pc) == var->emitterPieceType;

  if (is_pull_move(m))
  {
      if (pc == NO_PIECE || color_of(pc) != us)
          return false;
      if (!(board_bb() & to) || !(board_bb() & pullFrom))
          return false;
      return bool(pull_targets_from(us, from, pullFrom) & to);
  }

  if (is_swap_move(m))
  {
      if (pc == NO_PIECE || color_of(pc) != us)
          return false;
      if (!(board_bb() & to))
          return false;
      if (gamePly < swap_forbidden_plies())
          return false;
      if (swap_no_immediate_return())
      {
          Move prev = st->move;
          if (is_ok(prev) && is_swap_move(prev))
          {
              Square prevFrom = from_sq(prev);
              Square prevTo = to_sq(prev);
              if ((from == prevFrom && to == prevTo) || (from == prevTo && to == prevFrom))
                  return false;
          }
      }
      return bool(adjacent_swap_targets_from(us, from) & to);
  }

  if (is_stack_move(m))
  {
      Piece target = piece_on(to);
      return pc != NO_PIECE && target != NO_PIECE
          && color_of(pc) == us && target == pc
          && var->combined_piece_type(type_of(pc), type_of(target)) != NO_PIECE_TYPE
          && (!is_oriented(type_of(pc)) || orientation_on(from) == orientation_on(to))
          && bool(PseudoAttacks[WHITE][KING][from] & to);
  }

  if (is_unstack_move(m))
      return pc != NO_PIECE && color_of(pc) == us && empty(to)
          && var->can_unstack(type_of(pc))
          && bool(PseudoAttacks[WHITE][KING][from] & to);

  if (is_two_leg(m))
  {
      if (pc == NO_PIECE || color_of(pc) != us)
          return false;
      Square via = via_sq(m);
      PromotionStatus promo = move_promotion_status(pc, from, to, isCapture);
      if (is_two_leg_promotion(m)
          && !promo.allowed)
          return false;
      if (!is_two_leg_promotion(m) && promo.mandatory)
          return false;
      if (!allow_checks())
      {
          if ((pieces(them) & to) && type_of(piece_on(to)) == KING)
              return false;
          if (via != to && (pieces(them) & via) && type_of(piece_on(via)) == KING)
              return false;
      }
  }

  // Universal-hopper semantics are handled by pseudo-move generation and
  // jump_capture_square() capture-square resolution.

  // Illegal moves to squares outside of board or to wall squares
  if (pureWallMove)
  {
      Square wallSq = gating_square(m);
      return wall_target_mask(us, from, from, SQ_NONE, pieces()) & wallSq;
  }

  // Illegal moves to squares outside of board or to wall squares
  if (!(board_bb() & to))
      return false;

  // Use a fast check for piece drops
  if (dropMove)
  {
      if (insertMove)
      {
          return   piece_drops()
                && pc != NO_PIECE
                && color_of(pc) == dropColor
                && (edge_insert_types() & type_of(pc))
                && (edge_insert_region(us) & to)
                && (!edge_insert_opponent_ejection_lock() || !(edge_insert_locks(us) & to))
                && edge_insert_direction_ok(us, from, to)
                && (!pay_points_to_drop() || st->pointsCount[us] >= var->piecePoints[type_of(pc)])
                && (can_drop(us, in_hand_piece_type(m))
                    || (two_boards() && allow_virtual_drop(us, type_of(pc))))
                && (drop_region(us, type_of(pc)) & to)
                && (empty(to) || push_move(m));
      }

      if (edge_insert_only() && (edge_insert_types() & in_hand_piece_type(m)))
          return false;

      Bitboard legalDropTargets = ~pieces();
      legalDropTargets |= opening_swap_drop_targets(us, in_hand_piece_type(m));
      if (!paired_drop(m) && (capture_drop_types() & in_hand_piece_type(m)))
      {
          legalDropTargets |= pieces(them);
          if (self_capture(in_hand_piece_type(m)))
          {
              Bitboard ownRoyal = royal_square(us) != SQ_NONE ? square_bb(royal_square(us)) : Bitboard(0);
              legalDropTargets |= pieces(us) & ~ownRoyal;
          }
      }
      if (paired_drop(m))
      {
          Square to2 = secondary_drop_square(m);
          Color handColor = drop_hand_color(us, in_hand_piece_type(m));
          return   piece_drops()
                && pc != NO_PIECE
                && color_of(pc) == handColor
                && count_in_hand(handColor, in_hand_piece_type(m)) >= 2
                && (symmetric_drop_types() & in_hand_piece_type(m))
                && (!pay_points_to_drop() || st->pointsCount[us] >= 2 * var->piecePoints[type_of(pc)])
                && !(pieces() & to2)
                && to != to2
                && mirrored_pair_drop_square(to) == to2
                && (drop_region(us, type_of(pc)) & legalDropTargets & to)
                && (drop_region(us, type_of(pc)) & legalDropTargets & to2)
                && type_of(pc) == in_hand_piece_type(m)
                && placement_rules_legal(m, us);
      }

      return   piece_drops()
            && pc != NO_PIECE
            && color_of(pc) == dropColor
            && (!pay_points_to_drop() || st->pointsCount[us] >= var->piecePoints[type_of(pc)])
            && (can_drop(us, in_hand_piece_type(m))
                || (two_boards() && allow_virtual_drop(us, type_of(pc)))
                || (capture_type() == PRISON && exchange_piece(m) != NO_PIECE_TYPE
                        && count_in_prison(us, exchange_piece(m)) > 0
                        && count_in_prison(~us, in_hand_piece_type(m)) > 0))
            && (drop_region(us, type_of(pc)) & legalDropTargets & to)
            && (drop_piece_types(in_hand_piece_type(m)) & type_of(pc))
            && placement_rules_legal(m, us);
  }

  // Use a slower but simpler function for uncommon cases
  // yet we skip the legality check of MoveList<LEGAL>().
  PotionContext potCtx = setup_potion_context(m, us);
  if (!potCtx.valid)
      return false;

  if (type_of(m) == CASTLING && gamePly < var->castlingForbiddenPlies)
      return false;
  if (potCtx.jumpRemoved && (square_bb(to) & potCtx.jumpRemoved))
      return false;

  if (type_of(m) != NORMAL || is_gating(m))
  {
      if (potCtx.potion != Variant::POTION_TYPE_NB)
          return potion_move_pseudo_legal(*this, m)
              && !violates_same_player_board_repetition(m);

      // Multiple encodings can describe the same two-leg transition. The
      // path was validated above; accept valid aliases even when generation
      // chose a different canonical route.
      if (is_two_leg(m))
          return !violates_same_player_board_repetition(m);

      // Same fallback owner as generate<LEGAL>/MovePicker: wrapped boards and
      // bent two-leg checks use NON_EVASIONS + legal() filtering.
      return (evasion_checkers() ? MoveList<EVASION_CANDIDATES>(*this).contains(m)
                                 : MoveList<NON_EVASIONS>(*this).contains(m))
          && !violates_same_player_board_repetition(m);
  }

  ScopedSpellContext spellScope(potCtx.freezeExtra, potCtx.jumpRemoved);

  // Handle the case where a mandatory piece promotion/demotion is not taken
  if (    mandatory_piece_promotion()
      && (is_promoted(from) ? piece_demotion() : promoted_piece_type(type_of(pc)) != NO_PIECE_TYPE)
      && (promotion_zone(pc) & (SquareBB[from] | effectiveTo))
      && (!piece_promotion_on_capture() || isCapture))
      return false;

  // Is not a promotion, so promotion piece must be empty
  if (promotion_type(m) != NO_PIECE_TYPE && !is_self_destruct(m) && !is_first_move_special(m))
      return false;

  // If the 'from' square is not occupied by a piece belonging to the side to
  // move, the move is obviously not legal.
  if (pc == NO_PIECE || color_of(pc) != us)
      return false;

  const bool pushMove = push_move(m);

  // The destination square cannot be occupied by a friendly piece unless
  // self-capture is enabled. Friendly kings remain uncapturable.
  if ((pieces(us) & to) && !is_pass(m) && !is_self_destruct(m))
  {
      bool antiRoyalSelfCapture = anti_royal_self_capture_only() && (anti_royal_types() & piece_set(type_of(pc)));
      if (!pushMove && !((self_capture(type_of(pc)) || antiRoyalSelfCapture) && isCapture))
          return false;
      if (is_uncapturable_royal_square(us, to)
          && !(has_auto_move() && auto_move_turn(us)))
          return false;
  }

  if ((anti_royal_self_capture_only() && (anti_royal_types() & piece_set(type_of(pc)))) && (pieces(them) & to) && !is_self_destruct(m))
      return false;

  // See legal(): kings stay uncapturable whenever royal check legality is
  // enforced; allowChecks alone governs capturability.
  if (!allow_checks() && (pieces(them) & to) && type_of(piece_on(to)) == KING)
      return false;
  if (is_two_leg(m) && !allow_checks())
  {
      Square viaForKing = via_sq(m);
      if (viaForKing != to && (pieces(them) & viaForKing) && type_of(piece_on(viaForKing)) == KING)
          return false;
  }

  // Handle the special case of a pawn move
  if (type_of(pc) == PAWN && !topology_wraps())
  {
      // We have already handled promotion moves, so destination
      // cannot be on the 8th/1st rank.
      if (mandatory_pawn_promotion() && (promotion_zone(pc) & effectiveTo) && !sittuyin_promotion())
          return false;

      Square step1 = pawn_step(from, us, 1);
      Square step2 = pawn_step(from, us, 2);
      Square step3 = pawn_step(from, us, 3);
      const bool isStandardPawnMove =
             (pawn_attacks_bb(us, from) & (self_capture(PAWN) ? pieces() : pieces(~us)) & to)
          || ((step1 == to) && !(pieces() & to))
          || (   (step2 == to)
              && (double_step_region(pc) & from)
              && !(pieces() & (to | step1)))
          || (   (step3 == to)
              && (triple_step_region(pc) & from)
              && !(pieces() & (to | step1 | step2)));

      // Custom pawn Betza (e.g. royal-race) can define non-orthodox pawn movement.
      if (!isStandardPawnMove
          && !is_self_destruct(m)
          && !(pushMove ? (push_targets_from(us, type_of(pc), from) & to)
                        : ((isCapture ? attacks_from(us, type_of(pc), from)
                                       : moves_from(us, type_of(pc), from)) & to)))
          return false;
  }
  else if (!is_self_destruct(m)
        && !(pushMove ? (push_targets_from(us, type_of(pc), from) & to)
                      : ((isCapture ? attacks_from(us, type_of(pc), from) : moves_from(us, type_of(pc), from)) & to)))
      return false;

  // Hopper-type pieces can optionally be configured to avoid hopping over
  // or capturing selected piece types (e.g. Janggi cannons vs cannons).
  PieceType movePt = type_of(pc);
  if (violates_mutual_hop_restriction(from, to, movePt))
      return false;

  // Evasions generator already takes care to avoid some kind of illegal moves
  // and legal() relies on this. We therefore have to take care that the same
  // kind of moves are filtered out here.
  if (!allow_checks() && evasion_checkers() && !(evasion_checkers() & non_sliding_riders()))
  {
      const Square royalSq = royal_square(us);
      assert(royalSq != SQ_NONE);

      if (from != royalSq)
      {
          if (topology_wraps())
          {
              Bitboard occupied = (pieces() ^ from) | to;
              if (pushMove)
              {
                  PushInfo info;
                  if (!analyze_push(m, info))
                      return false;
                  Square cur = info.tail;
                  Square next = SQ_NONE;
                  while (true)
                  {
                      if (!advance_square(*this, cur, info.stepF, info.stepR, next))
                          break;
                      occupied ^= square_bb(cur) ^ square_bb(next);
                      if (cur == to)
                          break;
                      cur = retreat_square(*this, cur, info.stepF, info.stepR);
                  }
                  if (info.ejects)
                      occupied ^= square_bb(info.tail);
              }
              if (paired_drop(m))
                  occupied |= square_bb(secondary_drop_square(m));
              if (attackers_to_king(royalSq, occupied, ~us) & ~removedAttackers)
                  return false;
          }
          else
          {
          Bitboard evasionTargets = AllSquares;
          Bitboard remaining = evasion_checkers();
          while (remaining)
              evasionTargets &= checker_evasion_targets(us, royalSq, pop_lsb(remaining));

          const bool blastEvasion = ((isCapture || rifle_capture(m)) && blast_on_capture(m)) ||
                                    (!isCapture && !rifle_capture(m) && !is_self_destruct(m) && blast_on_move()) ||
                                    (is_self_destruct(m) && blast_on_self_destruct());
          const bool effectEvasion = blastEvasion || var->freezePieceTypes || var->trapRegion;
          if (!effectEvasion)
          {
              Bitboard jumpHurdles = is_jump_capture(m) ? jump_capture_mask(from, to) : Bitboard(0);
              if (jumpHurdles & evasion_checkers())
              {
                  Bitboard unblockedCheckers = evasion_checkers() & ~jumpHurdles;
                  while (unblockedCheckers)
                      if (!(checker_evasion_targets(us, royalSq, pop_lsb(unblockedCheckers)) & to))
                          return false;
              }
              else if (!(evasionTargets & to))
                  return false;
          }
          }
      }
      // In case of king moves under check we have to remove king so as to catch
      // invalid moves like b1a1 when opposite queen is on c1.
      else if (attackers_to_king(to, pieces() ^ from, ~us))
          return false;
  }

  return !violates_same_player_board_repetition(m);
}

Bitboard Position::checker_evasion_targets(Color us, Square royalSq, Square checksq) const {
    PieceType checkerPt = type_of(piece_on(checksq));
    Bitboard checkerMask = square_bb(checksq);
    Bitboard t = (AttackRiderTypes[checkerPt] & RIDER_ROSE)
               ? rose_between_intersection_bb(royalSq, checksq, pieces())
               : between_bb(royalSq, checksq, checkerPt);

    bool blockableNightrider = AttackRiderTypes[checkerPt] & RIDER_NIGHTRIDER;
    if ((checkerMask & non_sliding_riders()) && !blockableNightrider)
        t = ~pieces(us);
    if (LeaperAttacks[~us][checkerPt][checksq] & royalSq)
        t = checkerMask;
    return t;
}

bool Position::push_move(Move m) const {
  PushInfo info;
  return analyze_push(m, info);
}


/// Position::gives_check() tests whether a pseudo-legal move gives a check

bool Position::gives_check(Move m) const {

  assert(is_ok(m));
  if (var->simpleLegality && !allow_checks() && type_of(m) == NORMAL && !is_gating(m)
      && !topology_wraps() && !has_two_leg_moves() && count<KING>(~sideToMove) == 1)
  {
      const Square from = from_sq(m), to = to_sq(m);
      const Piece mover = piece_on(from);
      if (mover != NO_PIECE && from != to && !(check_squares(type_of(mover)) & from))
      {
          assert(color_of(mover) == sideToMove);
          return (check_squares(type_of(mover)) & to)
              || ((blockers_for_king(~sideToMove) & from)
                  && !aligned(from, to, square<KING>(~sideToMove)));
      }
  }

#ifdef NDEBUG
  return gives_check_impl(m);
#else
  bool fastResult = gives_check_impl(m);

  static thread_local bool in_gives_check_cross_check = false;
  if (!in_gives_check_cross_check)
  {
      PotionContext potCtx = setup_potion_context(m, sideToMove);
      const bool crushCollapse = var->crushTurns > 0 && crush_due_next();

      const bool isComplex = is_clone_move(m)
                         || (potCtx.potion != Variant::POTION_TYPE_NB)
                         || (potions_enabled()
                             && (st->potionZones[WHITE][Variant::POTION_FREEZE]
                                 || st->potionZones[BLACK][Variant::POTION_FREEZE]))
                         || is_drop_move(m)
                         || (var->wallingRule != NO_WALLING)
                         || (var->antiRoyalTypes != NO_PIECE_SET)
                         || (var->pseudoRoyalTypes != NO_PIECE_SET)
                         || var->freezePieceTypes
                         || var->trapRegion
                         // A no-check anti-royal capture morph deliberately
                         // does not report the newly acquired identity as an
                         // ordinary check source, unlike the committed
                         // position's physical-king attack map.
                         || (capture_morph()
                             && !(capture(m) && anti_royal_types() && !checking_permitted()))
                         || var->hasMoveMorph
                         || var->changingColorPieceTypes
                         || var->blastPassiveTypes
                         || var->blastPromotion
                         || gravity() != NO_GRAVITY
                         || crushCollapse
                         || var->removeConnectN
                         || var->surroundCaptureOpposite
                         || var->surroundCaptureIntervene
                         || var->surroundCaptureEdge
                         || blast_on_capture(m)
                         || blast_on_move()
                         || blast_on_self_destruct()
                          || has_pushing()
                          || type_of(m) == PULL
                          || topology_wraps()
                          || laser_game()
                         || has_adjacent_swapping()
                         || is_swap_move(m)
                         || is_two_leg(m)
                         || type_of(m) == DROP2
                         || type_of(m) == INSERT;

      const bool usingPhysicalKingTarget = count<KING>(~sideToMove) == 1;
      // With allowChecks, physical-king predictions can differ from the
      // evasion map. Royal-less moves and committed-state probes agree.
      const bool crossCheckCompatible = (!allow_checks()
                                        || (!usingPhysicalKingTarget && royal_square(~sideToMove) == SQ_NONE)
                                        || is_clone_move(m) || is_pass(m)
                                        || gravity() != NO_GRAVITY || topology_wraps() || laser_game()
                                        || has_pushing() || has_adjacent_swapping() || is_swap_move(m)
                                        || type_of(m) == PULL || type_of(m) == DROP2 || type_of(m) == INSERT
                                        || (must_drop() && count_in_hand(KING)))
                                       && !(capture_morph() && capture(m)
                                            && anti_royal_types() && !checking_permitted());

      if (isComplex && crossCheckCompatible)
      {
          in_gives_check_cross_check = true;

          Square royalSq = usingPhysicalKingTarget ? square<KING>(~sideToMove)
                                                   : royal_square(~sideToMove);
          if (royalSq == SQ_NONE && count<KING>(~sideToMove) != 1)
              royalSq = SQ_NONE;
          else if (royalSq == SQ_NONE)
              royalSq = square<KING>(~sideToMove);

          const Piece moverBeforeProbe = moved_piece(m);
          StateInfo nextState;
          // The reference must probe the committed position, even under an outer simulation.
          SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
          ScopedProbeMove probe(*this, m, nextState);
          bool slowResult = is_clone_move(m)
                         ? bool(checkers())
                         : (bool(evasion_checkers()) || (laser_game() && royalSq != SQ_NONE && piece_on(royalSq) == NO_PIECE));
          if (crushCollapse)
          {
              if (!is_pass(m) && moverBeforeProbe == NO_PIECE)
                  slowResult = false;
              else
              {
                  Value probeResult = VALUE_NONE;
                  if (is_immediate_game_end(probeResult))
                      slowResult = false;
                  else if (!allow_checks())
                      slowResult = bool(evasion_checkers()) || bool(checkers());
                  else
                  {
                      Square probeRoyalSq = royal_square(sideToMove);
                      slowResult = probeRoyalSq != SQ_NONE && piece_on(probeRoyalSq) != NO_PIECE
                                && bool(attackers_to_king(probeRoyalSq, ~sideToMove));
                  }
              }
          }

          in_gives_check_cross_check = false;

          assert(fastResult == slowResult);
      }
  }

  return fastResult;
#endif
}

bool Position::gives_check_impl(Move m) const {

  assert(is_ok(m));
  if (gravity() != NO_GRAVITY && !is_pass(m))
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      return bool(evasion_checkers()) || bool(checkers());
  }
  Piece mover = moved_piece(m);
  // Setup/pass-style pseudo-legal moves can exist without a board mover.
  if (var->crushTurns > 0 && crush_due_next() && (is_pass(m) || mover != NO_PIECE))
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      Value probeResult = VALUE_NONE;
      if (is_immediate_game_end(probeResult))
          return false;
      if (!allow_checks())
          return bool(evasion_checkers()) || bool(checkers());
      Square royalSq = royal_square(sideToMove);
      if (royalSq == SQ_NONE || piece_on(royalSq) == NO_PIECE)
          return false;
      return bool(attackers_to_king(royalSq, ~sideToMove));
  }
  if (is_pass(m))
      return false;
  if (mover == NO_PIECE)
      return false;

  Square from = from_sq(m);
  Square to = to_sq(m);
  bool dropMove = is_drop_move(m);
  assert(color_of(mover) == (dropMove ? drop_hand_color(sideToMove, in_hand_piece_type(m)) : sideToMove));

  PotionContext potCtx = setup_potion_context(m, sideToMove);
  if (!potCtx.valid)
      return false;

  // No-check anti-royal capture-morph variants historically do not treat the
  // newly acquired anti-royal identity as an ordinary check source.
  if (capture_morph() && capture(m) && anti_royal_types() && !checking_permitted())
      return false;

  ScopedSpellContext spellScope(potCtx.freezeExtra, potCtx.jumpRemoved);

  {
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      if (!dropMove && (freeze_squares() & from))
          return false;
  }
  if (potCtx.jumpRemoved && (square_bb(to) & potCtx.jumpRemoved))
      return false;

  bool rifleShot = rifle_capture(m) && capture(m) && type_of(m) != CASTLING;
  bool cloneMove = is_clone_move(m);
  Square shotSq = capture(m) ? capture_square(m) : to;
  Square attackFrom = rifleShot ? from : to;

  // A clone can give check to a pseudo-/anti-royal even when the variant has
  // no ordinary king.  Probe it before requiring a conventional royal target.
  if (cloneMove)
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      return bool(checkers());
  }

  const bool usingPhysicalKingTarget = count<KING>(~sideToMove) == 1;
  Square royalSq = usingPhysicalKingTarget ? square<KING>(~sideToMove)
                                           : royal_square(~sideToMove);
  if (royalSq == SQ_NONE && count<KING>(~sideToMove) != 1)
      return false;
  if (royalSq == SQ_NONE)
      royalSq = square<KING>(~sideToMove);
  if (!is_ok(royalSq))
      return false;
  const Piece royalPiece = piece_on(royalSq);
  const PieceType royalType = royalPiece != NO_PIECE ? type_of(royalPiece) : king_type();
  if (!is_ok(attackFrom))
      return false;

  // King setup can preserve an existing attack on the opponent's royal.
  if ((must_drop() && count_in_hand(KING))
      || topology_wraps()
      || laser_game()
      || has_pushing()
      || has_adjacent_swapping()
      || is_swap_move(m)
      || type_of(m) == PULL
      || type_of(m) == DROP2
      || type_of(m) == INSERT)
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      bool givesCheck = bool(evasion_checkers())
                    || (laser_game() && piece_on(royalSq) == NO_PIECE);
      return givesCheck;
  }

  SimulatedMoveGuard guard(*this, m);
  SimulatedMoveInfo simulated = simulated_move_info(m);
  SimulatedMoveInfoGuard simulatedView(*this);
  simulatedView.set(simulated);
  // Blast promotion changes the movement type of a surviving bystander.  The
  // committed position is the authoritative attack map for that uncommon
  // case; the ordinary simulated path intentionally only models occupancy.
  if (simulated.blastPromotionOccupancy)
  {
      StateInfo nextState;
      SimulatedMoveGuard clearSimulation(*this, MOVE_NONE);
      ScopedProbeMove probe(*this, m, nextState);
      return bool(evasion_checkers()) || (laser_game() && piece_on(royalSq) == NO_PIECE);
  }
  Bitboard occupied = simulated.occupiedAfterEffects;
  const Bitboard frozenAttackers = freeze_squares(sideToMove, &simulated);

  if (gating_move_blocks_occupancy(m))
      occupied |= square_bb(gating_square(m));

  const bool attackFromSurvives = occupied & square_bb(attackFrom);
  const Piece simulatedMover = simulated.placedPiece;
  const bool simulatedMoverFriendly = simulatedMover != NO_PIECE
                                    && color_of(simulatedMover) == sideToMove;
  const PieceType pt = simulatedMoverFriendly ? type_of(simulatedMover) : NO_PIECE_TYPE;

  Bitboard janggiCannons = simulated.typeOccupancy.empty()
                         ? pieces(JANGGI_CANNON)
                         : (simulated.type_pieces(WHITE, JANGGI_CANNON)
                          | simulated.type_pieces(BLACK, JANGGI_CANNON));
  if (simulated.typeOccupancy.empty())
  {
      if (type_of(mover) == JANGGI_CANNON)
          janggiCannons = rifleShot ? (janggiCannons & ~square_bb(shotSq))
                                    : ((!dropMove && !cloneMove ? janggiCannons ^ from : janggiCannons) | to);
      else if (janggiCannons & to)
          janggiCannons ^= to;
  }

  if (attackFromSurvives && simulatedMoverFriendly
      && !(frozenAttackers & square_bb(attackFrom)) && usingPhysicalKingTarget
      && (attackers_to_king(royalSq, occupied, sideToMove, janggiCannons,
                            NO_PIECE_TYPE, &simulated) & square_bb(attackFrom)))
      return !(var->captureForbiddenByColor[sideToMove][pt] & royalType);

  // Is there a direct check?
  if (attackFromSurvives
      && simulatedMoverFriendly
      && !(frozenAttackers & square_bb(attackFrom))
      && !is_promotion_move(m) && type_of(m) != PIECE_PROMOTION && type_of(m) != PIECE_DEMOTION && type_of(m) != CASTLING
      && !((var->petrifyOnCaptureTypes & pt) && capture(m)))
  {
      if (!(var->captureForbiddenByColor[sideToMove][pt] & royalType)
          && !(anti_royal_king_mutually_immune() && royalType == king_type()
               && (anti_royal_types() & piece_set(pt))))
      {
          if (pt == JANGGI_CANNON)
          {
              if (attacks_bb(sideToMove, pt, attackFrom, occupied) & attacks_bb(sideToMove, pt, attackFrom, occupied & ~janggiCannons) & royalSq)
                  return true;
          }
          else if (pieceMap.get(pt)->has_hopper_like_capture())
          {
              if (attacks_bb(sideToMove, pt, attackFrom, occupied) & royalSq)
                  return true;
          }
          else if (AttackRiderTypes[pt] & ASYMMETRICAL_RIDERS)
          {
              if (attacks_bb(sideToMove, pt, attackFrom, occupied) & royalSq)
                  return true;
          }
          else if (usingPhysicalKingTarget)
          {
              if (attacks_bb(sideToMove, pt, attackFrom, occupied) & royalSq)
                  return true;
          }
          else if (check_squares(pt) & attackFrom)
              return true;
      }
      if (var->blastPassiveTypes && (var->blastPassiveTypes & piece_set(pt))
          && !(frozenAttackers & square_bb(to)))
      {
          if (!(blast_immune_bb() & royalSq) && (blast_pattern(royalSq) & to))
              return true;
      }
  }

  // Is there a discovered check?
  Bitboard discCheckSq = 0;
  if (!dropMove)
      discCheckSq = rifleShot ? square_bb(to) : square_bb(from);
  // A two-step via capture can unblock a line through the intermediate
  // square, so include it as a potential discovered-check source.
  if (is_two_leg(m) && capture(m))
      discCheckSq |= square_bb(via_sq(m));

  const bool freezingChanged = (var->freezePieceTypes
      && (var->freezeAttackedSquares
          || simulated.freezerOccupancy[WHITE] != pieces(WHITE, var->freezePieceTypes)
          || simulated.freezerOccupancy[BLACK] != pieces(BLACK, var->freezePieceTypes)))
      || (potions_enabled() && bool(st->potionZones[~sideToMove][Variant::POTION_FREEZE]));
  if (  (((!dropMove && (blockers_for_king(~sideToMove) & discCheckSq)) || var->trapRegion
          || freezingChanged
          || var->hookPieceTypes)
         || (non_sliding_riders() & pieces(sideToMove)))
      && (attackers_to_king(royalSq, occupied, sideToMove, janggiCannons,
                            NO_PIECE_TYPE, &simulated)
          & occupied & simulated.colorOccupancy[sideToMove]))
      return true;

  if (is_jump_capture(m)
      && (jump_capture_mask(from, to) & ~square_bb(shotSq))
      && (attackers_to_king(royalSq, occupied, sideToMove, janggiCannons,
                            NO_PIECE_TYPE, &simulated)
          & occupied & simulated.colorOccupancy[sideToMove]))
      return true;

  // Is there a check by gated pieces?
  if (    is_gating(m) && !laser_game()
      && potCtx.potion == Variant::POTION_TYPE_NB
      && gating_type(m) != NO_PIECE_TYPE)
  {
      if (!(frozenAttackers & square_bb(gating_square(m)))
          && (attacks_bb(sideToMove, gating_type(m), gating_square(m), occupied ^ square_bb(gating_square(m))) & royalSq))
          return true;
      if (paired_drop(m) && !(frozenAttackers & square_bb(secondary_drop_square(m)))
          && (attacks_bb(sideToMove, gating_type(m), secondary_drop_square(m), occupied ^ square_bb(secondary_drop_square(m))) & royalSq))
          return true;
  }

  // Petrified piece can't give check
  if (pt != NO_PIECE_TYPE && (var->petrifyOnCaptureTypes & pt) && capture(m))
      return false;

  // Is there a check by special diagonal moves?
  if (more_than_one(diagonal_lines() & (to | royalSq)))
  {
      PieceType diagType = pt == WAZIR ? FERS : pt == SOLDIER ? PAWN : pt == ROOK ? BISHOP : NO_PIECE_TYPE;
      if (attackFromSurvives && simulatedMoverFriendly && !(frozenAttackers & square_bb(attackFrom))
          && diagType && (attacks_bb(sideToMove, diagType, attackFrom, occupied) & royalSq))
          return true;
      else if (attackFromSurvives && !(frozenAttackers & square_bb(attackFrom))
               && pt == JANGGI_CANNON && (janggi_cannon_diagonal_targets(attackFrom, occupied) & royalSq))
          return true;
  }

  switch (type_of(m))
  {
  case NORMAL:
  case DROP:
  case INSERT:
  case SPECIAL:
  case PULL:
  case SWAP:
  case DROP2:
      return false;

  case PROMOTION:
  case PROMOTION_POTION:
  case PIECE_PROMOTION:
  case PIECE_DEMOTION:
      return attackFromSurvives
          && simulatedMoverFriendly
          && !(frozenAttackers & square_bb(attackFrom))
          && pt != NO_PIECE_TYPE
          && (attacks_bb(sideToMove, pt, to, occupied) & royalSq);

  // En passant capture with check? We have already handled the case
  // of direct checks and ordinary discovered check, so the only case we
  // need to handle is the unusual case of a discovered check through
  // the captured pawn.
  case EN_PASSANT:
  {
      return attackers_to_king(royalSq, occupied, sideToMove, janggiCannons,
                               NO_PIECE_TYPE, &simulated)
           & occupied;
  }
  case CASTLING:
  {
      // Castling is encoded as 'king captures the rook'
      Square kfrom = from;
      Square rfrom = to;
      Square kto, rto;
      castling_destinations(sideToMove, kfrom, rfrom, kto, rto);

      // Is there a discovered check?
      if (   castling_rank(WHITE) > RANK_1
          && ((blockers_for_king(~sideToMove) & rfrom) || (non_sliding_riders() & pieces(sideToMove)))
          && attackers_to_king(royalSq, occupied, sideToMove, janggiCannons, NO_PIECE_TYPE, &simulated))
          return true;

      return   (occupied & square_bb(rto))
            && !(frozenAttackers & square_bb(rto))
            && (PseudoAttacks[sideToMove][type_of(piece_on(rfrom))][rto] & royalSq)
            && (attacks_bb(sideToMove, type_of(piece_on(rfrom)), rto, occupied) & royalSq);
  }
  default:
      assert(false);
      return false;
  }
}

PotionContext Position::setup_potion_context(Move m, Color us) const {
    PotionContext pc;
    bool hasPotion = (!laser_game() && is_gating(m) && gating_type(m) != NO_PIECE_TYPE)
                  || (type_of(m) == PROMOTION_POTION);
    if (hasPotion)
    {
        Square gs = (type_of(m) == PROMOTION_POTION) ? potion_target_square(m) : gating_square(m);
        if (!is_ok(gs))
        {
            pc.valid = false;
            return pc;
        }
        pc.potion = (type_of(m) == PROMOTION_POTION)
                     ? static_cast<Variant::PotionType>(potion_type(m))
                     : potion_type_from_piece(var, gating_type(m));
        if (pc.potion != Variant::POTION_TYPE_NB)
        {
            if (!can_cast_potion(us, pc.potion))
            {
                pc.valid = false;
                return pc;
            }
            if (pc.potion == Variant::POTION_FREEZE)
                pc.freezeExtra = freeze_zone_from_square(gs);
            else if (pc.potion == Variant::POTION_JUMP)
            {
                pc.jumpRemoved = square_bb(gs);
                if (!piece_on(gs))
                    pc.valid = false;
            }
        }
    }
    return pc;
}

bool Position::analyze_push(Move m, PushInfo& info) const {
    info = PushInfo{};
    if (!var->hasPushing)
        return false;
    return type_of(m) == INSERT || !stepwise_pushing()
               ? analyze_push_direct(*this, m, info)
               : analyze_push_stepwise(*this, m, info);
}

Bitboard Position::freeze_squares_from_freezers(Color c) const {
    return freeze_squares_from_freezers(c, nullptr);
}

Bitboard Position::freeze_squares_from_freezers(Color c, const SimulatedMoveInfo* simulated) const {
    if (!var->freezePieceTypes)
        return Bitboard(0);

    Bitboard freezers;
    Bitboard targets;
    Bitboard occupied = byTypeBB[ALL_PIECES];
    if (simulated)
    {
        freezers = simulated->freezerOccupancy[~c];
        targets = simulated->colorOccupancy[c] & ~simulated->freezeImmuneOccupancy[c];
        occupied = simulated->occupiedAfterEffects;
    }
    else if (simulatedMove != MOVE_NONE)
    {
        if (var->freezeAttackedSquares)
        {
            SimulatedMoveInfo info = simulated_move_info(simulatedMove);
            return freeze_squares_from_freezers(c, &info);
        }
        if (simulatedFreezeCacheMove != simulatedMove || simulatedFreezeCacheState != st)
        {
            SimulatedMoveInfo simulatedMoveInfo = simulated_move_info(simulatedMove);
            simulatedFreezeCacheMove = simulatedMove;
            simulatedFreezeCacheState = st;
            simulatedFreezeCacheFreezers = simulatedMoveInfo.freezerOccupancy;
            for (Color color : {WHITE, BLACK})
                simulatedFreezeCacheTargets[color] = simulatedMoveInfo.colorOccupancy[color]
                                                   & ~simulatedMoveInfo.freezeImmuneOccupancy[color];
        }
        freezers = simulatedFreezeCacheFreezers[~c];
        targets = simulatedFreezeCacheTargets[c];
    }
    else
    {
        freezers = pieces(~c, var->freezePieceTypes);
        targets = pieces(c) & ~pieces(c, var->freezeImmunePieceTypes);
    }

    Bitboard frozen = 0;
    if (!var->freezeAttackedSquares)
    {
        while (freezers)
            frozen |= adjacent_squares(*this, pop_lsb(freezers), var->freezeDiagonals) & targets;
        return frozen;
    }

    SimulatedMoveInfoGuard simulatedView(*this);
    if (simulated)
        simulatedView.set(*simulated);
    while (freezers)
    {
        Square freezer = pop_lsb(freezers);
        PieceType pt = type_of(piece_at(freezer, occupied));
        Bitboard attackedTargets = targets;
        if (var->freezeSameType)
        {
            Bitboard sameType = 0;
            for (Bitboard candidates = targets; candidates; )
            {
                Square target = pop_lsb(candidates);
                if (type_of(piece_at(target, occupied)) == pt)
                    sameType |= target;
            }
            attackedTargets &= sameType;
        }
        frozen |= attacks_from(~c, pt, freezer, occupied) & attackedTargets;
        if ((var->twoStepPieceTypes | var->hookPieceTypes) & piece_set(pt))
        {
            Bitboard friendly = (simulated ? simulated->colorOccupancy[~c] : pieces(~c)) & occupied;
            auto freezeCaptures = [&](const detail::TwoLegPath& path) {
                frozen |= path.captures & attackedTargets;
                return false;
            };
            detail::TwoLegWalker::for_each_two_leg_path(*this, ~c, pt, freezer, occupied,
                                                        friendly, freezeCaptures);
        }
    }
    return frozen;
}

/// Position::do_move() makes a move, and saves all information necessary
/// to a StateInfo object. The move is assumed to be legal. Pseudo-legal
/// moves should be filtered out before this function is called.

inline void clear_dirty_piece(StateInfo* st) {
  st->dirtyPiece.dirty_num = 0;
  for (int i = 0; i < DIRTY_PIECE_MAX; ++i) {
      st->dirtyPiece.handPiece[i] = NO_PIECE;
  }
}

inline void clear_move_undo_state(StateInfo* st) {
  st->MoveUndoInfo::clear();
}

#ifndef NDEBUG
inline void assert_no_move_undo_payload(const StateInfo* st) {
  assert(st->MoveUndoInfo::empty());
}
#endif

void Position::apply_gravity(Key& k) {
  st->gravity.squares = board_size_bb(max_file(), max_rank());
  // Walls and holes are in pieces() but are never snapshotted below. Keep them
  // out of occupied so undo_move() cannot restore a stale entry onto a wall.
  // Dead squares stay in: self-destruct undo restores its victim through here.
  st->gravity.occupied = st->gravity.squares & pieces() & board_bb();
  st->gravity.orientationBB[0] = st->orientationBB[0];
  st->gravity.orientationBB[1] = st->orientationBB[1];

  Bitboard snapshotSquares = st->gravity.occupied;
  while (snapshotSquares)
  {
      Square sq = pop_lsb(snapshotSquares);
      Piece pc = piece_on(sq);
      if (pc != NO_PIECE)
          st->gravity.pieces[sq].set(pc, is_promoted(sq),
                                     is_promoted(sq) ? unpromoted_piece_on(sq) : NO_PIECE);
  }

  const Bitboard boardMask = board_bb();
  auto compact_segment = [&](const std::vector<Square>& segment, bool towardLow) {
      std::vector<Square> sources;
      for (Square sq : segment)
          if (piece_on(sq) != NO_PIECE)
              sources.push_back(sq);
      if (sources.empty())
          return;

      const int firstDestination = towardLow ? 0 : int(segment.size() - sources.size());
      for (int i = 0; i < int(sources.size()); ++i)
      {
          Square source = sources[i];
          Square destination = segment[firstDestination + i];
          if (source != destination)
          {
              Piece pc = piece_on(source);
              k ^= Zobrist::psq[pc][source] ^ Zobrist::psq[pc][destination];
              if (type_of(pc) == PAWN)
                  st->pawnKey ^= Zobrist::psq[pc][source] ^ Zobrist::psq[pc][destination];

              int oldRights = st->castlingRights;
              st->castlingRights &= ~(castlingRightsMask[source] | castlingRightsMask[destination]);
              if (st->castlingRights != oldRights)
                  k ^= Zobrist::castling[oldRights] ^ Zobrist::castling[st->castlingRights];
          }
      }

      for (Square source : sources)
          remove_piece(source);
      for (int i = 0; i < int(sources.size()); ++i)
      {
          Square source = sources[i];
          Square destination = segment[firstDestination + i];
          const PackedReversiblePiece& saved = st->gravity.pieces[source];
          put_piece(saved.piece(), destination, saved.promoted(), saved.unpromoted());
          if (is_oriented(type_of(saved.piece())))
          {
              int orientation = int(bool(st->gravity.orientationBB[0] & source))
                              | (int(bool(st->gravity.orientationBB[1] & source)) << 1);
              set_orientation(destination, orientation);
          }
      }
  };

  auto compact_lines = [&](bool vertical, bool towardLow) {
      int lineCount = vertical ? int(max_file()) + 1 : int(max_rank()) + 1;
      int lineLength = vertical ? int(max_rank()) + 1 : int(max_file()) + 1;
      for (int line = 0; line < lineCount; ++line)
      {
          std::vector<Square> segment;
          auto flush = [&]() {
              compact_segment(segment, towardLow);
              segment.clear();
          };
          for (int index = 0; index < lineLength; ++index)
          {
              Square sq = vertical ? make_square(File(line), Rank(index))
                                   : make_square(File(index), Rank(line));
              if (boardMask & sq)
                  segment.push_back(sq);
              else
                  flush();
          }
          flush();
      }
  };

  switch (gravity())
  {
  case GRAVITY_SOUTH: compact_lines(true, true); break;
  case GRAVITY_NORTH: compact_lines(true, false); break;
  case GRAVITY_WEST:  compact_lines(false, true); break;
  case GRAVITY_EAST:  compact_lines(false, false); break;
  case NO_GRAVITY: break;
  }
}

Bitboard Position::crush_ring_mask(int depth) const {
  Bitboard ring = 0;
  for (Rank r = RANK_1; r <= max_rank(); ++r)
      for (File f = FILE_A; f <= max_file(); ++f)
      {
          const int distance = std::min(std::min(int(f), int(max_file()) - int(f)),
                                        std::min(int(r), int(max_rank()) - int(r)));
          if (distance == depth)
              ring |= square_bb(make_square(f, r));
      }
  return ring;
}

bool Position::apply_crush(Key& k) {
  const int period = 2 * var->crushTurns;
  if (var->crushTurns <= 0 || gamePly <= 0 || gamePly % period != 0)
      return false;
  if (var->crushLimit > 0 && gamePly / period > var->crushLimit)
      return false;

  const int maxDepth = std::min(int(max_rank()), int(max_file())) / 2;
  Bitboard ring = Bitboard(0);
  int depth = 0;
  while (depth <= maxDepth)
  {
      ring = crush_ring_mask(depth);
      if (ring & ~st->wallSquares)
          break;
      ++depth;
  }
  if (depth > maxDepth)
      return false;

  bool changed = false;
  while (ring)
  {
      Square sq = pop_lsb(ring);
      if (st->wallSquares & sq)
          continue;
      if (gating())
      {
          st->gatesBB[WHITE] &= ~square_bb(sq);
          st->gatesBB[BLACK] &= ~square_bb(sq);
      }
      if (st->deadSquares & sq)
      {
          st->deadSquares &= ~sq;
          k ^= Zobrist::dead[sq];
      }
      if (st->holeSquares & sq)
      {
          st->holeSquares &= ~sq;
          k ^= Zobrist::hole[sq];
      }
      Piece pc = piece_on(sq);
      if (pc != NO_PIECE)
      {
          assert(st->crushedCount < MoveUndoInfo::MAX_CRUSH_PIECES);
          st->crushedPieceSquares[st->crushedCount] = sq;
          st->crushedPieceStates[st->crushedCount].set(pc, is_promoted(sq), unpromoted_piece_on(sq));
          st->crushedPieceOrientations[st->crushedCount] = uint8_t(orientation_on(sq));
          ++st->crushedCount;
          remove_piece(sq);
          k ^= Zobrist::psq[pc][sq];
          st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]];
          if (type_of(pc) == PAWN)
              st->pawnKey ^= Zobrist::psq[pc][sq];
          else
              st->nonPawnMaterial[color_of(pc)] -= PieceValue[MG][pc];
          if (st->castlingRights && castlingRightsMask[sq])
          {
              k ^= Zobrist::castling[st->castlingRights];
              st->castlingRights &= ~castlingRightsMask[sq];
              k ^= Zobrist::castling[st->castlingRights];
          }
      }
      if (st->epSquares & sq)
      {
          st->epSquares &= ~square_bb(sq);
          k ^= Zobrist::enpassant[sq];
      }
      st->wallSquares |= sq;
      byTypeBB[ALL_PIECES] |= sq;
      k ^= Zobrist::wall[sq];
      changed = true;
  }
  if (changed)
      st->rule50 = 0;
  return changed;
}

CaptureTransferTarget Position::capture_transfer_target(Piece transferPiece, bool suppressedCaptureTransfer) const {
    if (transferPiece == NO_PIECE || suppressedCaptureTransfer || !captures_to_hand())
        return {};
    if (!(capture_to_hand_types() & type_of(transferPiece)))
        return {};

    if (capture_type() == HAND)
    {
        return {transferPiece,
                pieceCountInHand[color_of(transferPiece)][type_of(transferPiece)],
                false,
                true};
    }

    if (capture_type() == PRISON)
    {
        return {~transferPiece,
                pieceCountInPrison[color_of(transferPiece)][type_of(transferPiece)],
                true,
                true};
    }

    return {};
}

bool Position::add_capture_transfer(StateInfo* state, Piece transferPiece, Key* k) {
    CaptureTransferTarget target = capture_transfer_target(transferPiece, state->suppressedCaptureTransfer);
    if (!target.valid)
        return false;

    if (target.prison)
        add_to_prison(target.hashedPiece);
    else
        add_to_hand(target.hashedPiece);
    if (k)
    {
        if (target.prison)
            xor_in_prison_count(*k, target.hashedPiece, target.oldCount, target.oldCount + 1,
                                state ? &state->reserveKey : nullptr);
        // add_to_hand() ignores freeDrops, so the count does not change and
        // the key must not either (upstream #1091); the drop path already
        // gates the same way.
        else if (!variant()->freeDrops)
            xor_in_hand_count(*k, target.hashedPiece, target.oldCount, target.oldCount + 1,
                              state ? &state->reserveKey : nullptr);
    }
    return true;
}

bool Position::undo_capture_transfer(StateInfo* state, Piece transferPiece, Key* k) {
    CaptureTransferTarget target = capture_transfer_target(transferPiece, state->suppressedCaptureTransfer);
    if (!target.valid)
        return false;

    if (target.prison)
        remove_from_prison(target.hashedPiece);
    else
        remove_from_hand(target.hashedPiece);
    if (k)
    {
        if (target.prison)
            xor_in_prison_count(*k, target.hashedPiece, target.oldCount, target.oldCount - 1);
        else if (!variant()->freeDrops)
            xor_in_hand_count(*k, target.hashedPiece, target.oldCount, target.oldCount - 1);
    }
    return true;
}

bool Position::simulate_capture_transfer(Key& k, Piece transferPiece, bool suppressedCaptureTransfer) const {
    CaptureTransferTarget target = capture_transfer_target(transferPiece, suppressedCaptureTransfer);
    if (!target.valid)
        return false;

    if (target.prison)
        xor_in_prison_count(k, target.hashedPiece, target.oldCount, target.oldCount + 1);
    else if (!variant()->freeDrops)
        xor_in_hand_count(k, target.hashedPiece, target.oldCount, target.oldCount + 1);
    return true;
}

void Position::apply_drop_hash_delta(Key& k, Move m, Piece pc, Color dropColor, PieceType exchanged,
                                     Key* reserveKey) const {
    Piece pc_hand = make_piece(dropColor, in_hand_piece_type(m));
    k ^= Zobrist::psq[pc][to_sq(m)];
    if (paired_drop(m))
    {
        Square to2 = secondary_drop_square(m);
        k ^= Zobrist::psq[pc][to2];
        if (!variant()->freeDrops && !variant()->payPointsToDrop)
        {
            int n = pieceCountInHand[color_of(pc_hand)][type_of(pc_hand)];
            xor_in_hand_count(k, pc_hand, n - 2, n, reserveKey);
        }
    }
    else if (exchanged == NO_PIECE_TYPE)
    {
        if (!variant()->freeDrops && !variant()->payPointsToDrop)
        {
            int n = pieceCountInHand[color_of(pc_hand)][type_of(pc_hand)];
            xor_in_hand_count(k, pc_hand, n - 1, n, reserveKey);
        }
    }
    else
    {
        Color exchangeColor = ~sideToMove;
        Piece exchangedPiece = make_piece(exchangeColor, exchanged);

        // Exchange drop mutates one hand bucket and two prison buckets.
        int handOld = pieceCountInHand[exchangeColor][exchanged];
        int handNew = handOld + 1;
        xor_in_hand_count(k, exchangedPiece, handOld, handNew, reserveKey);

        int prisonOldEx = pieceCountInPrison[sideToMove][exchanged];
        int prisonNewEx = prisonOldEx - 1;
        xor_in_prison_count(k, exchangedPiece, prisonOldEx, prisonNewEx, reserveKey);

        int prisonOldDrop = pieceCountInPrison[~dropColor][type_of(pc_hand)];
        int prisonNewDrop = prisonOldDrop - 1;
        xor_in_prison_count(k, pc_hand, prisonOldDrop, prisonNewDrop, reserveKey);
    }
}

void Position::add_capture_points(StateInfo* state, Color us, Piece captured) const {
    int points = var->piecePoints[type_of(captured)];
    switch (points_rule_captures()) {
        case POINTS_US:
            state->pointsCount[us] += points;
            break;
        case POINTS_THEM:
            state->pointsCount[~us] += points;
            break;
        case POINTS_OWNER:
            state->pointsCount[color_of(captured)] += points;
            break;
        case POINTS_NON_OWNER:
            state->pointsCount[~color_of(captured)] += points;
            break;
        default:
            break;
    }
}

void Position::do_move(Move m, StateInfo& newSt, bool countNode) {

  assert(is_ok(m));
  assert(&newSt != st);

  const bool openingSelfRemoval = in_opening_self_removal_phase()
                               && is_opening_self_removal_move(m);
  const bool passMove = is_pass(m);

#ifndef NO_THREADS
  if (countNode && thisThread)
      thisThread->nodes.fetch_add(1, std::memory_order_relaxed);
#endif
  Key k = st->key ^ Zobrist::side;

  // Copy some fields of the old state to our new StateInfo object except the
  // ones which are going to be recalculated from scratch anyway and then switch
  // our state pointer to point to the new (ready to be updated) state.
  static_cast<StateInfoCopied&>(newSt) = static_cast<const StateInfoCopied&>(*st);
  const bool previousClaimPass = st->pendingClaimPass;
  newSt.previous = st;
  st = &newSt;
  st->extinctionSeen[WHITE] = newSt.previous->extinctionSeen[WHITE];
  st->extinctionSeen[BLACK] = newSt.previous->extinctionSeen[BLACK];
  st->pendingClaimPass = false;
  st->move = m;
  clear_move_undo_state(st);
  // Mandatory multimove pass plies should not advance the halfmove clock.
  const bool currentMultimovePass = passMove && multimove_pass(gamePly);
  const bool currentClaimPass = passMove && previousClaimPass;

  // Increment ply counters. In particular, rule50 will be reset to zero later on
  // in case of a capture or a pawn move.
  const int oldGamePly = gamePly;
  ++gamePly;
  if (var->crushTurns > 0)
  {
      xor_crush_phase(k, oldGamePly, var->crushTurns, var->crushLimit);
      xor_crush_phase(k, gamePly, var->crushTurns, var->crushLimit);
  }
  if (!currentMultimovePass && !currentClaimPass)
      ++st->rule50;
  ++st->pliesFromNull;
  if (st->countingLimit)
      ++st->countingPly;

  Color us = sideToMove;
  Color them = ~us;
  bool dropMove = is_drop_move(m);
  Square from = from_sq(m);
  Square to = to_sq(m);
  Piece pc = moved_piece(m);
  detail::TwoLegPath twoLegInfo;
  if (is_two_leg(m))
  {
      twoLegInfo = resolve_two_leg_move(m);
      assert(twoLegInfo.valid);
  }

  // Used by NNUE
  st->accumulator.computed[WHITE] = false;
  st->accumulator.computed[BLACK] = false;
  st->nnueRefreshNeeded = false;
  clear_dirty_piece(st);
  auto& dp = st->dirtyPiece;
  dp.dirty_num = 1;
  init_dirty_piece_entry(dp, 0, pc, from, to, NO_PIECE, 0);

  Color dropColor = dropMove ? drop_hand_color(us, in_hand_piece_type(m)) : us;
  PieceType movedType = type_of(pc);
  PieceType movedMoveType = effective_piece_type(movedType);
  const PieceInfo* pi = movedMoveType != NO_PIECE_TYPE ? pieceMap.get(movedMoveType) : nullptr;
  Piece captured = is_two_leg(m)
                 ? (twoLegInfo.captures_to(from) ? piece_on(to)
                    : twoLegInfo.captures_via() ? piece_on(twoLegInfo.via) : NO_PIECE)
                 : captured_piece(m);
  if (is_stack_move(m))
      captured = NO_PIECE;
  if (var->laserGame && from == to)
      captured = NO_PIECE;
  Piece castlingRook = NO_PIECE;
  if (type_of(m) == CASTLING)
  {
      castlingRook = captured;
      if (castlingRook == NO_PIECE)
          castlingRook = piece_on(to);
      captured = NO_PIECE;
  }
  const bool castlingKingSide = type_of(m) == CASTLING && to > from;
  const Piece capturedBeforeStepwisePush = captured;
  PushInfo pushInfo;
  bool pushMove = false;
  bool stepwisePush = false;
  Square pushSquares[MAX_PUSH_SNAPSHOT];
  PushTempPiece pushFinalLine[MAX_PUSH_SNAPSHOT];
  PushTempPiece pushTransfers[MAX_PUSH_SNAPSHOT];
  int pushLineCount = 0;
  int pushTransferCount = 0;
  bool recomputeDerivedState = false;
  Bitboard opponentEjectionLocks = 0;

  if (var->hasPushing && stepwise_pushing() && type_of(m) == NORMAL)
  {
      pushMove = analyze_push_stepwise(*this, m, pushInfo, pushSquares, &pushLineCount, pushFinalLine, pushTransfers, &pushTransferCount);
      stepwisePush = pushMove && pushInfo.distance > 1;
  }
  else if (var->hasPushing)
  {
      pushMove = analyze_push(m, pushInfo);
  }

  if (edge_insert_opponent_ejection_lock() && is_insert_move(m) && pushMove && pushInfo.ejects)
  {
      if (stepwisePush)
      {
          for (int i = 0; i < pushTransferCount; ++i)
              if (pushTransfers[i].piece != NO_PIECE && color_of(pushTransfers[i].piece) == them)
                  opponentEjectionLocks |= edge_insert_lock_entries(them, pushTransfers[i].origin);
      }
      else
      {
          Piece ejected = piece_on(pushInfo.tail);
          if (ejected != NO_PIECE && color_of(ejected) == them)
              opponentEjectionLocks |= edge_insert_lock_entries(them, pushInfo.tail);
      }
  }

  if (edge_insert_opponent_ejection_lock())
  {
      xor_edge_insert_locks(k, us, st->edgeInsertLocks[us]);
      xor_edge_insert_locks(k, them, st->edgeInsertLocks[them]);
      st->edgeInsertLocks[us] = Bitboard(0);
      st->edgeInsertLocks[them] = opponentEjectionLocks;
      xor_edge_insert_locks(k, them, st->edgeInsertLocks[them]);
  }

  if (pushMove)
      captured = (!stepwisePush && pushInfo.captures) ? piece_on(pushInfo.tail) : NO_PIECE;

  const bool blastOnCaptureMove = !is_stack_move(m) && blast_on_capture(pc, captured);
  int pushRightsMask = 0;
  int pullRightsMask = 0;
  bool rifleShot = rifle_capture(m) && captured != NO_PIECE && type_of(m) != CASTLING;
  bool cloneMove = is_clone_move(m);
  bool pullMove = is_pull_move(m);
  bool swapMove = is_swap_move(m);
  bool stackMove = is_stack_move(m);
  bool unstackMove = is_unstack_move(m);
  bool capturedDeadSquare = !dropMove && from != to && bool(st->deadSquares & to);
  PieceType exchanged = exchange_piece(m);
  Square jumpCapsq = SQ_NONE;
  Bitboard locust_all_mask = 0;
  if (!dropMove && pi && pi->has_universal_hopper())
  {
      Bitboard occupied = byTypeBB[ALL_PIECES];
      if (const SpellContext* spellCtx = current_spell_context();
          spellCtx && color_of(piece_on(from)) == sideToMove)
          occupied &= ~spellCtx->jumpRemoved;
      HopperMoveDetails details = resolve_hopper_move_details(from, to, occupied);
      jumpCapsq = details.primaryCaptureSq;
      locust_all_mask = details.locustAllMask;
  }

  Square moverSq = rifleShot ? from : to;
  auto set_castling_right_hashed = [&](Color c, Square sq) {
      int oldRights = st->castlingRights;
      set_castling_right(c, sq, true);
      if (st->castlingRights != oldRights)
          k ^= Zobrist::castling[oldRights] ^ Zobrist::castling[st->castlingRights];
  };
  auto grant_promoted_castling_rights = [&](Piece promotion, Square sq) {
      if (!var->castlingPromotedPiece || rank_of(sq) != castling_rank(us))
          return;

      if (type_of(promotion) == castling_king_piece(us) && file_of(sq) == castling_king_file())
      {
          st->castlingKingSquare[us] = sq;
          Bitboard castlingRooks =   pieces(us)
                                   & rank_bb(castling_rank(us))
                                   & (file_bb(FILE_A) | file_bb(max_file()));
          while (castlingRooks)
          {
              Square s = pop_lsb(castlingRooks);
              if (castling_rook_pieces(us) & type_of(piece_on(s)))
                  set_castling_right_hashed(us, s);
          }
      }
      else if (castling_rook_pieces(us) & type_of(promotion))
      {
          if (   (file_of(sq) == FILE_A || file_of(sq) == max_file())
              && piece_on(make_square(castling_king_file(), castling_rank(us))) == make_piece(us, castling_king_piece(us)))
          {
              st->castlingKingSquare[us] = make_square(castling_king_file(), castling_rank(us));
              set_castling_right_hashed(us, sq);
          }
      }
  };
  bool twoLeg = is_two_leg(m);
  if (twoLeg)
  {
      Square via = twoLegInfo.via;
      if (twoLegInfo.captures_via())
          st->extraCaptured.set(piece_on(via), is_promoted(via), unpromoted_piece_on(via), via);

      captured = twoLegInfo.captures_to(from) ? piece_on(to) : NO_PIECE;
  }

  Square capturedSq = captured ? (pushMove && !stepwisePush ? pushInfo.tail
                                  : twoLeg ? twoLegInfo.primary_capture(from) : capture_square(m))
                               : SQ_NONE;
  if (captured)
  {
      st->captured.set(captured, is_promoted(capturedSq), unpromoted_piece_on(capturedSq), capturedSq);
  }
  else
  {
      st->captured.clear();
  }
  if (type_of(m) == EN_PASSANT && potions_enabled() && (pieces(them) & to))
      st->extraCaptured.set(piece_on(to), is_promoted(to), unpromoted_piece_on(to), to);
  st->push.didPush = pushMove;
  st->didPull = pullMove;
  st->push.stepwise = stepwisePush;
  st->push.tailSquare = pushMove ? pushInfo.tail : SQ_NONE;
  st->push.stepF = pushMove ? pushInfo.stepF : 0;
  st->push.stepR = pushMove ? pushInfo.stepR : 0;
  st->push.count = pushMove ? pushInfo.count : 0;
  st->push.ejected = pushMove && pushInfo.ejects;
  st->push.blockedCapture = pushMove && pushInfo.captures && !pushInfo.ejects;
  st->pass = passMove && !openingSelfRemoval;
  // Track one pass separately from two: the next pass is terminal after one,
  // while two consecutive passes already end the game.
  if (var->doublePassEndsGame && !wall_or_move())
  {
      int oldPassState = pass_state(st->previous);
      int newPassState = pass_state(st);
      if (oldPassState != newPassState)
      {
          if (oldPassState)
              k ^= Zobrist::passState[oldPassState];
          if (newPassState)
              k ^= Zobrist::passState[newPassState];
      }
  }
  st->claimedSquares = 0;
  st->dropHandColor = COLOR_NB;
  st->suppressedCaptureTransfer = false;

  if (pullMove)
  {
      Square pullFrom = pull_square(m);
      Piece pulled = piece_on(pullFrom);
      st->pulled.set(pulled, pulled != NO_PIECE && is_promoted(pullFrom),
                     pulled != NO_PIECE ? unpromoted_piece_on(pullFrom) : NO_PIECE, pullFrom);
  }

  PotionContext potCtx = setup_potion_context(m, us);
  assert(potCtx.valid);

  bool pureWallMove = is_gating(m) && potCtx.potion == Variant::POTION_TYPE_NB
                   && walling(us) && wall_or_move() && from == to;

  if (to == from)
  {
      assert((is_promotion_move(m) && sittuyin_promotion()) || passMove || is_laser_fire(m) || is_self_destruct(m) || is_two_leg(m) || openingSelfRemoval || pureWallMove || is_gating(m));
      captured = NO_PIECE;
  }

  const Piece secondaryCaptured = is_two_leg(m) ? st->extraCaptured.piece.piece : NO_PIECE;
  const bool directCapture = captured != NO_PIECE || secondaryCaptured != NO_PIECE;
  const bool declinedPromotion = var->promotionDeclineRule && !dropMove
                              && !is_any_promotion(m) && from != SQ_NONE
                              && move_promotion_status(pc, from, to, directCapture).allowed;
  // Effects defined for one captured piece use the destination victim when
  // present, otherwise the two-leg via victim.
  const Piece effectCaptured = captured != NO_PIECE ? captured : secondaryCaptured;

  ScopedSpellContext spellScope(potCtx.freezeExtra, potCtx.jumpRemoved);

  assert(pureWallMove || passMove || color_of(pc) == dropColor);
  assert(captured == NO_PIECE
         || (type_of(m) == CASTLING
                 ? color_of(captured) == us
                 : (color_of(captured) == them
                    || (((self_capture(type_of(pc))
                          || (anti_royal_self_capture_only()
                              && (anti_royal_types() & piece_set(type_of(pc)))))
                         && color_of(captured) == us))
                    || (pushMove && color_of(captured) == us)
                    || (stackMove && color_of(captured) == us))));
  assert(type_of(captured) != KING || allow_checks() || !checking_permitted());

  auto trigger_matches = [](ColorChangeTrigger trigger, bool isCapture) {
      switch (trigger)
      {
      case ColorChangeTrigger::NEVER:
          return false;
      case ColorChangeTrigger::ON_CAPTURE:
          return isCapture;
      case ColorChangeTrigger::ON_NON_CAPTURE:
          return !isCapture;
      case ColorChangeTrigger::ALWAYS:
          return true;
      }
      return false;
  };

  if (type_of(m) == CASTLING)
  {
      assert(type_of(pc) != NO_PIECE_TYPE);
      assert(castling_rook_pieces(us) & type_of(castlingRook));

      Square rfrom, rto;
      do_castling<true>(us, from, to, rfrom, rto);

      k ^= Zobrist::psq[castlingRook][rfrom] ^ Zobrist::psq[castlingRook][rto];

      if (commit_gates() && st->removedCastlingGatingType > NO_PIECE_TYPE)
      {
          xor_committed_gate(k, us, file_of(rfrom), st->removedCastlingGatingType);
          Piece dropped = make_piece(us, st->removedCastlingGatingType);
          Square gateSq = make_square(file_of(rfrom), us == WHITE ? RANK_1 : max_rank());
          k ^= Zobrist::psq[dropped][gateSq];
          st->materialKey ^= Zobrist::psq[dropped][pieceCount[dropped] - 1];
          if (type_of(dropped) == PAWN)
              st->pawnKey ^= Zobrist::psq[dropped][gateSq];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][dropped];

          if (Eval::useNNUE)
          {
              append_dirty(st, dropped, SQ_NONE, gateSq);
          }
      }
  }

  st->suppressedCaptureTransfer = directCapture && !stepwisePush
                               && var->petrifyOnCaptureSuppressTransfer
                               && bool(var->petrifyOnCaptureTypes & type_of(pc));
  if (captured && !stepwisePush)
  {
      Square capsq = st->captured.square != SQ_NONE ? st->captured.square : to;
      if (jumpCapsq != SQ_NONE)
      {
          capsq = jumpCapsq;
      }

      if (type_of(m) == EN_PASSANT)
      {
          capsq = capture_square(to);
          st->captured.square = capsq;

          assert(st->epSquares & to);
          assert(var->enPassantRegion[us] & to);
          assert(piece_on(to) == NO_PIECE || (potions_enabled() && (pieces(them) & to)));
      }

      // If the captured piece is a pawn, update pawn hash key, otherwise
      // update non-pawn material.
      if (type_of(captured) == PAWN)
          st->pawnKey ^= Zobrist::psq[captured][capsq];
      else
          st->nonPawnMaterial[color_of(captured)] -= PieceValue[MG][captured];

      if (Eval::useNNUE)
      {
          if (rifleShot)
          {
              dp.dirty_num = 1;
              init_dirty_piece_entry(dp, 0, captured, capsq, SQ_NONE, NO_PIECE, 0);
          }
          else
          {
              dp.dirty_num = 2;  // 1 piece moved, 1 piece captured
              init_dirty_piece_entry(dp, 1, captured, capsq, SQ_NONE, NO_PIECE, 0);
          }
      }

      // Update board and piece lists
      bool capturedPromoted = is_promoted(capsq);
      Piece unpromotedCaptured = unpromoted_piece_on(capsq);
      remove_piece(capsq);

      if (type_of(m) == EN_PASSANT)
          board[capsq] = NO_PIECE;
      Piece transferPiece = reserve_transfer_piece(*this, us, captured, capturedPromoted, unpromotedCaptured,
                                                   drop_loop(), var->captureToHandSide,
                                                   main_promotion_pawn_type(color_of(captured)));
      const bool suppressRoyalTransfer = var->crushTurns > 0 && is_direct_royal_piece(captured);
      bool transferred = !stackMove && !suppressRoyalTransfer && add_capture_transfer(st, transferPiece, &k);
      if (Eval::useNNUE)
      {
          int captureDirtyIdx = rifleShot ? 0 : 1;
          if (transferred && capture_type() == HAND)
          {
              dp.handPiece[captureDirtyIdx] = transferPiece;
              dp.handCount[captureDirtyIdx] = pieceCountInHand[color_of(transferPiece)][type_of(transferPiece)];
          }
          else if (capture_type() != PRISON)
          {
              dp.handPiece[captureDirtyIdx] = NO_PIECE;
          }
      }

      // Points assignment logic
      if (points_counting() && !stackMove) {
          add_capture_points(st, us, captured);
      }

      // Update material hash key and prefetch access to materialTable
      k ^= Zobrist::psq[captured][capsq];
      // (captured piece count was decremented before this line; old count is pieceCount[captured] + 1)
      st->materialKey ^= Zobrist::psq[captured][pieceCount[captured]];
#ifndef NO_THREADS
      if (thisThread)
          prefetch(thisThread->materialTable[material_key(endgame_eval())]);
#endif
      // Reset rule 50 counter
      st->rule50 = 0;
  }

  // Extra victims beyond the primary capture (jumped en passant pawns,
  // two-leg via victims) share one removal pipeline: material and pawn
  // keys, NNUE dirties, board removal, hand/prison transfer, points,
  // position/material keys, and rule50. Capture-transfer suppression and
  // hand mapping flow through the same target computation as primaries.
  auto remove_extra_capture = [&](ReversiblePieceOnSquare& saved) {
      if (!saved)
          return;

      Piece victim = saved.piece.piece;
      Square sq = saved.square;

      if (type_of(victim) == PAWN)
          st->pawnKey ^= Zobrist::psq[victim][sq];
      else
          st->nonPawnMaterial[color_of(victim)] -= PieceValue[MG][victim];

      int dirtyIdx = Eval::useNNUE ? append_dirty(st, victim, sq, SQ_NONE) : -1;
      remove_piece(sq);
      board[sq] = NO_PIECE;

      Piece transferPiece = reserve_transfer_piece(*this, us, victim, saved.piece.promoted,
                                                   saved.piece.unpromoted, drop_loop(),
                                                   var->captureToHandSide, main_promotion_pawn_type(color_of(victim)));
      const bool suppressRoyalTransfer = var->crushTurns > 0 && is_direct_royal_piece(victim);
      bool transferred = !suppressRoyalTransfer && add_capture_transfer(st, transferPiece, &k);
      if (Eval::useNNUE && dirtyIdx >= 0 && transferred && capture_type() == HAND)
      {
          // Prison transfers do not touch NNUE hand features (the accumulator
          // encodes count_in_hand only); reading the hand bucket here would
          // yield a stale/zero count and a negative handCount - 1 index.
          dp.handPiece[dirtyIdx] = transferPiece;
          dp.handCount[dirtyIdx] = pieceCountInHand[color_of(transferPiece)][type_of(transferPiece)];
      }

      if (points_counting())
          add_capture_points(st, us, victim);

      k ^= Zobrist::psq[victim][sq];
      st->materialKey ^= Zobrist::psq[victim][pieceCount[victim]];
      st->rule50 = 0;
  };

  remove_extra_capture(st->extraCaptured);

  if (capturedDeadSquare)
  {
      st->deadSquares ^= to;
      byTypeBB[ALL_PIECES] ^= to;
      k ^= Zobrist::dead[to];
      st->rule50 = 0;
  }

  if (pushMove)
  {
      st->nnueRefreshNeeded = true;
      if (captured && stepwisePush)
      {
          st->captured.clear();
          captured = NO_PIECE;
      }

      if (stepwisePush)
      {
          recomputeDerivedState = true;
          st->push.snapshotCount = pushLineCount;
          st->push.transferCount = pushTransferCount;
          for (int i = 0; i < pushLineCount; ++i)
          {
              Square sq = pushSquares[i];
              st->push.snapshots[i].sq = sq;
              st->push.snapshots[i].piece = piece_on(sq);
              st->push.snapshots[i].promoted = (st->push.snapshots[i].piece != NO_PIECE && is_promoted(sq));
              st->push.snapshots[i].unpromoted = st->push.snapshots[i].promoted ? unpromoted_piece_on(sq) : NO_PIECE;
              st->push.snapshots[i].orientation = st->push.snapshots[i].piece != NO_PIECE
                                                && is_oriented(type_of(st->push.snapshots[i].piece))
                                                  ? orientation_on(sq) : 0;
              pushRightsMask |= castlingRightsMask[sq];
          }
          for (int i = 0; i < pushTransferCount; ++i)
          {
              st->push.transfers[i].piece = pushTransfers[i].piece;
              st->push.transfers[i].promoted = pushTransfers[i].promoted;
              st->push.transfers[i].unpromoted = pushTransfers[i].unpromoted;
          }

          for (int i = pushLineCount - 1; i >= 0; --i)
          {
              Piece original = st->push.snapshots[i].piece;
              if (original == NO_PIECE)
                  continue;

              Square finalSq = SQ_NONE;
              for (int j = 0; j < pushLineCount; ++j)
                  if (pushFinalLine[j].origin == pushSquares[i])
                  {
                      finalSq = pushSquares[j];
                      break;
                  }

              if (finalSq == SQ_NONE)
              {
                  k ^= Zobrist::psq[original][pushSquares[i]];
                  remove_piece(pushSquares[i]);
                  board[pushSquares[i]] = NO_PIECE;

                  st->materialKey ^= Zobrist::psq[original][pieceCount[original]];
                  if (type_of(original) == PAWN)
                      st->pawnKey ^= Zobrist::psq[original][pushSquares[i]];
                  else
                      st->nonPawnMaterial[color_of(original)] -= PieceValue[MG][original];
              }
              else if (finalSq != pushSquares[i])
              {
                  k ^= Zobrist::psq[original][pushSquares[i]] ^ Zobrist::psq[original][finalSq];
                  if (type_of(original) == PAWN)
                      st->pawnKey ^= Zobrist::psq[original][pushSquares[i]] ^ Zobrist::psq[original][finalSq];

                  move_piece(pushSquares[i], finalSq);
              }
          }

          for (int i = 0; i < pushTransferCount; ++i)
          {
              Piece transferred = st->push.transfers[i].piece;
              Piece transferPiece = reserve_transfer_piece(*this, us, transferred,
                                                           st->push.transfers[i].promoted,
                                                           st->push.transfers[i].unpromoted,
                                                           drop_loop(), var->captureToHandSide,
                                                           main_promotion_pawn_type(color_of(transferred)));
              add_capture_transfer(st, transferPiece, &k);

              if (points_counting())
              {
                  add_capture_points(st, us, transferred);
              }
          }

          if (pushTransferCount)
              st->rule50 = 0;
      }
      else
      {
          Square cur = pushInfo.tail;
          while (true)
          {
              pushRightsMask |= castlingRightsMask[cur];
              if (cur == to)
                  break;
              cur = retreat_square(*this, cur, pushInfo.stepF, pushInfo.stepR);
          }

          Square dest = pushInfo.tail;
          if (!pushInfo.ejects && !pushInfo.captures)
          {
#ifndef NDEBUG
              bool advanced = advance_square(*this, pushInfo.tail, pushInfo.stepF, pushInfo.stepR, dest);
              assert(advanced && "validated push missing destination");
#else
              advance_square(*this, pushInfo.tail, pushInfo.stepF, pushInfo.stepR, dest);
#endif
          }

          if (!(pushInfo.ejects && pushInfo.tail == to))
          {
              if (pushInfo.captures && !pushInfo.ejects)
              {
                  if (pushInfo.count > 1)
                  {
                      cur = retreat_square(*this, pushInfo.tail, pushInfo.stepF, pushInfo.stepR);
                      dest = pushInfo.tail;
                  }
                  else
                      cur = SQ_NONE;
              }
              else
              {
                  cur = pushInfo.ejects
                      ? retreat_square(*this, pushInfo.tail, pushInfo.stepF, pushInfo.stepR)
                      : pushInfo.tail;
              }

              while (cur != SQ_NONE)
              {
                  Piece pushed = piece_on(cur);
                  if (type_of(pushed) == PAWN)
                      st->pawnKey ^= Zobrist::psq[pushed][cur] ^ Zobrist::psq[pushed][dest];
                  k ^= Zobrist::psq[pushed][cur] ^ Zobrist::psq[pushed][dest];
                  move_piece(cur, dest);
                  if (cur == to)
                      break;
                  dest = cur;
                  cur = retreat_square(*this, cur, pushInfo.stepF, pushInfo.stepR);
              }
          }
      }
  }

  // Update hash key
  if (dropMove)
  {
      st->dropHandColor = dropColor;
      apply_drop_hash_delta(k, m, pc, dropColor, exchanged, &st->reserveKey);

      // Reset rule 50 counter for irreversible drops
      st->rule50 = 0;
  }
  else
  {
      if (!pureWallMove && !cloneMove && !pullMove && !rifleShot)
          k ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
      else if (pullMove)
      {
          Piece pulled = st->pulled.piece.piece;
          Square pullFrom = st->pulled.square;
          k ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
          if (pulled != NO_PIECE)
              k ^= Zobrist::psq[pulled][pullFrom] ^ Zobrist::psq[pulled][from];
          if (type_of(pc) == PAWN)
              st->pawnKey ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
          if (pulled != NO_PIECE && type_of(pulled) == PAWN)
              st->pawnKey ^= Zobrist::psq[pulled][pullFrom] ^ Zobrist::psq[pulled][from];
          pullRightsMask = castlingRightsMask[from] | castlingRightsMask[pullFrom];
      }

      // Reset rule 50 draw counter for irreversible moves
      // - irreversible pawn/piece promotions
      // - irreversible pawn moves
      if (   !pureWallMove
          && (   is_promotion_move(m)
          || ((type_of(m) == PIECE_PROMOTION || is_two_leg_promotion(m)) && !piece_demotion())
          || (    (var->nMoveRuleTypes.get(us) & piece_set(type_of(pc)))
              && !(PseudoMoves[0][us][type_of(pc)][to] & from))))
          st->rule50 = 0;
      if (is_self_destruct(m))
          st->rule50 = 0;
  }

  // Reset en passant squares
  while (st->epSquares)
      k ^= Zobrist::enpassant[pop_lsb(st->epSquares)];

  // Update castling rights if needed
  // Drop moves participate as well: INSERT pushes contribute pushRightsMask
  // (their `from` is only an adjacent direction marker, not a touched square),
  // and capture/exchange/swap drops landing on a rook's or king's home square
  // revoke through castlingRightsMask[to] (plain drops have empty masks).
  // A laser fire leaves every piece where it was, so firing from a rook's or
  // king's home square cannot forfeit castling. Rotations are always appended
  // to a real move, whose own squares carry the mask; a rotation of a piece in
  // place (e.g. a rook on a1) therefore never revokes a right.
  const bool inPlaceMove = is_laser_fire(m);
  if (!passMove && !pureWallMove && !inPlaceMove && st->castlingRights)
  {
      const int rightsMask = (rifleShot || is_insert_move(m)
                                       ? castlingRightsMask[to]
                                       : castlingRightsMask[to] | (is_ok(from) ? castlingRightsMask[from] : 0))
                          | (twoLeg && st->extraCaptured ? castlingRightsMask[st->extraCaptured.square] : 0)
                          | (jumpCapsq != SQ_NONE ? castlingRightsMask[jumpCapsq] : 0)
                          | pushRightsMask | pullRightsMask;
      if (rightsMask)
      {
          k ^= Zobrist::castling[st->castlingRights];
          st->castlingRights &= ~rightsMask;

          // Remove castling rights from opponent on the same side if oppositeCastling
          if ((var->oppositeCastling) && (type_of(m) == CASTLING))
          {
            st->castlingRights &= ~(~us & (castlingKingSide ? KING_SIDE : QUEEN_SIDE));
          }
          k ^= Zobrist::castling[st->castlingRights];
      }
  }

  // Flip enclosed pieces
  st->flippedPieces = 0;
  if (flip_enclosed_pieces() && !passMove)
  {
      // Find end of rows to be flipped
      if (flip_enclosed_pieces() == REVERSI)
      {
          Bitboard b = attacks_bb(us, QUEEN, to, ~pieces(~us)) & ~PseudoAttacks[us][KING][to] & pieces(us);
          while(b)
              st->flippedPieces |= between_bb(pop_lsb(b), to) ^ to;
      }
      else
      {
          assert((flip_enclosed_pieces() == ATAXX) || (flip_enclosed_pieces() == QUADWRANGLE));
          if ((flip_enclosed_pieces() == ATAXX) || (flip_enclosed_pieces() == QUADWRANGLE && (PseudoAttacks[us][KING][to] & pieces(us) || type_of(m) == NORMAL)))
          {
              st->flippedPieces = PseudoAttacks[us][KING][to] & pieces(~us);
          }
      }

      // Flip pieces
      Bitboard to_flip = st->flippedPieces;
      while(to_flip)
      {
          Square s = pop_lsb(to_flip);
          Piece flipped = piece_on(s);
          Piece resulting = ~flipped;

          // remove opponent's piece
          remove_piece(s);
          k ^= Zobrist::psq[flipped][s];
          st->materialKey ^= Zobrist::psq[flipped][pieceCount[flipped]];
          if (type_of(flipped) == PAWN)
              st->pawnKey ^= Zobrist::psq[flipped][s];
          else
              st->nonPawnMaterial[them] -= PieceValue[MG][flipped];

          // add our piece
          put_piece(resulting, s);
          k ^= Zobrist::psq[resulting][s];
          st->materialKey ^= Zobrist::psq[resulting][pieceCount[resulting]-1];
          if (type_of(resulting) == PAWN)
              st->pawnKey ^= Zobrist::psq[resulting][s];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][resulting];

          // A flip changes the occupant's color: castling rights tied to
          // the square are no longer valid for the original owner.
          if (st->castlingRights && castlingRightsMask[s])
          {
              k ^= Zobrist::castling[st->castlingRights];
              st->castlingRights &= ~castlingRightsMask[s];
              k ^= Zobrist::castling[st->castlingRights];
          }
      }
  }

  // Move the piece. The tricky Chess960 castling is handled earlier
  if (dropMove)
  {
      if (pay_points_to_drop())
      {
          st->pointsCount[us] -= var->piecePoints[type_of(pc)] * (paired_drop(m) ? 2 : 1);
          st->pointsCount[us] = non_negative_points(st->pointsCount[us]);
      }

      if (Eval::useNNUE)
      {
          // Add drop piece
          init_dirty_piece_entry(dp, 0, pc, SQ_NONE, to, make_piece(dropColor, in_hand_piece_type(m)), pieceCountInHand[dropColor][in_hand_piece_type(m)]);
          if (paired_drop(m))
          {
              dp.dirty_num = 2;
              init_dirty_piece_entry(dp, 1, pc, SQ_NONE, secondary_drop_square(m), make_piece(dropColor, in_hand_piece_type(m)), pieceCountInHand[dropColor][in_hand_piece_type(m)] - 1);
          }

          // Exchange drops also add a piece to the opponent's hand without any board
          // move to pair with it. DirtyPiece cannot represent that standalone hand
          // delta, so force a full NNUE refresh for correctness.
          if (exchanged != NO_PIECE_TYPE)
              st->nnueRefreshNeeded = true;
      }

      drop_piece(make_piece(dropColor, in_hand_piece_type(m)), pc, to, exchanged);
      if (paired_drop(m))
          drop_piece(make_piece(dropColor, in_hand_piece_type(m)), pc, secondary_drop_square(m), NO_PIECE_TYPE);
      st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]-1];
      if (paired_drop(m))
          st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]-2];
      if (type_of(pc) != PAWN)
          st->nonPawnMaterial[color_of(pc)] += PieceValue[MG][pc] * (paired_drop(m) ? 2 : 1);
      // Set castling rights for dropped king or rook
      // A borrowed opponent drop places an enemy piece and must not
      // grant castling rights to the dropping side.
      if (dropColor == us && castling_dropped_piece() && rank_of(to) == castling_rank(us))
      {
          if (type_of(pc) == castling_king_piece(us) && file_of(to) == castling_king_file())
          {
              st->castlingKingSquare[us] = to;
              Bitboard castling_rooks =  pieces(us)
                                       & rank_bb(castling_rank(us))
                                       & (file_bb(FILE_A) | file_bb(max_file()));
              while (castling_rooks)
              {
                  Square s = pop_lsb(castling_rooks);
                  if (castling_rook_pieces(us) & type_of(piece_on(s)))
                      set_castling_right_hashed(us, s);
              }
          }
          else if (castling_rook_pieces(us) & type_of(pc))
          {
              if (   (file_of(to) == FILE_A || file_of(to) == max_file())
                  && piece_on(make_square(castling_king_file(), castling_rank(us))) == make_piece(us, castling_king_piece(us)))
              {
                  st->castlingKingSquare[us] = make_square(castling_king_file(), castling_rank(us));
                  set_castling_right_hashed(us, to);
              }
          }
      }
      if (paired_drop(m))
      {
          Square to2 = secondary_drop_square(m);
          if (dropColor == us && castling_dropped_piece() && rank_of(to2) == castling_rank(us) && (castling_rook_pieces(us) & type_of(pc)))
          {
              if (   (file_of(to2) == FILE_A || file_of(to2) == max_file())
                  && piece_on(make_square(castling_king_file(), castling_rank(us))) == make_piece(us, castling_king_piece(us)))
              {
                  st->castlingKingSquare[us] = make_square(castling_king_file(), castling_rank(us));
                  set_castling_right_hashed(us, to2);
              }
          }
      }
  }
  else if (openingSelfRemoval)
  {
      st->dead.set(pc, is_promoted(from), unpromoted_piece_on(from));

      if (Eval::useNNUE)
      {
          init_dirty_piece_entry(dp, 0, pc, from, SQ_NONE, NO_PIECE, 0);
      }

      remove_piece(from);
      board[from] = NO_PIECE;
      k ^= Zobrist::psq[pc][from];
      st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]];
      if (type_of(pc) == PAWN)
          st->pawnKey ^= Zobrist::psq[pc][from];
      else
          st->nonPawnMaterial[us] -= PieceValue[MG][pc];
      st->rule50 = 0;
  }
  else if (type_of(m) != CASTLING)
  {
      if (Eval::useNNUE)
      {
          // Quiet igui (return-to-origin) without a via capture leaves the
          // board unchanged, so no NNUE refresh is needed. Capturing igui
          // must preserve the via-capture dirty entries appended above.
          if (pureWallMove || (twoLeg && from == to && !is_two_leg_promotion(m) && !st->extraCaptured))
          {
              dp.dirty_num = 0;
              init_dirty_piece_entry(dp, 0, NO_PIECE, SQ_NONE, SQ_NONE, NO_PIECE, 0);
          }
          else if (rifleShot)
              dp.dirty_num = std::min(dp.dirty_num, 1);
          else
          {
              init_dirty_piece_entry(dp, 0, pc, from, to, NO_PIECE, 0);
          }
      }

      if (is_self_destruct(m))
      {
          if (Eval::useNNUE)
              dp.to[0] = SQ_NONE;

          st->dead.set(pc, is_promoted(from), unpromoted_piece_on(from));

          remove_piece(from);
          board[from] = NO_PIECE;
          k ^= Zobrist::psq[pc][from];
          st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]];
          if (type_of(pc) == PAWN)
              st->pawnKey ^= Zobrist::psq[pc][from];
          else
              st->nonPawnMaterial[us] -= PieceValue[MG][pc];
      }
      else if (pureWallMove || is_laser_fire(m))
      {
          // Wall-only move: no mover piece is touched.
      }
      else if (cloneMove)
      {
          bool clonedPromoted = is_promoted(from);
          Piece clonedUnpromoted = clonedPromoted ? unpromoted_piece_on(from) : NO_PIECE;

          if (Eval::useNNUE)
          {
              init_dirty_piece_entry(dp, 0, pc, SQ_NONE, to, NO_PIECE, 0);
          }

          put_piece(pc, to, clonedPromoted, clonedUnpromoted);
          k ^= Zobrist::psq[pc][to];
          st->materialKey ^= Zobrist::psq[pc][pieceCount[pc] - 1];
          if (type_of(pc) == PAWN)
              st->pawnKey ^= Zobrist::psq[pc][to];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][pc];
      }
      else if (pullMove)
      {
          Piece pulled = st->pulled.piece.piece;
          Square pullFrom = st->pulled.square;

          if (Eval::useNNUE)
          {
              dp.dirty_num = 2;
              init_dirty_piece_entry(dp, 0, pc, from, to, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 1, pulled, pullFrom, from, NO_PIECE, 0);
          }

          move_piece(from, to);
          if (pulled != NO_PIECE)
              move_piece(pullFrom, from);
      }
      else if (swapMove)
      {
          Piece target = piece_on(to);
          if (Eval::useNNUE)
          {
              dp.dirty_num = 2;
              init_dirty_piece_entry(dp, 0, pc, from, to, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 1, piece_on(to), to, from, NO_PIECE, 0);
          }

          k ^= Zobrist::psq[target][to] ^ Zobrist::psq[target][from];
          if (type_of(target) == PAWN)
              st->pawnKey ^= Zobrist::psq[target][to] ^ Zobrist::psq[target][from];
          swap_piece(from, to);
          if (type_of(piece_on(from)) == PAWN || type_of(piece_on(to)) == PAWN)
              st->rule50 = 0;
      }
      else if (stackMove)
      {
          int orientation = orientation_on(to);
          Piece result = make_piece(us, var->combined_piece_type(type_of(pc), type_of(piece_on(to))));
          assert(result != NO_PIECE);
          st->stackBasePiece = pc;
          st->stackResultPiece = result;

          remove_piece(from);
          remove_piece(to);
          put_piece(result, to);
          if (is_oriented(type_of(result)))
              set_orientation(to, orientation);

          k ^= Zobrist::psq[result][to];
          st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]]
                           ^ Zobrist::psq[pc][pieceCount[pc] + 1]
                           ^ Zobrist::psq[result][pieceCount[result] - 1];
          if (type_of(pc) == PAWN)
              st->pawnKey ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
          if (type_of(result) == PAWN)
              st->pawnKey ^= Zobrist::psq[result][to];
          if (type_of(pc) != PAWN)
              st->nonPawnMaterial[us] -= 2 * PieceValue[MG][pc];
          if (type_of(result) != PAWN)
              st->nonPawnMaterial[us] += PieceValue[MG][result];
          if (Eval::useNNUE)
          {
              dp.dirty_num = 3;
              init_dirty_piece_entry(dp, 0, pc, from, SQ_NONE, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 1, pc, to, SQ_NONE, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 2, result, SQ_NONE, to, NO_PIECE, 0);
          }
          pc = result;
          st->rule50 = 0;
      }
      else if (unstackMove)
      {
          Piece result = pc;
          Piece base = make_piece(us, var->unstackedPieceType[type_of(result)]);
          int orientation = orientation_on(from);
          assert(base != NO_PIECE);
          st->stackBasePiece = base;
          st->stackResultPiece = result;

          remove_piece(from);
          put_piece(base, from);
          put_piece(base, to);
          if (is_oriented(type_of(base)))
          {
              set_orientation(from, orientation);
              set_orientation(to, orientation);
          }

          k ^= Zobrist::psq[result][to]
             ^ Zobrist::psq[base][from] ^ Zobrist::psq[base][to];
          st->materialKey ^= Zobrist::psq[result][pieceCount[result]]
                           ^ Zobrist::psq[base][pieceCount[base] - 2]
                           ^ Zobrist::psq[base][pieceCount[base] - 1];
          if (type_of(result) == PAWN)
              st->pawnKey ^= Zobrist::psq[result][from];
          if (type_of(base) == PAWN)
              st->pawnKey ^= Zobrist::psq[base][from] ^ Zobrist::psq[base][to];
          if (type_of(result) != PAWN)
              st->nonPawnMaterial[us] -= PieceValue[MG][result];
          if (type_of(base) != PAWN)
              st->nonPawnMaterial[us] += 2 * PieceValue[MG][base];
          if (Eval::useNNUE)
          {
              dp.dirty_num = 3;
              init_dirty_piece_entry(dp, 0, result, from, SQ_NONE, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 1, base, SQ_NONE, from, NO_PIECE, 0);
              init_dirty_piece_entry(dp, 2, base, SQ_NONE, to, NO_PIECE, 0);
          }
          pc = base;
          st->rule50 = 0;
      }
      else if (!rifleShot)
          // move_piece(from, from) is intentional for igui: the board is
          // unchanged, but the piece loses its not-moved state.
          move_piece(from, to);
  }

  // If the moving piece is a pawn do some special extra work
  if (type_of(pc) == PAWN && !stackMove && !unstackMove && !rifleShot)
  {
      st->rule50 = 0;
      if (is_any_promotion(m))
      {
          Piece promotion = make_piece(us, is_promotion_move(m) ? promotion_type(m) : promoted_piece_type(PAWN));
          Piece promotedHandPiece = make_piece(us, type_of(promotion));

          assert((promotion_zone(pc) & to) || sittuyin_promotion() || is_two_leg(m));
          assert(is_two_leg(m) || (type_of(promotion) >= KNIGHT && type_of(promotion) < KING));

          st->promotionPawn = piece_on(to);
          remove_piece(to);
          // Preserve exact source piece for variants with multiple promotion pawn types.
          put_piece(promotion, to, true, pc);
          if (is_oriented(type_of(promotion))
              && var->hasLaserPromotionOrientation[us][type_of(promotion)])
              set_orientation(to, var->laserPromotionOrientation[us][type_of(promotion)]);
          if (prison_pawn_promotion() && is_promotion_move(m)) {
              int addedN = add_to_prison(st->promotionPawn);
              int removedN = remove_from_prison(promotion);
              // Keep prison inventory hash in sync with promotion swap.
              xor_in_prison_count(k, st->promotionPawn, addedN - 1, addedN, &st->reserveKey);
              xor_in_prison_count(k, promotion, removedN + 1, removedN, &st->reserveKey);
          }

          int promoDirtyIdx = -1;
          if (Eval::useNNUE)
          {
              // Promoting pawn to SQ_NONE, promoted piece from SQ_NONE
              dp.to[0] = SQ_NONE;
              dp.handPiece[0] = NO_PIECE;
              promoDirtyIdx = append_dirty(st, promotion, SQ_NONE, to);
          }
          if (var->promotionConsumeInHand)
          {
              remove_from_hand(promotedHandPiece);
              int newN = pieceCountInHand[us][type_of(promotedHandPiece)];
              xor_in_hand_count(k, promotedHandPiece, newN + 1, newN, &st->reserveKey);
              st->consumedPromotionHandPiece = promotedHandPiece;
              if (Eval::useNNUE && promoDirtyIdx >= 0)
              {
                  dp.handPiece[promoDirtyIdx] = promotedHandPiece;
                  dp.handCount[promoDirtyIdx] = newN;
              }
          }

          // Update hash keys
          k ^= Zobrist::psq[pc][to] ^ Zobrist::psq[promotion][to];
          st->pawnKey ^= Zobrist::psq[pc][to];
          if (type_of(promotion) == PAWN)
              st->pawnKey ^= Zobrist::psq[promotion][to];
          st->materialKey ^=  Zobrist::psq[promotion][pieceCount[promotion]-1]
                            ^ Zobrist::psq[pc][pieceCount[pc]];

      // Update material
      if (type_of(promotion) != PAWN)
          st->nonPawnMaterial[us] += PieceValue[MG][promotion];

      grant_promoted_castling_rights(promotion, to);
  }

      // Set en passant square(s) if the moved pawn can be captured
      else if (!dropMove)
      {
          Square step1 = pawn_step(from, us, 1);
          Square step2 = pawn_step(from, us, 2);
          Square step3 = pawn_step(from, us, 3);

          auto maybe_add_ep = [&](Square epSq) {
              if (   epSq != SQ_NONE
                  && !(st->holeSquares & epSq)
                  && (var->enPassantRegion[them] & epSq)
                  && (((topology_wraps() ? attacks_from(us, PAWN, epSq) : pawn_attacks_bb(us, epSq)) & pieces(them, PAWN))
                      || (var->enPassantTypes[them] & ~piece_set(PAWN)))
                  && (!var->fastAttacks
                      || (var->enPassantTypes[them] & ~piece_set(PAWN))
                      || !((pieces(WHITE) | pieces(BLACK)) & epSq)
                      || (potions_enabled() && (pieces(us) & epSq)))
                  && !(walling(us) && gating_square(m) == epSq))
              {
                  st->epSquares |= epSq;
                  k ^= Zobrist::enpassant[epSq];
              }
          };

          if (to == step2)
              maybe_add_ep(step1);
          else if (to == step3)
          {
              maybe_add_ep(step1);
              maybe_add_ep(step2);
          }
      }

      // Update pawn hash key (pull/clone mover already hashed above)
      if (!pullMove && !cloneMove)
      {
          st->pawnKey ^= (!dropMove ? Zobrist::psq[pc][from] : 0) ^ Zobrist::psq[pc][to];
          if (dropMove && paired_drop(m))
              st->pawnKey ^= Zobrist::psq[pc][secondary_drop_square(m)];
      }
  }
  else if (is_any_promotion(m))
  {
      Piece promotion = make_piece(us, is_promotion_move(m) ? promotion_type(m) : promoted_piece_type(type_of(pc)));
      Piece promotedHandPiece = make_piece(us, type_of(promotion));

      st->promotionPawn = piece_on(to);
      remove_piece(to);
      // Preserve exact source piece for variants with multiple promotion sources.
      put_piece(promotion, to, true, pc);
      if (is_oriented(type_of(promotion))
          && var->hasLaserPromotionOrientation[us][type_of(promotion)])
          set_orientation(to, var->laserPromotionOrientation[us][type_of(promotion)]);

      int promoDirtyIdx = -1;
      if (Eval::useNNUE)
      {
          // Promoting piece to SQ_NONE, promoted piece from SQ_NONE
          dp.to[0] = SQ_NONE;
          dp.handPiece[0] = NO_PIECE;
          promoDirtyIdx = append_dirty(st, promotion, SQ_NONE, to);
      }
      if (var->promotionConsumeInHand)
      {
          remove_from_hand(promotedHandPiece);
          int newN = pieceCountInHand[us][type_of(promotedHandPiece)];
          xor_in_hand_count(k, promotedHandPiece, newN + 1, newN, &st->reserveKey);
          st->consumedPromotionHandPiece = promotedHandPiece;
          if (Eval::useNNUE && promoDirtyIdx >= 0)
          {
              dp.handPiece[promoDirtyIdx] = promotedHandPiece;
              dp.handCount[promoDirtyIdx] = newN;
          }
      }

      // Update hash keys
      k ^= Zobrist::psq[pc][to] ^ Zobrist::psq[promotion][to];
      if (type_of(promotion) == PAWN)
          st->pawnKey ^= Zobrist::psq[promotion][to];
      st->materialKey ^=  Zobrist::psq[promotion][pieceCount[promotion]-1]
                        ^ Zobrist::psq[pc][pieceCount[pc]];

      // Update material
      st->nonPawnMaterial[us] += (type_of(promotion) != PAWN ? PieceValue[MG][promotion] : VALUE_ZERO)
                               - (type_of(pc) != PAWN ? PieceValue[MG][pc] : VALUE_ZERO);

      grant_promoted_castling_rights(promotion, to);
  }
  else if (type_of(m) == PIECE_DEMOTION)
  {
      // Demotion can be followed by a move morph. Preserve the original
      // promoted piece so undo restores it before reversing the morph.
      st->transforms.morphedFrom.set(pc, is_promoted(to), unpromoted_piece_on(to), to);
      Piece demotion = unpromoted_piece_on(to);

      remove_piece(to);
      put_piece(demotion, to);

      if (Eval::useNNUE)
      {
          // Demoting piece to SQ_NONE, demoted piece from SQ_NONE
          dp.to[0] = SQ_NONE;
          dp.handPiece[0] = NO_PIECE;
          append_dirty(st, demotion, SQ_NONE, to);
      }

      // Update hash keys
      k ^= Zobrist::psq[pc][to] ^ Zobrist::psq[demotion][to];
      st->materialKey ^=  Zobrist::psq[demotion][pieceCount[demotion]-1]
                        ^ Zobrist::psq[pc][pieceCount[pc]];

       // Update material
       // The demoted piece may be a PAWN (a promoted pawn unpromoted by
       // pieceDemotion): it joins pawnKey and never counts toward
       // nonPawnMaterial, mirroring the reference computation in set_state.
       if (type_of(demotion) == PAWN)
           st->pawnKey ^= Zobrist::psq[demotion][to];
       st->nonPawnMaterial[us] += (type_of(demotion) != PAWN ? PieceValue[MG][demotion] : VALUE_ZERO)
                                - (type_of(pc) != PAWN ? PieceValue[MG][pc] : VALUE_ZERO);
   }
   // Set en passant square(s) if the moved piece can be captured
   else if (   !dropMove
            && (((PseudoMoves[1][us][type_of(pc)][from] & ~PseudoMoves[0][us][type_of(pc)][from]) & to)
                || (   type_of(pc) != PAWN
                    && (var->enPassantTypes[us] & type_of(pc))
                    && (pawn_like_types(us) & type_of(pc))
                    && (to == pawn_step(from, us, 2) || to == pawn_step(from, us, 3)))))
   {
       assert(type_of(pc) != PAWN);
      bool pseudoExtended = bool((PseudoMoves[1][us][type_of(pc)][from]
                                & ~PseudoMoves[0][us][type_of(pc)][from]) & to);
      bool customPawnStep = !pseudoExtended
                         && (var->enPassantTypes[us] & type_of(pc))
                         && (pawn_like_types(us) & type_of(pc))
                         && (to == pawn_step(from, us, 2) || to == pawn_step(from, us, 3));
      if (customPawnStep)
      {
          Square step1 = pawn_step(from, us, 1);
          Square step2 = pawn_step(from, us, 2);
          st->epSquares = square_bb(step1);
          if (to == pawn_step(from, us, 3))
              st->epSquares |= step2;
          st->epSquares &= var->enPassantRegion[them];
      }
      else
          st->epSquares = between_bb(from, to) & var->enPassantRegion[them];
      st->epSquares &= ~st->holeSquares;
      if (st->epSquares)
      {
          switch (var->enPassantPassedSquares)
          {
          case EnPassantPassedSquares::ALL:
              break;
          case EnPassantPassedSquares::FIRST:
              st->epSquares = square_bb(us == WHITE ? lsb(st->epSquares) : msb(st->epSquares));
              break;
          case EnPassantPassedSquares::LAST:
              st->epSquares = square_bb(us == WHITE ? msb(st->epSquares) : lsb(st->epSquares));
              break;
          }
      }
      for (Bitboard b = st->epSquares; b; )
          k ^= Zobrist::enpassant[pop_lsb(b)];
  }

  // Benedict Morph: capturer changes type to the captured piece type.
  // Keep promotion moves unchanged to preserve current promotion undo semantics.
  auto apply_morph = [&](Square sq, PieceType targetType) {
      Piece cur = piece_on(sq);
      if (cur == NO_PIECE || type_of(cur) == targetType)
          return;

      Piece morphed = make_piece(color_of(cur), targetType);
      if (!st->transforms.morphedFrom)
      {
          st->transforms.morphedFrom.set(cur, is_promoted(sq), unpromoted_piece_on(sq), sq);
      }

      remove_piece(sq);
      put_piece(morphed, sq);

      k ^= Zobrist::psq[cur][sq] ^ Zobrist::psq[morphed][sq];
      st->materialKey ^= Zobrist::psq[cur][pieceCount[cur]]
                       ^ Zobrist::psq[morphed][pieceCount[morphed] - 1];
      if (type_of(cur) == PAWN)
          st->pawnKey ^= Zobrist::psq[cur][sq];
      if (type_of(morphed) == PAWN)
          st->pawnKey ^= Zobrist::psq[morphed][sq];
      if (type_of(cur) != PAWN)
          st->nonPawnMaterial[us] -= PieceValue[MG][cur];
      if (type_of(morphed) != PAWN)
          st->nonPawnMaterial[us] += PieceValue[MG][morphed];

      if (Eval::useNNUE)
      {
          append_dirty(st, cur, sq, SQ_NONE);
          append_dirty(st, morphed, SQ_NONE, sq);
      }
  };

  if (   capture_morph()
      && directCapture
      && !stackMove
      && !dropMove
      && type_of(m) != CASTLING
      && !is_any_promotion(m)
      && !passMove)
  {
      Piece cur = piece_on(moverSq);
      if (cur != NO_PIECE && !(rex_exclusive_morph() && type_of(cur) == KING))
      {
          apply_morph(moverSq, type_of(effectCaptured));
      }
  }

  if (   !dropMove
      && type_of(m) != CASTLING
      && !is_any_promotion(m)
      && !passMove)
  {
      Piece cur = piece_on(moverSq);
      PieceType moveMorphType = cur == NO_PIECE ? NO_PIECE_TYPE : var->moveMorphPieceType[type_of(cur)];
      if (moveMorphType != NO_PIECE_TYPE)
          apply_morph(moverSq, moveMorphType);
  }
  // Add gating piece. Laser rotations use the same physical payload but never
  // replace a board piece.
  if (!var->laserGame && is_gating(m) && gating_type(m) != NO_PIECE_TYPE)
  {
      Square gate = gating_square(m);
      PieceType gateType = gating_type(m);
      Piece gating_piece = make_piece(us, gateType);

      if (potCtx.potion != Variant::POTION_TYPE_NB)
      {
          int oldCount = pieceCountInHand[us][gating_type(m)];
          remove_from_hand(gating_piece);
          int newCount = pieceCountInHand[us][gating_type(m)];
          xor_in_hand_count(k, gating_piece, oldCount, newCount, &st->reserveKey);

          if (Eval::useNNUE)
              append_dirty(st, gating_piece, SQ_NONE, SQ_NONE, gating_piece, pieceCountInHand[us][gating_type(m)]);
      }
      else if (!rifleShot)
      {
          if (Eval::useNNUE)
              append_dirty(st, gating_piece, SQ_NONE, gate);

          put_piece(gating_piece, gate, st->replacedPromoted, st->replacedUnpromoted);
          if (gating_from_hand() && st->replacedPiece == NO_PIECE)
          {
              int oldCount = pieceCountInHand[us][gating_type(m)];
              remove_from_hand(gating_piece);
              int newCount = pieceCountInHand[us][gating_type(m)];
              xor_in_hand_count(k, gating_piece, oldCount, newCount, &st->reserveKey);
          }

          st->gatesBB[us] ^= gate;
          k ^= Zobrist::psq[gating_piece][gate];
          st->materialKey ^= Zobrist::psq[gating_piece][pieceCount[gating_piece] - 1];
          if (type_of(gating_piece) == PAWN)
              st->pawnKey ^= Zobrist::psq[gating_piece][gate];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][gating_piece];

          if (paired_drop(m))
          {
              Square gate2 = secondary_drop_square(m);
              if (Eval::useNNUE)
                  append_dirty(st, gating_piece, SQ_NONE, gate2, gating_piece, pieceCountInHand[us][gating_type(m)]);

              put_piece(gating_piece, gate2);
              if (gating_from_hand())
              {
                  int oldCount2 = pieceCountInHand[us][gating_type(m)];
                  remove_from_hand(gating_piece);
                  int newCount2 = pieceCountInHand[us][gating_type(m)];
                  xor_in_hand_count(k, gating_piece, oldCount2, newCount2, &st->reserveKey);
              }

              k ^= Zobrist::psq[gating_piece][gate2];
              st->materialKey ^= Zobrist::psq[gating_piece][pieceCount[gating_piece] - 1];
              // Same PAWN/non-pawn split as the primary gate above.
              if (type_of(gating_piece) == PAWN)
                  st->pawnKey ^= Zobrist::psq[gating_piece][gate2];
              else
                  st->nonPawnMaterial[us] += PieceValue[MG][gating_piece];
          }
      }
  }

  if (var->laserGame && is_gating(m))
  {
      Square rotate = rotation_square(m);
      Piece rotatePc = piece_on(rotate);
      if (rotatePc != NO_PIECE && is_oriented(type_of(rotatePc)))
      {
          bool promotionMove = is_promotion_move(m) || type_of(m) == PIECE_PROMOTION;
          int orientation = promotionMove && var->rotationDelta
                          ? (orientation_on(rotate) + var->rotationDelta)
                            % var->orientation_count(type_of(rotatePc))
                          : rotation_value(m);
          set_orientation(rotate, orientation);
      }
  }

  if (type_of(m) == PROMOTION_POTION && potCtx.potion != Variant::POTION_TYPE_NB)
  {
      PieceType potionPiece = potion_piece(potCtx.potion);
      if (potionPiece != NO_PIECE_TYPE)
      {
          Piece gating_piece = make_piece(us, potionPiece);
          int oldCount = pieceCountInHand[us][potionPiece];
          remove_from_hand(gating_piece);
          int newCount = pieceCountInHand[us][potionPiece];
          xor_in_hand_count(k, gating_piece, oldCount, newCount, &st->reserveKey);

          if (Eval::useNNUE)
              append_dirty(st, gating_piece, SQ_NONE, SQ_NONE, gating_piece, pieceCountInHand[us][potionPiece]);
      }
  }

  // Musketeer gating
  if(commit_gates() && !rifleShot){
      {
          Rank r = rank_of(from);
          if (us == WHITE && r == RANK_1 && has_committed_piece(WHITE, file_of(from))){
              st->removedGatingType = drop_committed_piece(WHITE, file_of(from));
              xor_committed_gate(k, WHITE, file_of(from), st->removedGatingType);
          } else if (us == BLACK && r == max_rank() && has_committed_piece(BLACK, file_of(from))){
              st->removedGatingType = drop_committed_piece(BLACK, file_of(from));
              xor_committed_gate(k, BLACK, file_of(from), st->removedGatingType);
          }
      }
      if (capturedBeforeStepwisePush) {
          // remove uncommitted musketeer piece if piece at the front row is captured
          Rank r = rank_of(to);
          if (r == RANK_1 && color_of(capturedBeforeStepwisePush) == WHITE){
              st->capturedGatingType = uncommit_piece(WHITE, file_of(to));
              xor_committed_gate(k, WHITE, file_of(to), st->capturedGatingType);
          } else if (r == max_rank() && color_of(capturedBeforeStepwisePush) == BLACK) {
              st->capturedGatingType = uncommit_piece(BLACK, file_of(to));
              xor_committed_gate(k, BLACK, file_of(to), st->capturedGatingType);
          }
      }

      if (st->removedGatingType > NO_PIECE_TYPE)
      {
          Piece dropped = make_piece(us, st->removedGatingType);
          Square gateSq = make_square(file_of(from), us == WHITE ? RANK_1 : max_rank());
          k ^= Zobrist::psq[dropped][gateSq];
          st->materialKey ^= Zobrist::psq[dropped][pieceCount[dropped] - 1];
          if (type_of(dropped) == PAWN)
              st->pawnKey ^= Zobrist::psq[dropped][gateSq];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][dropped];

          if (Eval::useNNUE)
          {
              append_dirty(st, dropped, SQ_NONE, gateSq);
          }
      }
  }
  // Remove gates
  if (gating())
  {
      if (is_ok(from) && (gates(us) & from))
          st->gatesBB[us] ^= from;
      if (type_of(m) == CASTLING && (gates(us) & to_sq(m)))
          st->gatesBB[us] ^= to_sq(m);
      if (gates(them) & to)
          st->gatesBB[them] ^= to;
      if (seirawan_gating() && count_in_hand(us, ALL_PIECES) == 0 && !captures_to_hand())
          st->gatesBB[us] = 0;
  }

  // Remove king leaping right when aimed by a rook
  if (cambodian_moves() && type_of(pc) == ROOK && count<KING>(them) == 1 && (square<KING>(them) & gates(them) & attacks_bb<ROOK>(to)))
      st->gatesBB[them] ^= square<KING>(them);

  //resolve blast and custodial capture. custodial capture is essentially blast with extra restrictions
  // A via-only two-leg capture leaves captured empty; fold the secondary
  // victim in so blast/petrify resolution is not silently skipped for it.
  // (Doubles combined with these effects are rejected in legal().)
  const bool secondaryCapture = twoLeg && bool(st->extraCaptured);
  const bool blastCapture = captured || secondaryCapture;
  const bool blastOnCapture = blastOnCaptureMove
                           || (secondaryCapture && !is_stack_move(m)
                               && blast_on_capture(pc, st->extraCaptured.piece.piece));
  if (
       (
         ( surround_capture_opposite() || surround_capture_intervene() || surround_capture_edge() ) ||
         ( blastCapture && (blastOnCapture || var->petrifyOnCaptureTypes) ) ||
         ( blast_on_move() && !blastCapture && !is_self_destruct(m) ) ||
         ( blast_on_self_destruct() && is_self_destruct(m) ) ||
         var->blastPassiveTypes ||
         ( remove_connect_n() > 0 ) ||
         var->trapRegion ||
         ( dropMove && (var->libertyCapture == LibertyAction::REMOVE
                     || var->libertySelfCapture == LibertyAction::REMOVE) ) ||
         ( pi && pi->has_universal_hopper() && jumpCapsq != SQ_NONE )
       )
       && !passMove
     )

  {
      Bitboard removal_mask = 0;
      Bitboard liberty_capture_removal = 0;
      Bitboard liberty_self_removal = 0;
      Bitboard blast_mask = 0;
      Bitboard connect_mask = 0;
      for (auto& saved : st->bycatchPieces)
          saved.clear();
      st->bycatchSquares = 0;
      st->blastPromotedSquares = 0;

      if ( ( blastCapture && (blastOnCapture || var->petrifyOnCaptureTypes) ) ||
           ( blast_on_move() && !blastCapture && !is_self_destruct(m) ) ||
           ( blast_on_self_destruct() && is_self_destruct(m) ) ) {

          // capture_square(m) is empty-aware and goes stale once the via
          // victim is removed above; prefer the stored squares instead.
          Square blastCenterSq = blast_on_capture_mover_center() ? moverSq
                                                                : captured ? st->captured.square
                                                                : secondaryCapture ? st->extraCaptured.square
                                                                : capture_square(m);
          blast_mask = (blastOnCapture || blast_on_move() || blast_on_self_destruct()) ? blast_squares(blastCapture ? blastCenterSq : to)
              : (var->petrifyOnCaptureTypes & type_of(pc) ? square_bb(moverSq) : Bitboard(0));
          if (blastCapture && blastOnCapture
              && piece_on(moverSq) != NO_PIECE
              && (blast_immune_types() & type_of(piece_on(moverSq))))
              blast_mask &= ~square_bb(moverSq);
          removal_mask |= blast_mask;
      };

      if (var->blastPassiveTypes) {
          Bitboard activeOccupied = pieces() & ~removal_mask;
          removal_mask |= passive_blast_removal_mask(passive_blast_burners(activeOccupied), activeOccupied);
      }

      //Use the same removal_mask variable; surround_capture only ORs.
      //A piece could be immune to blast but not immune to custodial.

      if ( surround_capture_opposite() || surround_capture_intervene() || surround_capture_edge() ) {
          removal_mask |= compute_surround_capture_mask(moverSq, pieces(us), pieces(~us), pieces());
      }

      if (dropMove && var->libertyCapture == LibertyAction::REMOVE)
      {
          liberty_capture_removal = compute_liberty_capture_mask(moverSq, us, pieces());
          removal_mask |= liberty_capture_removal;
      }

      if (dropMove && var->libertySelfCapture == LibertyAction::REMOVE)
      {
          Bitboard occupied = pieces() & ~liberty_capture_removal;
          bool hasLiberty;
          Bitboard group = compute_liberty_group(moverSq, pieces(us), occupied, hasLiberty);
          if (!hasLiberty)
          {
              removal_mask |= liberty_self_removal = group;
              st->libertySelfRemoved = group;
          }
      }

      if (pi && pi->has_universal_hopper() && jumpCapsq != SQ_NONE)
      {
          removal_mask |= locust_all_mask;
      }

      if (remove_connect_n() > 0)
      {
          std::vector<Bitboard> baseLines;
          if (remove_connect_n_by_type())
          {
              baseLines.resize(PIECE_TYPE_NB, 0);
              for (PieceSet ps = variant()->pieceTypes; ps; )
              {
                  PieceType pt = pop_lsb(ps);
                  baseLines[pt] = pieces(pt);
              }
          }
          else
          {
              baseLines.resize(COLOR_NB, 0);
              baseLines[WHITE] = pieces(WHITE);
              baseLines[BLACK] = pieces(BLACK);
          }
          Bitboard removalMask = compute_remove_connect_n_mask(baseLines, removal_mask, blast_mask, connect_mask);
          removal_mask |= removalMask;
      }

      if (var->trapRegion)
      {
          std::array<Bitboard, COLOR_NB> colorAfterEffects = {
              pieces(WHITE) & ~removal_mask,
              pieces(BLACK) & ~removal_mask
          };
          const Bitboard moverBit = square_bb(moverSq);
          const bool diesBeforeTrap = !capturedDeadSquare
                                    && directCapture
                                    && !stepwisePush
                                    && !stackMove
                                    && !dropMove
                                    && (death_on_capture_types() & piece_set(movedType));
          if (diesBeforeTrap)
          {
              colorAfterEffects[WHITE] &= ~moverBit;
              colorAfterEffects[BLACK] &= ~moverBit;
          }

          Bitboard blastPromotionMask = 0;
          if (blast_promotion())
          {
              Bitboard candidates = blast_mask & removal_mask & ~connect_mask;
              while (candidates)
              {
                  Square sq = pop_lsb(candidates);
                  Piece victim = piece_on(sq);
                  if (victim != NO_PIECE && promoted_piece_type(type_of(victim)) != NO_PIECE_TYPE)
                      blastPromotionMask |= square_bb(sq);
              }
          }

          const bool projectedCapture = (directCapture && !stackMove)
                                      || bool((removal_mask & ~blastPromotionMask)
                                              & (blast_pattern(moverSq) | moverBit));
          const bool projectedColorChange = trigger_matches(var->changingColorTrigger,
                                                             projectedCapture);
          colorAfterEffects[WHITE] |= blastPromotionMask & pieces(WHITE);
          colorAfterEffects[BLACK] |= blastPromotionMask & pieces(BLACK);
          Piece moverAfterEffects = piece_on(moverSq);
          PieceType moverAfterEffectsType = moverAfterEffects != NO_PIECE
                                          ? type_of(moverAfterEffects)
                                          : NO_PIECE_TYPE;
          if ((blastPromotionMask & moverBit) && moverAfterEffects != NO_PIECE)
          {
              PieceType promoted = promoted_piece_type(moverAfterEffectsType);
              if (promoted != NO_PIECE_TYPE)
                  moverAfterEffectsType = promoted;
          }
          if (!diesBeforeTrap
              && (!(removal_mask & moverBit) || (blastPromotionMask & moverBit))
              && projectedColorChange
              && moverAfterEffects != NO_PIECE
              && color_of(moverAfterEffects) == us
              && (var->changingColorPieceTypes & piece_set(moverAfterEffectsType)))
          {
              colorAfterEffects[us] &= ~moverBit;
              colorAfterEffects[them] |= moverBit;
          }

          Bitboard trapOccupied = pieces() & ~removal_mask;
          if (diesBeforeTrap)
              trapOccupied &= ~moverBit;
          trapOccupied |= blastPromotionMask;
          Bitboard trapMask = compute_trap_removal_mask(*this, var, colorAfterEffects,
                                                         trapOccupied);
          removal_mask |= trapMask;
          st->trapRemoved |= trapMask;
      }

      while (removal_mask)
      {
          Square bsq = pop_lsb(removal_mask);
          Piece bpc = piece_on(bsq);
          if (bpc == NO_PIECE) continue;
          Color bc = color_of(bpc);
          bool trapRemoval = st->trapRemoved & bsq;
          if (trapRemoval)
              st->rule50 = 0;

          if (blast_promotion() && !trapRemoval && (blast_mask & bsq) && !(connect_mask & bsq)) {
              PieceType promoted = promoted_piece_type(type_of(bpc));
              if (promoted != NO_PIECE_TYPE) {
                  Piece promotedPiece = make_piece(bc, promoted);
                  st->bycatchPieces[bsq].set(bpc, is_promoted(bsq), unpromoted_piece_on(bsq));
                  st->bycatchSquares |= bsq;
                  st->blastPromotedSquares |= bsq;

                  remove_piece(bsq);
                  put_piece(promotedPiece, bsq);

                  if (Eval::useNNUE) {
                      // The original piece leaves this square before the
                      // promoted one appears; mirror the other promotion and
                      // morph paths so the accumulator drops the old feature.
                      append_dirty(st, bpc, bsq, SQ_NONE);
                      append_dirty(st, promotedPiece, SQ_NONE, bsq);
                  }

                  k ^= Zobrist::psq[bpc][bsq] ^ Zobrist::psq[promotedPiece][bsq];
                  if (type_of(bpc) == PAWN)
                      st->pawnKey ^= Zobrist::psq[bpc][bsq];
                  if (type_of(promotedPiece) == PAWN)
                      st->pawnKey ^= Zobrist::psq[promotedPiece][bsq];
                  st->materialKey ^= Zobrist::psq[promotedPiece][pieceCount[promotedPiece] - 1]
                                  ^ Zobrist::psq[bpc][pieceCount[bpc]];
                  st->nonPawnMaterial[bc] += (type_of(promotedPiece) != PAWN ? PieceValue[MG][promotedPiece] : VALUE_ZERO)
                                          - (type_of(bpc) != PAWN ? PieceValue[MG][bpc] : VALUE_ZERO);
                  continue;
              }
          }

          if (type_of(bpc) != PAWN)
              st->nonPawnMaterial[bc] -= PieceValue[MG][bpc];

          int bycatchDirtyIdx = -1;
          if (Eval::useNNUE)
              bycatchDirtyIdx = append_dirty(st, bpc, bsq, SQ_NONE);

          // Update board and piece lists
          bool capturedPromoted = is_promoted(bsq);
          Piece unpromotedCaptured = unpromoted_piece_on(bsq);
          st->bycatchPieces[bsq].set(bpc, capturedPromoted, unpromotedCaptured);
          st->bycatchSquares |= bsq;
          if (gating())
              st->gatesBB[bc] &= ~square_bb(bsq);
          remove_piece(bsq);
          board[bsq] = NO_PIECE;

          // Points assignment logic
          if (points_counting() && !(liberty_self_removal & bsq) && !trapRemoval) {
              add_capture_points(st, us, bpc);
          }

          bool petrifiedCenter = bsq == moverSq && (var->petrifyOnCaptureTypes & type_of(bpc));
          Piece transferPiece = reserve_transfer_piece(*this, us, bpc, capturedPromoted, unpromotedCaptured,
                                                       drop_loop(), var->captureToHandSide,
                                                       main_promotion_pawn_type(color_of(bpc)));
          const bool suppressRoyalTransfer = var->crushTurns > 0 && is_direct_royal_piece(bpc);
          if (!petrifiedCenter && !(liberty_self_removal & bsq) && !trapRemoval)
          {
              bool transferred = !suppressRoyalTransfer && add_capture_transfer(st, transferPiece, &k);
              if (Eval::useNNUE && bycatchDirtyIdx >= 0 && transferred && capture_type() == HAND)
              {
                  // See remove_extra_capture: prison transfers carry no NNUE
                  // hand-feature delta and must not read the hand bucket.
                  dp.handPiece[bycatchDirtyIdx] = transferPiece;
                  dp.handCount[bycatchDirtyIdx] = pieceCountInHand[color_of(transferPiece)][type_of(transferPiece)];
              }
          }

          // Update material hash key
          k ^= Zobrist::psq[bpc][bsq];
          st->materialKey ^= Zobrist::psq[bpc][pieceCount[bpc]];
          if (type_of(bpc) == PAWN)
              st->pawnKey ^= Zobrist::psq[bpc][bsq];

          // Update castling rights if needed
          if (st->castlingRights && castlingRightsMask[bsq])
          {
             k ^= Zobrist::castling[st->castlingRights];
             st->castlingRights &= ~castlingRightsMask[bsq];
             k ^= Zobrist::castling[st->castlingRights];
          }

          // Make a wall square where the piece was
          if (bsq == moverSq ? bool(var->petrifyOnCaptureTypes & type_of(bpc)) : var->petrifyBlastPieces)
          {
              st->wallSquares |= bsq;
              byTypeBB[ALL_PIECES] |= bsq;
              k ^= Zobrist::wall[bsq];
          }
      };
  };

  // Add gated wall square
  // if wallOrMove, only actually place the wall if they gave up their move
  if (walling(us) && is_gating(m) && (!wall_or_move() || (from == to)))
  {
      // Reset wall squares for duck walling
      if (walling_rule() == DUCK)
      {
          Bitboard b = st->previous->wallSquares;
          byTypeBB[ALL_PIECES] ^= b;
          while (b)
              k ^= Zobrist::wall[pop_lsb(b)];
          st->wallSquares = 0;
      }
      st->wallSquares |= gating_square(m);
      byTypeBB[ALL_PIECES] |= gating_square(m);
      k ^= Zobrist::wall[gating_square(m)];
  }

  if (var->surroundClaimPiece != NO_PIECE_TYPE && var->surroundClaimRegion)
  {
      Bitboard occupied = pieces();
      Bitboard claimable = var->surroundClaimRegion & ~occupied;
      while (claimable)
      {
          Square sq = pop_lsb(claimable);
          if (file_of(sq) == FILE_A || file_of(sq) == max_file()
              || rank_of(sq) == RANK_1 || rank_of(sq) == max_rank())
              continue;

          Square north = sq + NORTH;
          Square south = sq + SOUTH;
          Square east = sq + EAST;
          Square west = sq + WEST;

          if (!(occupied & north) || !(occupied & south) || !(occupied & east) || !(occupied & west))
              continue;

          Piece claimed = make_piece(us, var->surroundClaimPiece);
          put_piece(claimed, sq);
          st->claimedSquares |= sq;
          occupied |= sq;
          k ^= Zobrist::psq[claimed][sq];
          st->materialKey ^= Zobrist::psq[claimed][pieceCount[claimed] - 1];
          if (type_of(claimed) == PAWN)
              st->pawnKey ^= Zobrist::psq[claimed][sq];
          else
              st->nonPawnMaterial[us] += PieceValue[MG][claimed];

          if (Eval::useNNUE)
              append_dirty(st, claimed, SQ_NONE, sq);
      }

      st->pendingClaimPass = var->surroundClaimExtraTurn
                          && bool(st->claimedSquares)
                          && bool(~occupied & board_bb());
  }

  // Shared helper for "piece removed from its destination square" effects that
  // are not normal captures (e.g. capturer-dies or death-on-capture).
  auto remove_destination_piece_no_capture_effects = [&](Square sq, bool makeDeadSquare) {
      Piece deadPiece = piece_on(sq);
      Color dc = color_of(deadPiece);

      st->dead.set(deadPiece, is_promoted(sq), unpromoted_piece_on(sq));

      if (Eval::useNNUE)
          append_dirty(st, deadPiece, sq, SQ_NONE);

      remove_piece(sq);
      board[sq] = NO_PIECE;

      k ^= Zobrist::psq[deadPiece][sq];
      st->materialKey ^= Zobrist::psq[deadPiece][pieceCount[deadPiece]];
      if (type_of(deadPiece) == PAWN)
          st->pawnKey ^= Zobrist::psq[deadPiece][sq];
      else
          st->nonPawnMaterial[dc] -= PieceValue[MG][deadPiece];

      if (makeDeadSquare)
      {
          st->deadSquares |= sq;
          byTypeBB[ALL_PIECES] |= sq;
          k ^= Zobrist::dead[sq];
      }
  };

  bool diesOnCapture = bool(death_on_capture_types() & piece_set(movedType));
  if (!capturedDeadSquare && directCapture && !stackMove && !dropMove && diesOnCapture
      && piece_on(moverSq) != NO_PIECE)
  {
      bool makeDeadSquare = bool(death_on_capture_types() & piece_set(movedType));
      remove_destination_piece_no_capture_effects(moverSq, makeDeadSquare);
  }

  Bitboard localBycatch = (st->bycatchSquares & ~st->libertySelfRemoved & ~st->trapRemoved
                                             & ~st->blastPromotedSquares)
                        & (blast_pattern(moverSq) | square_bb(moverSq));
  bool captureHappened = (directCapture && !stackMove) || localBycatch;
  if (trigger_matches(var->changingColorTrigger, captureHappened)
      && !passMove
      && (!dropMove || captureHappened)
      && piece_on(moverSq) != NO_PIECE
      && color_of(piece_on(moverSq)) == us
      && (var->changingColorPieceTypes & piece_set(type_of(piece_on(moverSq)))))
  {
      Piece cur = piece_on(moverSq);
      Piece changed = make_piece(them, type_of(cur));
      st->transforms.colorChanged.set(cur, is_promoted(moverSq), unpromoted_piece_on(moverSq), moverSq);

      remove_piece(moverSq);
      put_piece(changed, moverSq, st->transforms.colorChanged.piece.promoted, st->transforms.colorChanged.piece.unpromoted);

      k ^= Zobrist::psq[cur][moverSq] ^ Zobrist::psq[changed][moverSq];
      st->materialKey ^= Zobrist::psq[cur][pieceCount[cur]]
                       ^ Zobrist::psq[changed][pieceCount[changed] - 1];
      if (type_of(cur) == PAWN)
          st->pawnKey ^= Zobrist::psq[cur][moverSq] ^ Zobrist::psq[changed][moverSq];
      else
      {
          st->nonPawnMaterial[us] -= PieceValue[MG][cur];
          st->nonPawnMaterial[them] += PieceValue[MG][changed];
      }

      if (Eval::useNNUE)
      {
          append_dirty(st, cur, moverSq, SQ_NONE);
          append_dirty(st, changed, SQ_NONE, moverSq);
      }
  }

  if (forced_jump_continuation())
  {
      if (passMove)
      {
          // Keep pending continuation across the forced opponent pass.
          st->forcedJumpSquare = st->previous->forcedJumpSquare;
          st->forcedJumpHasFollowup = st->forcedJumpSquare != SQ_NONE
                                    ? compute_forced_jump_followup(st->forcedJumpSquare, st->previous->forcedJumpStep)
                                    : false;
          st->forcedJumpStep = st->previous->forcedJumpStep;
      }
      else if (jumpCapsq != SQ_NONE && !is_promotion_move(m) && type_of(m) != PIECE_PROMOTION
            && piece_on(moverSq) != NO_PIECE
            && color_of(piece_on(moverSq)) == us)
      {
          st->forcedJumpSquare = moverSq;
          st->forcedJumpStep = forced_jump_same_direction() ? forced_jump_step(*this, from, to) : 0;
          st->forcedJumpHasFollowup = compute_forced_jump_followup(moverSq, st->forcedJumpStep);
      }
      else
      {
          st->forcedJumpSquare = SQ_NONE;
          st->forcedJumpHasFollowup = false;
          st->forcedJumpStep = 0;
      }
  }
  else
  {
      st->forcedJumpSquare = SQ_NONE;
      st->forcedJumpHasFollowup = false;
      st->forcedJumpStep = 0;
  }

  if (potions_enabled())
  {
      for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
      {
          Variant::PotionType potion = static_cast<Variant::PotionType>(pt);
          if (potion_piece(potion) == NO_PIECE_TYPE)
              continue;

          Bitboard oldUsZone = st->potionZones[us][pt];
          int oldUsCooldown = st->potionCooldown[us][pt];
          if (potCtx.potion == potion)
              st->potionCooldown[us][pt] = std::max(var->potionCooldown[pt] - 1, 0);
          else if (st->potionCooldown[us][pt] > 0)
              --st->potionCooldown[us][pt];

          Bitboard newUsZone = potion == Variant::POTION_FREEZE
                             ? (potCtx.potion == Variant::POTION_FREEZE ? potCtx.freezeExtra : Bitboard(0))
                             : (potCtx.potion == Variant::POTION_JUMP ? potCtx.jumpRemoved : Bitboard(0));
          st->potionZones[us][pt] = newUsZone;
          xor_potion_zone(k, us, potion, oldUsZone ^ newUsZone);
          xor_potion_cooldown(k, us, potion, oldUsCooldown ^ st->potionCooldown[us][pt]);

          Bitboard oldThemZone = st->potionZones[them][pt];
          st->potionZones[them][pt] = Bitboard(0);
          xor_potion_zone(k, them, potion, oldThemZone);
      }

  }

  updatePawnCheckZone();
  if (var->pointsCounting) {
      for (Color c : {WHITE, BLACK}) {
          if (st->pointsCount[c] == st->previous->pointsCount[c])
              continue;
          xor_points_bucket(k, c, st->previous->pointsCount[c]);
          xor_points_bucket(k, c, st->pointsCount[c]);
      }
  }

  if (var->laserGame && (var->laserAutoFire || is_laser_fire(m)))
      fire_laser(us, k, is_laser_fire(m) ? from_sq(m) : SQ_NONE);

  if (gravity() != NO_GRAVITY && !passMove)
  {
      apply_gravity(k);
      recomputeDerivedState = true;
      st->nnueRefreshNeeded = true;
      dp.dirty_num = 0;
      if (is_self_destruct(m))
          st->rule50 = 0;
      updatePawnCheckZone();
  }

  if (var->crushTurns > 0)
  {
      // Literal KING royal guard; extinction_met() covers kingless and custom royal setups.
      const bool crushKingsAlive = !(piece_types() & piece_set(KING))
                                || (count_with_hand(WHITE, KING) > 0
                                    && count_with_hand(BLACK, KING) > 0);
      const bool extinctionTriggered = extinction_met(WHITE, them)
                                    || extinction_met(BLACK, them);
      const int crushPeriod = 2 * var->crushTurns;
      const bool crushScheduled = gamePly > 0 && gamePly % crushPeriod == 0
                               && (var->crushLimit <= 0 || gamePly / crushPeriod <= var->crushLimit);
      const bool doublePassEnd = var->doublePassEndsGame && !wall_or_move()
                              && st->pass && st->previous->pass;
      const bool bikjangEnd = st->bikjang && st->previous->bikjang;
      bool otherImmediateWin = false;
      if (crushScheduled
          && (var->flagRegion.get(WHITE) || var->flagRegion.get(BLACK)
              || var->castlingWins
              || (points_counting() && points_goal() > 0)
              || var->hasConnectionAdjudication
              || var->adjudicateFullBoard
              || doublePassEnd
              || bikjangEnd))
      {
          Value preResult = VALUE_NONE;
          const Color savedSide = sideToMove;
          sideToMove = them;
          otherImmediateWin = flag_game_end(preResult, 0, them)
                           || castling_win_game_end(preResult, 0, them)
                           || points_game_end(preResult, 0, them)
                           || connection_game_end(preResult, 0, them)
                           || doublePassEnd
                           || bikjangEnd
                           || (var->adjudicateFullBoard && !(~pieces() & board_bb()));
          sideToMove = savedSide;
      }
      if (   !is_direct_royal_capture(st->captured)
          && !is_direct_royal_capture(st->extraCaptured)
          && !extinctionTriggered
          && !otherImmediateWin
          && crushKingsAlive
          && apply_crush(k))
      {
          if (forced_jump_continuation() && st->forcedJumpSquare != SQ_NONE)
          {
              const Piece fp = piece_on(st->forcedJumpSquare);
              st->forcedJumpHasFollowup = fp != NO_PIECE
                  && compute_forced_jump_followup(st->forcedJumpSquare, st->forcedJumpStep);
          }
          if (st->pendingClaimPass && !(~pieces() & board_bb()))
              st->pendingClaimPass = false;
          updatePawnCheckZone();
          st->nnueRefreshNeeded = true;
          dp.dirty_num = 0;
      }
  }

  // En passant rights describe the pawn-like mover that just completed the
  // extended step. Later effects may remove or replace that piece, or a
  // collapse may remove the only attacking pawn, so revalidate rights against
  // the final board and drop any invalid Zobrist terms.
  if (st->epSquares)
  {
      const bool keepEp = piece_on(to) == pc && !(st->bycatchSquares & to);
      const bool revalidateEp = var->crushTurns > 0
                             && st->wallSquares != st->previous->wallSquares;
      Bitboard kept = 0;
      while (st->epSquares)
      {
          Square epSquare = pop_lsb(st->epSquares);
          if (keepEp && (!revalidateEp || valid_en_passant_square(epSquare, them)))
              kept |= square_bb(epSquare);
          else
              k ^= Zobrist::enpassant[epSquare];
      }
      st->epSquares = kept;
  }

  if (var->orientedPieceTypes && !gating())
  {
#ifndef NDEBUG
      assert(st->pieceStateKey == compute_piece_state_key());
#endif
      k ^= st->previous->pieceStateKey ^ st->pieceStateKey;
  }
  else if (promotedPieces || st->pieceStateKey || gating())
  {
      Key pieceStateKey = compute_piece_state_key();
      k ^= st->pieceStateKey ^ pieceStateKey;
      st->pieceStateKey = pieceStateKey;
  }

  if (var->promotionDeclineRule)
  {
      Bitboard deferred = st->previous->promotionDeferred;
      auto clearDeferred = [&](Square s) {
          if (s != SQ_NONE)
              deferred &= ~square_bb(s);
      };
      if (st->captured)
          clearDeferred(st->captured.square);
      if (st->extraCaptured)
          clearDeferred(st->extraCaptured.square);
      deferred &= ~st->wallSquares;

      const bool movesPiece = !dropMove && !passMove && !openingSelfRemoval
                           && !is_self_destruct(m) && !is_laser_fire(m)
                           && !cloneMove && !pullMove && !swapMove
                           && !stackMove && !unstackMove && !is_insert_move(m)
                           && !pureWallMove && from != SQ_NONE;
      if (movesPiece && pc != NO_PIECE)
      {
          const Bitboard zone = promotion_zone(us, type_of(pc));
          const bool inFrom = bool(zone & from);
          const bool inTo = bool(zone & to);
          const bool wasDeferred = bool(st->previous->promotionDeferred & from);
          deferred &= ~square_bb(from);
          deferred &= ~square_bb(to);

          const bool declinedEntry = !inFrom && inTo
                                  && declinedPromotion;
          const bool remainsDeferred = wasDeferred && inFrom && inTo
                                    && !is_any_promotion(m);
          if ((declinedEntry || remainsDeferred) && piece_on(to) != NO_PIECE
              && color_of(piece_on(to)) == us)
              deferred |= square_bb(to);
      }

      Bitboard changed = deferred ^ st->previous->promotionDeferred;
      while (changed)
          k ^= Zobrist::promotionDeferred[pop_lsb(changed)];
      st->promotionDeferred = deferred;
  }

  // Lion-trade restriction: squares on which this move (a non-Lion move)
  // captured an enemy Lion. Set here in do_move() so legality consumes
  // current state and the restriction is part of the Zobrist key.
  // (The copied-over previous value is replaced, not accumulated.)
  if (var->lionCapturingRule)
  {
      Bitboard oldTrade = st->previous->lionTradeSquares;
      Bitboard newTrade = Bitboard(0);
      const bool moverIsLion = pc != NO_PIECE
                            && bool(var->lionMoveTypes & piece_set(type_of(pc)));
      if (!moverIsLion && !dropMove && !passMove)
      {
          auto addLionVictim = [&](const ReversiblePieceOnSquare& victim) {
              if (victim && color_of(victim.piece.piece) == them
                  && bool(var->lionMoveTypes & piece_set(type_of(victim.piece.piece))))
                  newTrade |= square_bb(victim.square);
          };
          addLionVictim(st->captured);
          addLionVictim(st->extraCaptured);
      }
      Bitboard changedTrade = oldTrade ^ newTrade;
      while (changedTrade)
          k ^= Zobrist::lionTrade[pop_lsb(changedTrade)];
      st->lionTradeSquares = newTrade;
  }
  else if (bool(st->lionTradeSquares))
  {
      Bitboard oldTrade = st->lionTradeSquares;
      while (oldTrade)
          k ^= Zobrist::lionTrade[pop_lsb(oldTrade)];
      st->lionTradeSquares = Bitboard(0);
  }

  // Cheshire Cat style: a square vacated by a piece becomes an inaccessible,
  // transparent hole. Keep the hole in state and the position key so it remains
  // unavailable after later moves and is distinguished for repetition.
  if (hole_rule() == HOLE_PAST && !dropMove && !passMove && from != to && is_ok(from))
  {
      Bitboard vacatedSquares = square_bb(from);
      if (type_of(m) == CASTLING)
          vacatedSquares |= square_bb(to_sq(m)); // The encoded destination is the rook's origin.
      vacatedSquares &= ~pieces() & ~st->holeSquares;
      while (vacatedSquares)
      {
          Square sq = pop_lsb(vacatedSquares);
          st->holeSquares |= sq;
          k ^= Zobrist::hole[sq];
      }
  }

  // Update the key with the final value
  st->key = k;
  if (var->samePlayerBoardRepetitionIllegalAtN > 0)
      st->layoutKey = layout_key();
  sideToMove = them;

  st->evasionCheckersBB = compute_evasion_checkers_bb(sideToMove);

  // Rebuild the derived check info before broad royal-danger checks.  The
  // latter includes pseudo-/anti-royals, whose status can change when a move
  // adds, removes, or transforms a piece (notably on clone moves).
  set_check_info(st);
  st->checkersBB = compute_checkers_bb(sideToMove, st->evasionCheckersBB);

  if (first_move_lose_on_check() && st->checkersBB)
      for (PieceSet ps = piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          if (first_move_piece_type(pt) != NO_PIECE_TYPE)
          {
              Bitboard removedGates = st->gatesBB[sideToMove] & pieces(sideToMove, pt);
              st->gatesBB[sideToMove] &= ~removedGates;
              while (removedGates)
              {
                  Key gateKey = Zobrist::gate[sideToMove][pop_lsb(removedGates)];
                  st->key ^= gateKey;
                  st->pieceStateKey ^= gateKey;
              }
          }
      }

  if (var->samePlayerBoardRepetitionIllegalAtN > 0)
      st->layoutKey = layout_key();

  if (counting_rule())
  {
      auto crushedPiece = [&](Color c, PieceType pt) {
          for (int i = 0; i < st->crushedCount; ++i)
          {
              const Piece crushed = st->crushedPieceStates[i].piece();
              if (color_of(crushed) == c && type_of(crushed) == pt)
                  return true;
          }
          return false;
      };
      auto crushedColor = [&](Color c) {
          for (int i = 0; i < st->crushedCount; ++i)
              if (color_of(st->crushedPieceStates[i].piece()) == c)
                  return true;
          return false;
      };
      if (counting_rule() != ASEAN_COUNTING
          && (type_of(captured) == PAWN || type_of(secondaryCaptured) == PAWN || crushedPiece(sideToMove, PAWN))
          && count<ALL_PIECES>(~sideToMove) == 1 && !count<PAWN>() && count_limit(~sideToMove))
      {
          st->countingLimit = 2 * count_limit(~sideToMove);
          st->countingPly = 2 * count<ALL_PIECES>() - 1;
      }

      if ((!st->countingLimit || ((directCapture || is_promotion_move(m) || crushedColor(sideToMove)) && count<ALL_PIECES>(sideToMove) == 1)) && count_limit(sideToMove))
      {
          st->countingLimit = 2 * count_limit(sideToMove);
          st->countingPly = counting_rule() == ASEAN_COUNTING || count<ALL_PIECES>(sideToMove) > 1 ? 0 : 2 * count<ALL_PIECES>();
      }
  }

  if (recomputeDerivedState)
  {
      refresh_state_derived(st);
      st->move = m;
  }

  // n-check accounting must include pseudo-royal checks (legacy extinctionPseudoRoyal path).
  if (check_counting() && st->checksRemaining[us] > 0)
  {
      bool givesCountingCheck = bool(st->checkersBB);
      if (!givesCountingCheck && pseudo_royal_types())
          givesCountingCheck = bool(checked_pseudo_royals(sideToMove));

      if (givesCountingCheck)
      {
          Key diff = Zobrist::checks[us][st->checksRemaining[us]]
                  ^  Zobrist::checks[us][st->checksRemaining[us] - 1];
          st->key ^= diff;
          --st->checksRemaining[us];
      }
  }

  // Every played turn, including a pass, advances the owner's cycle. This
  // matches the FEN move number used to restore the phase on a fresh load.
  // The phase is legality-relevant, so finalize its key before repetition.
  if (has_auto_move())
  {
      const Color mover = ~sideToMove;
      const int oldPhase = st->autoMoveCount[mover];
      assert(0 <= oldPhase && oldPhase <= var->autoMoveN);
      const int newPhase = oldPhase == var->autoMoveN ? 0 : oldPhase + 1;
      Key diff = Zobrist::autoMovePhase[mover][oldPhase]
               ^ Zobrist::autoMovePhase[mover][newPhase];
      st->autoMoveCount[mover] = newPhase;
      st->key ^= diff;
  }

  // Calculate the repetition info. It is the ply distance from the previous
  // occurrence of the same position, negative in the 3-fold case, or zero
  // if the position was not repeated.
  st->repetition = 0;
  int end = captures_to_hand() ? st->pliesFromNull : std::min(st->rule50, st->pliesFromNull);
  if (end >= 4)
  {
      StateInfo* stp = st->previous->previous;
      for (int i = 4; i <= end; i += 2)
      {
          stp = stp->previous->previous;
          if (stp->key == st->key)
          {
              st->repetition = stp->repetition ? -i : i;
              break;
          }
      }
  }

  // Exactness for forced-jump continuations: the cache above is pseudo-legal
  // and may admit continuations that are illegal (royal safety, evasion,
  // pins, hop/capture bans, repetitions, non-mate checks). Once the side to
  // move owns the forced piece, verify with the same generator+legality path
  // as real play; otherwise the chain ends. Across the forced opponent pass
  // (side to move owns nothing here) the bit is left for revalidation after
  // the pass. Gated to variants where pseudo-legal can differ from legal, so
  // royal-less presets keep the bit-identical fast path.
  if (forced_jump_continuation() && st->forcedJumpHasFollowup && var->jumpContinuationsNeedLegality)
  {
      const Piece fp = piece_on(st->forcedJumpSquare);
      if (fp == NO_PIECE)
          st->forcedJumpHasFollowup = false;
      else if (color_of(fp) == sideToMove && !has_legal_jump_continuation())
          st->forcedJumpHasFollowup = false;
  }

#ifndef NDEBUG
  if (Eval::useNNUE)
  {
      for (int i = 0; i < st->dirtyPiece.dirty_num; ++i) {
          assert(st->dirtyPiece.piece[i] != NO_PIECE);
          assert(st->dirtyPiece.from[i] != SQ_NONE || st->dirtyPiece.to[i] != SQ_NONE || st->dirtyPiece.handPiece[i] != NO_PIECE);
      }
  }
#endif

  assert(pos_is_ok());
}

/// Position::undo_move() unmakes a move. When it returns, the position should
/// be restored to exactly the same state as before the move was made.

void Position::undo_move(Move m) {

  assert(is_ok(m));

  sideToMove = ~sideToMove;

  Color us = sideToMove;
  Square from = from_sq(m);
  Square to = to_sq(m);
  bool rifleShot = rifle_capture(m) && st->captured.piece.piece != NO_PIECE && type_of(m) != CASTLING;
  bool cloneMove = is_clone_move(m);
  bool pullMove = is_pull_move(m);
  bool swapMove = is_swap_move(m);
  bool stackMove = is_stack_move(m);
  bool unstackMove = is_unstack_move(m);
  Square moverSq = rifleShot ? from : to;
  Piece pc = piece_on(moverSq);
  PieceType exchange = exchange_piece(m);
  bool wasOpeningSelfRemoval = opening_self_removal()
                            && gamePly <= 2
                            && is_plain_special(m)
                            && from == to
                            && !st->pass;

  assert(is_drop_move(m) || empty(from) || type_of(m) == CASTLING || is_gating(m)
         || (is_promotion_move(m) && sittuyin_promotion())
         || is_pass(m)
         || is_laser_fire(m)
         || cloneMove
         || rifleShot
         || pullMove
         || swapMove
         || stackMove
         || unstackMove
         || is_two_leg(m)
         || wasOpeningSelfRemoval
         || st->gravity.active()
         || (commit_gates() && st->removedGatingType > NO_PIECE_TYPE)
  );
  assert(type_of(st->captured.piece.piece) != KING || allow_checks() || !checking_permitted());

  // Reset wall squares
  byTypeBB[ALL_PIECES] ^= st->wallSquares ^ st->previous->wallSquares;
  byTypeBB[ALL_PIECES] ^= st->deadSquares ^ st->previous->deadSquares;

  // Crush runs last in do_move(), so restore its pieces first on undo.
  if (st->crushedCount)
  {
      for (int i = 0; i < st->crushedCount; ++i)
      {
          Square sq = st->crushedPieceSquares[i];
          assert(piece_on(sq) == NO_PIECE);
          const PackedReversiblePiece& saved = st->crushedPieceStates[i];
          put_piece(saved.piece(), sq, saved.promoted(), saved.unpromoted());
          if (is_oriented(type_of(saved.piece())))
              set_orientation(sq, st->crushedPieceOrientations[i]);
      }
      pc = piece_on(moverSq);
  }

  if (st->gravity.active())
  {
      Bitboard restoreMask = st->gravity.squares;
      while (restoreMask)
      {
          Square sq = pop_lsb(restoreMask);
          if (piece_on(sq) != NO_PIECE)
              remove_piece(sq);
      }

      restoreMask = st->gravity.occupied;
      while (restoreMask)
      {
          Square sq = pop_lsb(restoreMask);
          const PackedReversiblePiece& saved = st->gravity.pieces[sq];
          if (saved)
              put_piece(saved.piece(), sq, saved.promoted(), saved.unpromoted());
      }
      st->orientationBB[0] = st->gravity.orientationBB[0];
      st->orientationBB[1] = st->gravity.orientationBB[1];
      pc = piece_on(moverSq);
  }

  // Claims are placed after removal effects in do_move(), so remove them
  // before restoring pieces removed by those effects.  Otherwise a claim can
  // occupy a square whose original piece is about to be restored.
  if (st->claimedSquares)
  {
      Bitboard claimed = st->claimedSquares;
      while (claimed)
      {
          Square sq = pop_lsb(claimed);
          if (piece_on(sq) != NO_PIECE)
              remove_piece(sq);
      }
  }

  // Color changes happen after blast promotion in do_move(), so restore the
  // promoted piece's original color before restoring the pre-blast piece.
  if (st->transforms.colorChanged && st->transforms.colorChanged.square == moverSq)
  {
      remove_piece(moverSq);
      put_piece(st->transforms.colorChanged.piece.piece, moverSq,
                st->transforms.colorChanged.piece.promoted,
                st->transforms.colorChanged.piece.unpromoted);
      pc = st->transforms.colorChanged.piece.piece;
  }

  // Add the blast pieces
  if (
       ( surround_capture_opposite() || surround_capture_intervene() || surround_capture_edge() ) ||
       ( st->bycatchSquares ) ||
       ( st->captured.piece.piece && var->petrifyOnCaptureTypes ) ||
       ( blast_on_move() && !st->captured.piece.piece && !is_self_destruct(st->move) ) ||
       ( blast_on_self_destruct() && is_self_destruct(st->move) ) ||
       ( remove_connect_n() > 0 )
     )
  {
      Bitboard restoreMask = st->bycatchSquares;
      while (restoreMask)
      {
          Square bsq = pop_lsb(restoreMask);
          const PackedReversiblePiece& saved = st->bycatchPieces[bsq];
          Piece bpc = saved.piece();
          Piece unpromotedBpc = saved.unpromoted();
          bool isPromoted = saved.promoted();
          Piece originalBpc = unpromotedBpc != NO_PIECE ? unpromotedBpc : bpc;
          bool wasBlastPromoted = bool(st->blastPromotedSquares & bsq);
          bool wasLaserTransformed = bool(st->laserTransformedSquares & bsq);

          // Update board and piece lists
          if (bpc || wasBlastPromoted)
          {
              if ((wasBlastPromoted || wasLaserTransformed) && piece_on(bsq) != NO_PIECE) {
                  remove_piece(bsq);
                  board[bsq] = NO_PIECE;
              }
              put_piece(bpc, bsq, isPromoted, unpromotedBpc);
              bool petrifiedCenter = bsq == moverSq && (var->petrifyOnCaptureTypes & type_of(bpc));
              const bool suppressRoyalTransfer = var->crushTurns > 0 && is_direct_royal_piece(bpc);
              Piece transferPiece = reserve_transfer_piece(*this, us, bpc, isPromoted, originalBpc,
                                                           drop_loop(), var->captureToHandSide,
                                                           main_promotion_pawn_type(color_of(originalBpc)));
              if (   !suppressRoyalTransfer
                   && !wasBlastPromoted
                   && !wasLaserTransformed
                   && !petrifiedCenter
                   && !(st->libertySelfRemoved & bsq)
                   && !(st->trapRemoved & bsq))
               {
                   undo_capture_transfer(st, transferPiece);
               }
          }
      }
      // Reset piece since it exploded itself
      pc = piece_on(moverSq);
  }

  // do_move applies morphing before color changes, so undo restores color first.
  if (st->transforms.morphedFrom && st->transforms.morphedFrom.square == moverSq)
  {
      remove_piece(moverSq);
      put_piece(st->transforms.morphedFrom.piece.piece, moverSq,
                st->transforms.morphedFrom.piece.promoted, st->transforms.morphedFrom.piece.unpromoted);
      pc = st->transforms.morphedFrom.piece.piece;
  }

  // Remove gated piece or restore potion. Pure wall moves use the gating
  // square to encode the wall destination, but do not place a gated piece.
  if (!var->laserGame && is_gating(m) && gating_type(m) != NO_PIECE_TYPE)
  {
      Piece gating_piece = make_piece(us, gating_type(m));
      Variant::PotionType potion = potion_type_from_piece(var, gating_type(m));

      if (potion != Variant::POTION_TYPE_NB)
      {
          add_to_hand(gating_piece);
      }
      else
      {
          remove_piece(gating_square(m));
          board[gating_square(m)] = NO_PIECE;
          if (st->replacedPiece != NO_PIECE)
              put_piece(st->replacedPiece, gating_square(m), st->replacedPromoted,
                        st->replacedUnpromoted);
          if (gating_from_hand() && st->replacedPiece == NO_PIECE)
              add_to_hand(gating_piece);
          if (!var->laserGame)
              st->gatesBB[us] |= gating_square(m);

          if (paired_drop(m))
          {
              Square gate2 = secondary_drop_square(m);
              remove_piece(gate2);
              board[gate2] = NO_PIECE;
              if (gating_from_hand())
                  add_to_hand(gating_piece);
          }
      }
  }

  if (type_of(m) == PROMOTION_POTION)
  {
      Variant::PotionType potion = static_cast<Variant::PotionType>(potion_type(m));
      PieceType potionPiece = potion_piece(potion);
      if (potionPiece != NO_PIECE_TYPE)
      {
          Piece gating_piece = make_piece(us, potionPiece);
          add_to_hand(gating_piece);
      }
  }

  if(commit_gates() && st->removedGatingType > NO_PIECE_TYPE){
      Square gateSq = make_square(file_of(from), us == WHITE ? RANK_1 : max_rank());
      if (piece_on(gateSq) != NO_PIECE)
      {
          remove_piece(gateSq);
          board[gateSq] = NO_PIECE;
      }
      // Restore the removed committed slot.
      commit_piece(make_piece(us, st->removedGatingType), file_of(from));
  }
  if (commit_gates() && st->captured.piece && st->capturedGatingType > NO_PIECE_TYPE){
      // return musketeer piece fronted by the captured piece
      commit_piece(make_piece(color_of(st->captured.piece.piece), st->capturedGatingType), file_of(to));
  }

  if (is_promotion_move(m) || is_two_leg_promotion(m))
  {
      assert((promotion_zone(st->promotionPawn) & to) || sittuyin_promotion() || is_two_leg(m));
      Piece promotedPiece = piece_on(moverSq);
      if (promotedPiece == NO_PIECE)
          promotedPiece = make_piece(us, is_two_leg(m) ? promoted_piece_type(type_of(st->promotionPawn)) : promotion_type(m));
      assert(is_two_leg(m) || type_of(promotedPiece) == promotion_type(m));
      assert(is_two_leg(m) || (type_of(promotedPiece) >= KNIGHT && type_of(promotedPiece) < KING));
      assert(type_of(st->promotionPawn) == main_promotion_pawn_type(us) || !captures_to_hand() || is_two_leg(m));

      if (prison_pawn_promotion() && type_of(st->promotionPawn) == PAWN) {
          remove_from_prison(st->promotionPawn);
          add_to_prison(promotedPiece);
      }
      if (piece_on(moverSq) != NO_PIECE)
          remove_piece(moverSq);
      pc = st->promotionPawn;
      put_piece(pc, moverSq);
      if (st->consumedPromotionHandPiece != NO_PIECE)
          add_to_hand(st->consumedPromotionHandPiece);
  }
  else if (type_of(m) == PIECE_PROMOTION)
  {
      // The promoted piece on 'moverSq' may have been removed by blast/connect-N side effects.
      // For undo, rely on the original mover cached at do_move() time.
      Piece unpromotedPiece = st->promotionPawn;
      assert(unpromotedPiece != NO_PIECE);
      if (piece_on(moverSq) != NO_PIECE)
          remove_piece(moverSq);
      pc = unpromotedPiece;
      put_piece(pc, moverSq);
      if (st->consumedPromotionHandPiece != NO_PIECE)
          add_to_hand(st->consumedPromotionHandPiece);
  }
  else if (type_of(m) == PIECE_DEMOTION && !st->transforms.morphedFrom)
  {
      remove_piece(moverSq);
      Piece unpromotedPc = pc;
      pc = make_piece(us, promoted_piece_type(type_of(pc)));
      put_piece(pc, moverSq, true, unpromotedPc);
  }

  if (type_of(m) == CASTLING)
  {
      Square rfrom, rto;
      do_castling<false>(us, from, to, rfrom, rto);
  }
  else
  {
      if (is_drop_move(m))
      {
          Color dropColor = st->dropHandColor != COLOR_NB ? st->dropHandColor : us;
          if (paired_drop(m))
              undrop_piece(make_piece(dropColor, in_hand_piece_type(m)), secondary_drop_square(m), NO_PIECE_TYPE);
          undrop_piece(make_piece(dropColor, in_hand_piece_type(m)), to, exchange); // Remove the dropped piece
      }
      else if (wasOpeningSelfRemoval)
          put_piece(st->dead.piece, from, st->dead.promoted, st->dead.unpromoted);
      else
      {
          if (is_self_destruct(m))
          {
              put_piece(st->dead.piece, from, st->dead.promoted, st->dead.unpromoted);
              pc = piece_on(from);
          }
          else if (st->dead.piece && !is_any_promotion(m))
          {
              if (st->deadSquares & moverSq)
              {
                  st->deadSquares ^= moverSq;
                  put_piece(st->dead.piece, moverSq, st->dead.promoted, st->dead.unpromoted);
                  pc = piece_on(moverSq);
              }
              else if (st->deadSquares & to)
              {
                  st->deadSquares ^= to;
                  put_piece(st->dead.piece, to, st->dead.promoted, st->dead.unpromoted);
                  pc = piece_on(to);
              }
              else
              {
                  // st->dead represents the mover being removed after moving (e.g. self-destruct,
                  // death-on-capture, zero-range blast-on-capture). When undoing, the mover belongs
                  // back on its source square; any captured piece is restored to the destination later.
                  put_piece(st->dead.piece, from, st->dead.promoted, st->dead.unpromoted);
                  pc = piece_on(from);
              }
          }
          if (cloneMove)
          {
              remove_piece(to);
              board[to] = NO_PIECE;
          }
          else if (pullMove)
          {
              if (piece_on(from) != NO_PIECE)
                  move_piece(from, st->pulled.square);
              move_piece(to, from);
          }
          else if (is_laser_fire(m))
          {
              // The previous StateInfo restores any pre-fire orientation below.
          }
          else if (swapMove)
              swap_piece(from, to);
          else if (stackMove)
          {
              if (piece_on(to) != NO_PIECE)
                  remove_piece(to);
              put_piece(st->stackBasePiece, from);
              put_piece(st->stackBasePiece, to);
          }
          else if (unstackMove)
          {
              if (piece_on(from) != NO_PIECE)
                  remove_piece(from);
              if (piece_on(to) != NO_PIECE)
                  remove_piece(to);
              put_piece(st->stackResultPiece, from);
          }
          else if (!rifleShot && piece_on(to) != NO_PIECE && (!is_two_leg(m) || from != to))
              move_piece(to, from); // Put the piece back at the source square when the mover survived on 'to'
      }

      if (st->push.didPush && st->push.stepwise)
      {
          for (int i = 0; i < st->push.transferCount; ++i)
          {
              Piece transferred = st->push.transfers[i].piece;
              Piece transferPiece = reserve_transfer_piece(*this, us, transferred,
                                                           st->push.transfers[i].promoted,
                                                           st->push.transfers[i].unpromoted,
                                                           drop_loop(), var->captureToHandSide,
                                                           main_promotion_pawn_type(color_of(transferred)));
              undo_capture_transfer(st, transferPiece);
          }

          for (int i = 0; i < st->push.snapshotCount; ++i)
              if (piece_on(st->push.snapshots[i].sq) != NO_PIECE)
                  remove_piece(st->push.snapshots[i].sq);

          for (int i = 0; i < st->push.snapshotCount; ++i)
          {
              if (st->push.snapshots[i].piece == NO_PIECE)
              {
                  board[st->push.snapshots[i].sq] = NO_PIECE;
                  continue;
              }
              put_piece(st->push.snapshots[i].piece, st->push.snapshots[i].sq,
                        st->push.snapshots[i].promoted, st->push.snapshots[i].unpromoted);
              if (is_oriented(type_of(st->push.snapshots[i].piece)))
                  set_orientation(st->push.snapshots[i].sq, st->push.snapshots[i].orientation);
          }
      }
      else if (st->push.didPush)
      {
          Square source = SQ_NONE;
          Square finalSource = SQ_NONE;
          if (st->push.blockedCapture)
          {
              if (st->push.count > 1)
              {
                  source = st->push.tailSquare;
#ifndef NDEBUG
                  bool advanced = advance_square(*this, to, st->push.stepF, st->push.stepR, finalSource);
                  assert(advanced && "blocked capture push has no forward square");
#else
                  advance_square(*this, to, st->push.stepF, st->push.stepR, finalSource);
#endif
              }
          }
          else if (advance_square(*this, to, st->push.stepF, st->push.stepR, source))
          {
              finalSource = st->push.tailSquare;
              if (!st->push.ejected)
              {
#ifndef NDEBUG
                  bool advanced = advance_square(*this, st->push.tailSquare, st->push.stepF, st->push.stepR, finalSource);
                  assert(advanced && "stored push state missing tail destination");
#else
                  advance_square(*this, st->push.tailSquare, st->push.stepF, st->push.stepR, finalSource);
#endif
              }
          }

          if (source != SQ_NONE)
          {
              while (true)
              {
                  Square dest = retreat_square(*this, source, st->push.stepF, st->push.stepR);
                  move_piece(source, dest);
                  if (source == finalSource)
                      break;
                  if (!advance_square(*this, source, st->push.stepF, st->push.stepR, source))
                      break;
              }
          }
      }

      // Extra victims are restored through the same pipeline (neither can
      // coincide with a stack move, whose type is disjoint).
      auto restore_extra_capture = [&](ReversiblePieceOnSquare& saved) {
          if (!saved)
              return;
          Square sq = saved.square;
          const bool suppressRoyalTransfer = var->crushTurns > 0
                                          && is_direct_royal_piece(saved.piece.piece);
          put_piece(saved.piece.piece, sq,
                    saved.piece.promoted,
                    saved.piece.unpromoted);
          if (suppressRoyalTransfer)
              return;
          Piece transferPiece = reserve_transfer_piece(*this, us, saved.piece.piece,
                                                       saved.piece.promoted,
                                                       saved.piece.unpromoted,
                                                       drop_loop(), var->captureToHandSide,
                                                       main_promotion_pawn_type(color_of(saved.piece.piece)));
          undo_capture_transfer(st, transferPiece);
      };

      if (st->captured)
      {
          Square capsq = st->captured.square != SQ_NONE ? st->captured.square : to;

          if (type_of(m) == EN_PASSANT)
          {
              assert(st->previous->epSquares & to);
              assert(var->enPassantRegion[sideToMove] & to);
              assert(piece_on(capsq) == NO_PIECE);
          }

          const bool suppressRoyalTransfer = var->crushTurns > 0
                                          && is_direct_royal_piece(st->captured.piece.piece);
          put_piece(st->captured.piece.piece, capsq, st->captured.piece.promoted, st->captured.piece.unpromoted); // Restore the captured piece
          if (suppressRoyalTransfer)
              ; // terminal royal capture is recorded on the move, not transferred
          else
          {
              Piece transferPiece = reserve_transfer_piece(*this, us, st->captured.piece.piece, st->captured.piece.promoted, st->captured.piece.unpromoted,
                                                           drop_loop(), var->captureToHandSide,
                                                           main_promotion_pawn_type(color_of(st->captured.piece.piece)));
              if (!stackMove)
                  undo_capture_transfer(st, transferPiece);
          }
      }

      // A two-leg via victim and a jumped en passant pawn always sit on their
      // own square, so either restore order is fine.
      restore_extra_capture(st->extraCaptured);
  }

  if (flip_enclosed_pieces())
  {
      // Flip pieces
      Bitboard to_flip = st->flippedPieces;
      while(to_flip)
      {
          Square s = pop_lsb(to_flip);
          Piece resulting = ~piece_on(s);
          remove_piece(s);
          put_piece(resulting, s);
      }
  }

  if (st->castlingGeometryChanged)
  {
      std::copy(std::begin(st->castlingRightsMask), std::end(st->castlingRightsMask), std::begin(castlingRightsMask));
      std::copy(std::begin(st->castlingRookSquare), std::end(st->castlingRookSquare), std::begin(castlingRookSquare));
      std::copy(std::begin(st->castlingPath), std::end(st->castlingPath), std::begin(castlingPath));
  }
  // Finally point our state pointer back to the previous state
  st = st->previous;
  --gamePly;
  updatePawnCheckZone();

  assert(pos_is_ok());
}


/// Position::do_castling() is a helper used to do/undo a castling move. This
/// is a bit tricky in Chess960 where from/to squares can overlap.
template<bool Do>
void Position::do_castling(Color us, Square from, Square& to, Square& rfrom, Square& rto) {

  rfrom = to; // Castling is encoded as "king captures friendly rook"
  castling_destinations(us, from, rfrom, to, rto);

  Piece castlingKingPiece = piece_on(Do ? from : to);
  Piece castlingRookPiece = piece_on(Do ? rfrom : rto);
  bool castlingKingPromoted = is_promoted(Do ? from : to);
  bool castlingRookPromoted = is_promoted(Do ? rfrom : rto);
  Piece castlingKingUnpromoted = unpromoted_piece_on(Do ? from : to);
  Piece castlingRookUnpromoted = unpromoted_piece_on(Do ? rfrom : rto);
  int castlingKingOrientation = orientation_on(Do ? from : to);
  int castlingRookOrientation = orientation_on(Do ? rfrom : rto);

  if (Do && Eval::useNNUE)
  {
      auto& dp = st->dirtyPiece;
      dp.piece[0] = castlingKingPiece;
      dp.from[0] = from;
      dp.to[0] = to;
      dp.piece[1] = castlingRookPiece;
      dp.from[1] = rfrom;
      dp.to[1] = rto;
      dp.dirty_num = 2;
  }

  // Remove both pieces first since squares could overlap in Chess960
  remove_piece(Do ? from : to);
  remove_piece(Do ? rfrom : rto);
  board[Do ? from : to] = board[Do ? rfrom : rto] = NO_PIECE; // Since remove_piece doesn't do it for us
  put_piece(castlingKingPiece, Do ? to : from, castlingKingPromoted, castlingKingUnpromoted);
  set_orientation(Do ? to : from, castlingKingOrientation);
  if (!Do && commit_gates() && st->removedCastlingGatingType > NO_PIECE_TYPE && piece_on(rfrom) != NO_PIECE)
  {
      remove_piece(rfrom);
      board[rfrom] = NO_PIECE;
  }
  put_piece(castlingRookPiece, Do ? rto : rfrom, castlingRookPromoted, castlingRookUnpromoted);
  set_orientation(Do ? rto : rfrom, castlingRookOrientation);

  if (!Do && commit_gates() && st->removedCastlingGatingType > NO_PIECE_TYPE) {
      // Restore the removed committed slot for the rook file.
      commit_piece(make_piece(us, st->removedCastlingGatingType), file_of(rfrom));
  }

  if (Do && commit_gates() && has_committed_piece(us, file_of(rfrom))) {
      st->removedCastlingGatingType = drop_committed_piece(us, file_of(rfrom));
  }

}


/// Position::do_null_move() is used to do a "null move": it flips
/// the side to move without executing any move on the board.

void Position::do_null_move(StateInfo& newSt) {

  const int oldGamePly = gamePly;
  assert(!evasion_checkers());
  // Nulling mid-chain would drop a mandatory continuation (chain state is
  // move-undo state, not copied here); search must not null while a jumper
  // is forced to continue.
  assert(!has_forced_jump_followup());
  assert(&newSt != st);

  static_cast<StateInfoCopied&>(newSt) = static_cast<const StateInfoCopied&>(*st);

  newSt.previous = st;
  st = &newSt;
  st->extinctionSeen[WHITE] = newSt.previous->extinctionSeen[WHITE];
  st->extinctionSeen[BLACK] = newSt.previous->extinctionSeen[BLACK];
  st->key = st->previous->key;
  st->pendingClaimPass = false;

  if (potions_enabled())
  {
      Color us = sideToMove;
      for (int pt = 0; pt < Variant::POTION_TYPE_NB; ++pt)
      {
          Variant::PotionType potion = static_cast<Variant::PotionType>(pt);
          if (potion_piece(potion) == NO_PIECE_TYPE)
              continue;

          Bitboard oldUsZone = st->potionZones[us][pt];
          int oldUsCooldown = st->potionCooldown[us][pt];
          if (st->potionCooldown[us][pt] > 0)
              --st->potionCooldown[us][pt];
          st->potionZones[us][pt] = Bitboard(0);
          xor_potion_zone(st->key, us, potion, oldUsZone);
          xor_potion_cooldown(st->key, us, potion, oldUsCooldown ^ st->potionCooldown[us][pt]);

          for (Color c : {WHITE, BLACK})
              if (c != us)
              {
                  Bitboard oldOtherZone = st->potionZones[c][pt];
                  st->potionZones[c][pt] = Bitboard(0);
                  xor_potion_zone(st->key, c, potion, oldOtherZone);
              }
      }
  }


  clear_dirty_piece(st);
  st->accumulator.computed[WHITE] = false;
  st->accumulator.computed[BLACK] = false;
  st->nnueRefreshNeeded = false;

  st->move = MOVE_NULL;
  clear_move_undo_state(st);
  int previousPassState = pass_state(st->previous);
  if (var->doublePassEndsGame && !wall_or_move() && previousPassState)
      st->key ^= Zobrist::passState[previousPassState];
#ifndef NDEBUG
  assert_no_move_undo_payload(st);
#endif
  st->shak = false;
  st->bikjang = false;

  while (st->epSquares)
      st->key ^= Zobrist::enpassant[pop_lsb(st->epSquares)];

  // A null move is not a Lion capture, so any one-ply trade restriction expires.
  if (bool(st->lionTradeSquares))
  {
      Bitboard oldTrade = st->lionTradeSquares;
      while (oldTrade)
          st->key ^= Zobrist::lionTrade[pop_lsb(oldTrade)];
      st->lionTradeSquares = Bitboard(0);
  }

  st->key ^= Zobrist::side;
  if (var->samePlayerBoardRepetitionIllegalAtN > 0)
      st->layoutKey = layout_key();
  prefetch(TT.first_entry(key()));

  ++st->rule50;
  st->pliesFromNull = 0;

  sideToMove = ~sideToMove;
  // In multimove variants the turn schedule is a function of the absolute ply.
  // A null move consumes one scheduled ply, so keep both in step.
  if (var->multimoveOffset || var->progressiveMultimove)
      ++gamePly;
  if (var->crushTurns > 0 && gamePly != oldGamePly)
  {
      xor_crush_phase(st->key, oldGamePly, var->crushTurns, var->crushLimit);
      xor_crush_phase(st->key, gamePly, var->crushTurns, var->crushLimit);
  }
  st->evasionCheckersBB = compute_evasion_checkers_bb(sideToMove);
  set_check_info(st);
  st->checkersBB = compute_checkers_bb(sideToMove, st->evasionCheckersBB);

  st->repetition = 0;

  assert(pos_is_ok());
}


/// Position::undo_null_move() must be used to undo a "null move"

void Position::undo_null_move() {

  // No evasion-checkers assert: search legitimately undoes a null move
  // from an evasion state (see search.cpp null-move pruning guard).

  st = st->previous;
  sideToMove = ~sideToMove;
  if (var->multimoveOffset || var->progressiveMultimove)
      --gamePly;
}


Value Position::blast_see(Move m) const {
  assert(is_ok(m));

  Square from = from_sq(m);
  Square to = to_sq(m);
  Piece mover = moved_piece(m);
  Color us = color_of(mover);
  Bitboard fromto = is_drop_move(m) ? square_bb(to) | (paired_drop(m) ? square_bb(secondary_drop_square(m)) : Bitboard(0)) : from | to;
  Bitboard blast = blast_squares(capture(m) ? (blast_on_capture_mover_center() ? (rifle_capture(m) ? from : to) : capture_square(m)) : to);
  if (is_jump_capture(m))
      blast |= jump_capture_mask(from, to);

  // If the explosion would capture an opponent royal or pseudo-royal piece,
  // treat the move as delivering immediate mate. This prevents the static
  // evaluation from underestimating winning blast captures.
  Bitboard enemyRoyal = st->pseudoRoyals & pieces(~us);
  // king_type() == NO_PIECE_TYPE == ALL_PIECES would select every enemy
  // piece as royal, so only include the king type when one is configured.
  if (king_type() != NO_PIECE_TYPE)
      enemyRoyal |= pieces(~us, king_type());
  if (blast & enemyRoyal)
      return -checkmate_value();

  Value result = VALUE_ZERO;

  // Add the least valuable attacker for quiet moves
  if (!capture(m) && !(blast_on_move() || (blast_on_self_destruct() && is_self_destruct(m))))
  {
      Bitboard attackers = attackers_to(to, pieces() ^ fromto, ~us);
      Value minAttacker = VALUE_INFINITE;

      while (attackers)
      {
          Square s = pop_lsb(attackers);
          if (!(extinction_piece_types(color_of(piece_on(s))) & type_of(piece_on(s))))
              minAttacker = std::min(minAttacker, blast & s ? VALUE_ZERO : CapturePieceValue[MG][piece_on(s)]);
      }

      if (minAttacker == VALUE_INFINITE)
          return VALUE_ZERO;

      result += minAttacker;
      if (is_drop_move(m))
          result -= CapturePieceValue[MG][dropped_piece_type(m)];
  }

  // Sum up blast piece values
  bool extinctsUs = false;
  bool extinctsThem = false;
  while (blast)
  {
      Piece bpc = piece_on(pop_lsb(blast));
      if (!extinction_all_piece_types(color_of(bpc)) && (extinction_piece_types(color_of(bpc)) & type_of(bpc)))
      {
          if (color_of(bpc) == us)
              extinctsUs = true;
          else
              extinctsThem = true;
      }
      result += color_of(bpc) == us ? -CapturePieceValue[MG][bpc] : CapturePieceValue[MG][bpc];
  }

  // Evaluate extinctions
  if (!capture(m) && !(blast_on_move() || (blast_on_self_destruct() && is_self_destruct(m))))
  {
      // For quiet moves, the opponent can decide whether to capture or not
      // so they can pick the better of the two
      if (extinctsThem && extinctsUs)
          return VALUE_ZERO;
      if (extinctsThem)
          return std::min(-extinction_value(~us), VALUE_ZERO);
      if (extinctsUs)
          return std::min(extinction_value(us), VALUE_ZERO);
  }
  else
  {
      if (extinctsUs)
          return extinction_value(us);
      if (extinctsThem)
          return -extinction_value(~us);
  }

  return capture(m) || must_capture() || blast_on_move() || (blast_on_self_destruct() && is_self_destruct(m))
      ? result - 1 : std::min(result, VALUE_ZERO);
}


/// Position::see_ge (Static Exchange Evaluation Greater or Equal) tests if the
/// SEE value of move is greater or equal to the given threshold. We'll use an
/// algorithm similar to alpha-beta pruning with a null window.

bool Position::see_ge(Move m, Value threshold) const {
  SimulatedMoveGuard guard(*this, m);

  assert(is_ok(m));

  // Only deal with normal moves, assume others pass a simple SEE
  if (type_of(m) != NORMAL && !is_drop_move(m) && type_of(m) != PIECE_PROMOTION)
      return VALUE_ZERO >= threshold;

  Square from = from_sq(m), to = to_sq(m);

  Bitboard capturedSquares = 0;
  if (capture(m))
  {
      Square captureSq = capture_square(m);
      if (is_ok(captureSq) && piece_on(captureSq) != NO_PIECE)
          capturedSquares |= square_bb(captureSq);
      if (is_jump_capture(m))
          capturedSquares |= jump_capture_mask(from, to);
  }

  // nCheck
  if (check_counting() && color_of(moved_piece(m)) == sideToMove && gives_check(m))
      return true;

  // Atomic explosion SEE
  if (blast_on_capture(moved_piece(m), captured_piece(m)) || blast_on_move() || (blast_on_self_destruct() && is_self_destruct(m)))
      return blast_see(m) >= threshold;

  Piece victim = captured_piece(m);

  // Extinction
  if (extinction_value(~sideToMove) != VALUE_NONE && capturedSquares && !extinction_all_piece_types(~sideToMove))
  {
      Bitboard opponentCaptured = capturedSquares & pieces(~sideToMove);
      bool extinctsTarget = false;
      if (extinction_piece_types(~sideToMove) & ALL_PIECES)
          extinctsTarget = count<ALL_PIECES>(~sideToMove) - popcount(opponentCaptured)
                         <= extinction_piece_count(~sideToMove);
      else
      {
          Bitboard captured = opponentCaptured;
          while (captured && !extinctsTarget)
          {
              Square sq = pop_lsb(captured);
              PieceType pt = type_of(piece_on(sq));
              if (extinction_piece_types(~sideToMove) & piece_set(pt))
                  extinctsTarget = count(~sideToMove, pt)
                                 - popcount(opponentCaptured & pieces(~sideToMove, pt))
                                 <= extinction_piece_count(~sideToMove);
          }
      }
      if (extinctsTarget)
          return extinction_value(~sideToMove) < VALUE_ZERO;
  }

  // Do not evaluate SEE if value would be unreliable
  if (   endgame_eval() == EG_EVAL_MISERE
      || must_capture() || !checking_permitted() || is_gating(m) || count<CLOBBER_PIECE>() == count<ALL_PIECES>())
      return VALUE_ZERO >= threshold;

  // Wrapped topology invalidates the ordinary ray/pin exchange model.
  // Use a neutral fallback until SEE is made topology-aware.
  if (topology_wraps())
      return VALUE_ZERO >= threshold;

  int victimValue = 0;
  for (Bitboard b = capturedSquares; b; )
  {
      Piece captured = piece_on(pop_lsb(b));
      if (captured == NO_PIECE)
          continue;

      int value = PieceValue[MG][captured];
      if (color_of(captured) == color_of(moved_piece(m)) && self_capture(type_of(moved_piece(m))))
          value = -value;
      if (points_counting())
      {
          int signedPts = 0;
          int pts = variant()->piecePoints[type_of(captured)];
          switch (points_rule_captures())
          {
              case POINTS_US:        signedPts =  pts; break;
              case POINTS_THEM:      signedPts = -pts; break;
              case POINTS_OWNER:     signedPts = color_of(captured) == sideToMove ? pts : -pts; break;
              case POINTS_NON_OWNER: signedPts = color_of(captured) == sideToMove ? -pts : pts; break;
              case POINTS_NONE:      signedPts = 0; break;
          }
          if (points_goal() > 0)
          {
              if (points_goal_value() < VALUE_ZERO)
                  signedPts = -signedPts;
              else if (points_goal_value() == VALUE_ZERO)
                  signedPts = 0;
          }
          value += 20 * signedPts;
      }
      victimValue += value;
  }
  // In morph-capture variants, the capturing piece on 'to' may immediately
  // change type, so the first recapture loses the morphed piece value.
  Piece seeMover = moved_piece(m);
  int morphDelta = 0;
  if (   capture_morph()
      && capture(m)
      && victim != NO_PIECE
      && !is_drop_move(m)
      && type_of(m) != CASTLING
      && !is_promotion_move(m)
      && type_of(m) != PIECE_PROMOTION)
  {
      PieceType finalPt = type_of(seeMover);
      if (!(rex_exclusive_morph() && type_of(seeMover) == KING))
          finalPt = type_of(victim);

      PieceType moveMorphType = var->moveMorphPieceType[finalPt];
      if (moveMorphType != NO_PIECE_TYPE)
          finalPt = moveMorphType;

      if (finalPt != type_of(seeMover))
      {
          Piece morphed = make_piece(color_of(seeMover), finalPt);
          morphDelta = PieceValue[MG][morphed] - PieceValue[MG][seeMover];
          seeMover = morphed;
      }
  }

  int swap = victimValue + morphDelta - threshold;
  if (swap < 0)
      return false;

  swap = PieceValue[MG][seeMover] - swap;
  if (swap <= 0)
      return true;

  // Petrification ends SEE
  if (var->petrifyOnCaptureTypes & type_of(moved_piece(m)) && capture(m))
      return false;

  Bitboard occupied = (!is_drop_move(m) ? pieces() ^ from : pieces()) ^ to;
  occupied &= ~capturedSquares;
  if (paired_drop(m))
      occupied ^= secondary_drop_square(m);
  Color stm = color_of(moved_piece(m));
  auto update_attackers = [&](Bitboard occ) {
      Bitboard a = attackers_to(to, occ);
      if (var->flyingGeneral)
      {
          if (a & pieces(stm, KING))
              a |= attacks_bb(stm, ROOK, to, occ & ~pieces(ROOK)) & pieces(~stm, KING);
          if (a & pieces(~stm, KING))
              a |= attacks_bb(~stm, ROOK, to, occ & ~pieces(ROOK)) & pieces(stm, KING);
      }
      if (var->diagonalGeneral)
      {
          if (a & pieces(stm, KING))
              a |= attacks_bb(stm, BISHOP, to, occ & ~pieces(BISHOP)) & pieces(~stm, KING);
          if (a & pieces(~stm, KING))
              a |= attacks_bb(~stm, BISHOP, to, occ & ~pieces(BISHOP)) & pieces(stm, KING);
      }
      return a;
  };

  Bitboard attackers = update_attackers(occupied);
  Bitboard stmAttackers, bb;
  int res = 1;

  // Janggi cannons can not capture each other
  if (type_of(moved_piece(m)) == JANGGI_CANNON && !(attackers & pieces(~stm) & ~pieces(JANGGI_CANNON)))
      attackers &= ~pieces(~stm, JANGGI_CANNON);

  while (true)
  {
      stm = ~stm;
      attackers &= occupied;

      // If stm has no more attackers then give up: stm loses
      if (!(stmAttackers = attackers & pieces(stm)))
          break;

      // Don't allow pinned pieces to attack as long as there are
      // pinners on their original square.
      if (pinners(~stm) & occupied)
          stmAttackers &= ~blockers_for_king(stm);

      // Ignore distant sliders
      if (walling_rule() == DUCK)
          stmAttackers &= attacks_bb<KING>(to) | ~(pieces(BISHOP, ROOK) | pieces(QUEEN));

      if (!stmAttackers)
          break;

      res ^= 1;

      bb = stmAttackers & ~pieces(stm, KING);
      if (bb)
      {
          // Pick the least valuable available attacker among all piece types.
          Square leastSq = lsb(bb);
          int leastValue = CapturePieceValue[MG][piece_on(leastSq)];
          for (Bitboard b = bb & ~square_bb(leastSq); b; )
          {
              Square s = pop_lsb(b);
              int v = CapturePieceValue[MG][piece_on(s)];
              if (v < leastValue)
              {
                  leastValue = v;
                  leastSq = s;
              }
          }

          if ((swap = leastValue - swap) < res)
              break;

          occupied ^= square_bb(leastSq);
          attackers = update_attackers(occupied);
      }

      else // KING
           // If we "capture" with the king but opponent still has attackers,
           // reverse the result.
          return (attackers & ~pieces(stm)) ? res ^ 1 : res;
  }

  return bool(res);
}

/// Position::is_optional_game_end() tests whether the position may end the game by
/// 50-move rule, by repetition, or a variant rule that allows a player to claim a game result.

bool Position::n_fold_game_end(Value& result, int ply, int target) const {

  if (target <= 0)
      return false;

  int end = captures_to_hand() ? st->pliesFromNull : std::min(st->rule50, st->pliesFromNull);

  if (var->chasingRule == ALL_ATTACKS_CHASING)
  {
      bool attacked[COLOR_NB] = {};
      bool perpetual[COLOR_NB] = { var->perpetualCheckIllegal, var->perpetualCheckIllegal };
      bool mutualJitto = true;
      StateInfo* cycle = st;
      int cnt = 1;
      for (int i = 2; i <= end; i += 2)
      {
          for (Color mover : { ~sideToMove, sideToMove })
          {
              attacked[mover] |= bool(cycle->chased);
              perpetual[mover] &= cycle->jcsaCheck;
              Move move = cycle->move;
              mutualJitto &= is_pass(move)
                          || (is_two_leg(move) && from_sq(move) == to_sq(move)
                              && !cycle->captured.piece && !cycle->extraCaptured.piece);
              cycle = cycle->previous;
          }
          // Jitto can repeat a position after only two plies. JCSA attacks
          // need occur somewhere in the cycle, not against the same victim.
          if (cycle->key == st->key && ++cnt >= target)
          {
              Value value = var->nFoldValue.get(sideToMove);
              if (perpetual[WHITE] || perpetual[BLACK])
                  value = perpetual[sideToMove] ? (perpetual[~sideToMove] ? VALUE_DRAW : -VALUE_MATE)
                                               : VALUE_MATE;
              else if (attacked[WHITE] != attacked[BLACK])
                  value = attacked[sideToMove] ? -VALUE_MATE : VALUE_MATE;
              else if (mutualJitto)
                  value = -VALUE_MATE;
              result = convert_mate_value(value, ply);
              if (result == VALUE_DRAW && var->materialCounting)
                  result = convert_mate_value(material_counting_result(), ply);
              return true;
          }
      }
      return false;
  }

  if (end < 4)
      return false;

  StateInfo* stp = st->previous->previous;
  int cnt = 0;
  // Perpetual-check repetition follows the variant's royal pieces: a check of
  // a pseudo-royal (e.g. Sho-Shogi's crown prince) counts the same as a check
  // of the king. Use broad check state, not only evasion-required checks.
  bool perpetualThem = var->perpetualCheckIllegal && st->checkersBB && stp->checkersBB;
  bool perpetualUs = var->perpetualCheckIllegal && st->previous->checkersBB && stp->previous->checkersBB;
  Bitboard chaseThem = undo_move_board(st->chased, st->previous->move) & stp->chased;
  Bitboard chaseUs = undo_move_board(st->previous->chased, stp->move) & stp->previous->chased;
  int moveRepetition = var->moveRepetitionIllegal
                        && type_of(st->move) == NORMAL
                        && !st->previous->checkersBB && !stp->previous->checkersBB
                        && (board_bb(~side_to_move(), type_of(piece_on(to_sq(st->move)))) & board_bb(side_to_move(), KING))
                        ? (stp->move == reverse_move(st->move) ? 2 : is_pass(stp->move) ? 1 : 0) : 0;

  for (int i = 4; i <= end; i += 2)
  {
      // Janggi repetition rule
      if (moveRepetition > 0)
      {
          if (i + 1 <= end && stp->previous->previous->previous->checkersBB)
              moveRepetition = 0;
          else if (moveRepetition < 4)
          {
              if (stp->previous->previous->move == reverse_move((moveRepetition == 1 ? st : stp)->move))
                  moveRepetition++;
              else
                  moveRepetition = 0;
          }
          else
          {
              assert(moveRepetition == 4);
              if (!stp->previous->previous->captured.piece && from_sq(stp->move) == to_sq(stp->previous->previous->move))
              {
                  result = VALUE_MATE;
                  return true;
              }
              else
                  moveRepetition = 0;
          }
      }
      // Chased pieces are empty when there is no previous move
      if (i != st->pliesFromNull)
          chaseThem = undo_move_board(chaseThem, stp->previous->move) & stp->previous->previous->chased;
      stp = stp->previous->previous;
      perpetualThem &= bool(stp->checkersBB);

      // Return a draw score if a position repeats once earlier but strictly
      // after the root, or repeats twice before or at the root.
      if (   stp->key == st->key
          && ++cnt + 1 >= (ply > i && !moveRepetition && !chaseUs && !chaseThem && !perpetualUs && !perpetualThem ? 2 : target))
      {
          result = convert_mate_value(  (perpetualThem || perpetualUs) ? (!perpetualUs ? VALUE_MATE : !perpetualThem ? -VALUE_MATE : VALUE_DRAW)
                                      : (chaseThem || chaseUs) ? (!chaseUs ? VALUE_MATE : !chaseThem ? -VALUE_MATE : VALUE_DRAW)
                                      : var->nFoldValue.get(sideToMove), ply);
          if (result == VALUE_DRAW && var->materialCounting)
              result = convert_mate_value(material_counting_result(), ply);
          return true;
      }

      if (i + 1 <= end)
      {
          perpetualUs &= bool(stp->previous->checkersBB);
          chaseUs = undo_move_board(chaseUs, stp->move) & stp->previous->chased;
      }
  }

  return false;
}

bool Position::is_optional_game_end(Value& result, int ply, int countStarted) const {

  // n-move rule
  if (n_move_rule() && st->rule50 > (2 * n_move_rule() - 1) && (!evasion_checkers() || has_legal_move_ignoring_immediate_end())
      // A mated side must not escape into a move-count draw. Evasion state
      // tracks royal checks only, so without the pseudo-royal half atomic
      // mates on the 50th move were scored as draws (upstream #1054);
      // stalemate_value() already reports those mates once the count draw
      // is out of the way. Check !pseudo_royal_types() before calling
      // has_legal_move_ignoring_immediate_end() so non-pseudo-royal variants
      // short-circuit without generating legal moves.
      && (!pseudo_royal_types() || !checked_pseudo_royals(sideToMove) || has_legal_move_ignoring_immediate_end()))
  {
      int offset = 0;
      if (var->chasingRule == AXF_CHASING && st->pliesFromNull >= 20)
      {
          int end = std::min(st->rule50, st->pliesFromNull);
          StateInfo* stp = st;
          int checkThem = bool(stp->evasionCheckersBB);
          int checkUs = bool(stp->previous->evasionCheckersBB);
          for (int i = 2; i < end; i += 2)
          {
              stp = stp->previous->previous;
              checkThem += bool(stp->evasionCheckersBB);
              checkUs += bool(stp->previous->evasionCheckersBB);
          }
          offset = 2 * std::max(std::max(checkThem, checkUs) - 10, 0) + 20 * (CurrentProtocol == UCCI || CurrentProtocol == UCI_CYCLONE);
      }
      if (st->rule50 - offset > (2 * n_move_rule() - 1))
      {
          result = var->materialCounting ? convert_mate_value(material_counting_result(), ply) : VALUE_DRAW;
          return true;
      }
  }

  if (n_fold_game_end(result, ply, n_fold_rule()))
      return true;

  // counting rules
  if (   counting_rule()
      && st->countingLimit
      && counting_ply(countStarted) > counting_limit(countStarted)
      && (!evasion_checkers() || has_legal_move_ignoring_immediate_end()))
  {
      result = VALUE_DRAW;
      return true;
  }

  // sittuyin stalemate due to optional promotion (3.9 c.7)
  if (   sittuyin_promotion()
      && count<ALL_PIECES>(sideToMove) == 2
      && count<PAWN>(sideToMove) == 1
      && !evasion_checkers())
  {
      bool promotionsOnly = true;
      for (const auto& m : MoveList<LEGAL>(*this))
          if (!is_promotion_move(m))
          {
              promotionsOnly = false;
              break;
          }
      if (promotionsOnly)
      {
          result = VALUE_DRAW;
          return true;
      }
  }

  return false;
}

/// Position::sole_pseudo_royal_mated() tests the Chu/Dai Shogi mate rule for
/// no-check royal games: the side to move has exactly one remaining royal
/// candidate, it is attacked, and no legal reply saves it. Replies are
/// saving when they capture the last enemy royal (winning outright), leave
/// the mover with more than one royal (either may then be sacrificed), or
/// leave the sole royal unattacked. Unrelated moves elsewhere do not defeat
/// mate. Generates NON_EVASIONS plus legal() instead of LEGAL so the probe
/// cannot recurse through is_immediate_game_end().

bool Position::sole_pseudo_royal_mated() const {
  if (!allow_checks() || pseudo_royal_value() == VALUE_NONE || !pseudo_royal_types())
      return false;
  Bitboard royals = st->pseudoRoyalCandidates & pieces(sideToMove);
  if (!royals || more_than_one(royals))
      return false;
  Square royal = lsb(royals);
  if (!attackers_to(royal, ~sideToMove))
      return false;
  for (const auto& m : MoveList<NON_EVASIONS>(*this))
  {
      if (!legal(m) || virtual_drop(m))
          continue;
      StateInfo nextState;
      ScopedProbeMove probe(*this, m, nextState);
      Color mover = ~sideToMove;
      // Capturing the last enemy royal wins outright. pseudoRoyals is a subset
      // of the candidates, so the candidate test alone is the royal-loss test.
      if (!(pieces(sideToMove) & st->pseudoRoyalCandidates))
          return false;
      Bitboard ours = st->pseudoRoyalCandidates & pieces(mover);
      if (!ours)
          continue;
      if (more_than_one(ours))
          return false;
      if (!attackers_to(lsb(ours), sideToMove))
          return false;
  }
  return true;
}

bool Position::is_direct_royal_piece(Piece piece) const {

  if (piece == NO_PIECE)
      return false;
  Color capturedColor = color_of(piece);
  PieceType capturedType = type_of(piece);
  // In multi-royal capture variants a physical king is only one of the
  // remaining royal candidates. Let the pseudo-royal loss rule decide
  // when the last candidate has been removed.
  bool capturedRoyal = capturedType == KING
                    && !(pseudo_royal_types() & piece_set(KING));

  if (!capturedRoyal && !(pseudo_royal_types() & piece_set(capturedType))
      && king_type() != NO_PIECE_TYPE && capturedType == king_type())
  {
      // If the variant does not use physical KING pieces, capturing the
      // king_type() piece is itself a direct royal capture.
      // Otherwise require that side's physical KING to be gone.
      const bool usesPhysicalKings = count(WHITE, KING) + count(BLACK, KING) > 0;
      capturedRoyal = !usesPhysicalKings || count(capturedColor, KING) == 0;
  }

  return capturedRoyal;
}

bool Position::is_direct_royal_capture(const ReversiblePieceOnSquare& victim) const {
  return is_direct_royal_piece(victim.piece.piece);
}

bool Position::valid_en_passant_square(Square epSquare, Color stm) const {
  if (epSquare == SQ_NONE
      || !(var->enPassantRegion[stm] & epSquare)
      || (st->holeSquares & epSquare))
      return false;

  // Non-standard en passant rules do not require the usual pawn geometry.
  if (!var->fastAttacks || (var->enPassantTypes[stm] & ~piece_set(PAWN)))
      return true;

  Square gateBehind = pawn_step(epSquare, stm, 1);
  bool behindSquareAllowed = false;
  if (is_ok(gateBehind) && file_of(gateBehind) <= max_file() && rank_of(gateBehind) <= max_rank())
  {
      behindSquareAllowed = !((pieces(WHITE) | pieces(BLACK)) & gateBehind);
      if (!behindSquareAllowed)
      {
          PieceType forcedGate = forced_gating_type(~stm, PAWN);
          behindSquareAllowed = forcedGate != NO_PIECE_TYPE
                             && piece_on(gateBehind) == make_piece(~stm, forcedGate);
      }
  }

  Square front1 = pawn_step(epSquare, ~stm, 1);
  Square front2 = pawn_step(epSquare, ~stm, 2);
  bool front1_ok = is_ok(front1) && file_of(front1) <= max_file() && rank_of(front1) <= max_rank();
  bool front2_ok = is_ok(front2) && file_of(front2) <= max_file() && rank_of(front2) <= max_rank();
  bool jumpedEnPassant = potions_enabled() && (pieces(~stm) & epSquare);

  return (pawn_attacks_bb(~stm, epSquare) & pieces(stm, PAWN))
      && ((front1_ok && (pieces(~stm, PAWN) & front1))
          || (front2_ok && (pieces(~stm, PAWN) & front2)))
      && (!((pieces(WHITE) | pieces(BLACK)) & epSquare) || jumpedEnPassant)
      && behindSquareAllowed;
}

bool Position::was_crushed(Color c, PieceType pt) const {
  for (int i = 0; i < st->crushedCount; ++i)
  {
      const Piece crushed = st->crushedPieceStates[i].piece();
      if (color_of(crushed) == c && type_of(crushed) == pt)
          return true;
  }
  return false;
}

bool Position::extinction_met(Color c, Color claimSide) const {

  if (var->extinctionValue.get(c) == VALUE_NONE)
      return false;
  PieceSet extinctTargets = extinction_piece_types(c);
  PieceSet mustAppear = extinction_must_appear();
  if (!blast_on_capture())
      extinctTargets &= ~pseudo_royal_types();
  if ((mustAppear & piece_set(ALL_PIECES)) && !(st->extinctionSeen[c] & piece_set(ALL_PIECES)))
      return false;

  bool allTypesExtinct = true;
  bool anyTypeExtinct = false;
  bool sawEligibleType = false;
  for (PieceSet ps = extinctTargets; ps;)
  {
      PieceType pt = pop_lsb(ps);
      if (!(mustAppear & piece_set(ALL_PIECES))
          && (mustAppear & piece_set(pt)) && !(st->extinctionSeen[c] & piece_set(pt)))
      {
          allTypesExtinct = false;
          continue;
      }
      sawEligibleType = true;
      bool extinct = count_with_hand(c, pt) <= extinction_piece_count(c)
                  && count_with_hand(~c, pt) >= extinction_opponent_piece_count(c)
                     + (extinction_claim() && c == claimSide);
      anyTypeExtinct |= extinct;
      allTypesExtinct &= extinct;
  }
  return sawEligibleType && (extinction_all_piece_types(c) ? allTypesExtinct : anyTypeExtinct);
}

bool Position::flag_game_end(Value& result, int ply, Color stm) const {
  // Capture-the-flag results are based on the current board: with flagPieceSafe,
  // an unsafe flag is not a win, but can become one after the opponent's move.
  // This matches Dobutsu's rule that Try wins only when the Lion cannot be
  // immediately captured (https://joshi-shogi.com/5965/) and Squatter's
  // repeated safe-goal check (https://github.com/yagu0/vchess/blob/master/client/src/variants/Squatter1.js).
  // If both sides meet their safe-goal condition, including the required count,
  // neither has priority; adjudicate the simultaneous result as a draw.
  if (var->flagPieceSafe && flag_reached(WHITE) && flag_reached(BLACK))
  {
      result = VALUE_DRAW;
      return true;
  }
  // With flagMove, the side that reached the goal must remain eligible after
  // the opponent's extra move. flag_reached() applies flagPieceSafe here too.
  if ((flag_move() || var->flagPieceSafe) && flag_reached(stm))
  {
      result = stm == WHITE && flag_reached(BLACK) ? VALUE_DRAW : mate_in(ply);
      return true;
  }
  // Without flagMove, a safe goal is an immediate win. With flagMove, only
  // retain the existing king-only shortcut for positions where the opponent
  // cannot legally reach their goal on the extra move (Racing Kings).
  if (   (!flag_move() || (flag_piece_types(stm) == piece_set(KING) && !allow_checks())) // king-only shortcut is invalid when kings are capturable
       && flag_reached(~stm))
  {
      bool gameEnd = true;
      // Check whether king can move to CTF zone (racing kings) to draw
      if (   flag_move() && stm == BLACK && !evasion_checkers() && count<KING>(stm)
          && (flag_region(stm) & attacks_from(stm, KING, square<KING>(stm))))
      {
          assert(flag_piece_types(stm) == piece_set(KING));
          for (const auto& m : MoveList<NON_EVASIONS>(*this))
              if (type_of(moved_piece(m)) == KING && (flag_region(stm) & to_sq(m)) && legal(m))
              {
                  gameEnd = false;
                  break;
              }
      }
      if (gameEnd)
      {
          result = mated_in(ply);
          return true;
      }
  }
  return false;
}

bool Position::castling_win_game_end(Value& result, int ply, Color stm) const {
  // Castle chess
  if (var->castlingWins)
  {
      if (st->pliesFromNull > 0 && type_of(st->move) == CASTLING)
      {
          // check for victory first, because castling also removes castling rights.
          CastlingRights justCastled = ~stm & ((from_sq(st->move) < to_sq(st->move)) ? KING_SIDE : QUEEN_SIDE);
          if (var->castlingWins & justCastled)
          {
              result = mated_in(ply);
              return true;
          }
      }
      // We check the opponent side first, because a rook capturing a rook could remove both sides castling rights,
      // which should likely be seen as losing, analogous to extinction rules.
      for (Color c : { ~stm, stm })
          if ((c & var->castlingWins) && !(c & var->castlingWins & st->castlingRights))
          {
              // player permanently losing castling rights. either through moving a castling piece,
              // or having their rook captured.
              result = c == stm ? mated_in(ply) : mate_in(ply);
              return true;
          }
  }
  return false;
}

bool Position::points_game_end(Value& result, int ply, Color stm) const {
  if (points_counting() && points_goal() > 0)
  {
      //Handle the case where both players met the goal.
      if (st->pointsCount[~stm]>=points_goal() && st->pointsCount[stm]>=points_goal())
      {
          if (st->pointsCount[~stm] != st->pointsCount[stm])
          {
              if (var->pointsGoalSimulValueByMostPoints != VALUE_DRAW)
              {
                  // The most-points policy rules on ending, from the perspective of the player with most points.
                  result = convert_mate_value(
                    st->pointsCount[~stm] > st->pointsCount[stm] ?
                    -var->pointsGoalSimulValueByMostPoints : var->pointsGoalSimulValueByMostPoints, ply);
                  return true;
              }
          }
          // If the points are tied, or the most-points policy would draw, use the mover policy when provided.
          if (var->pointsGoalSimulValueByMover != VALUE_NONE)
          {
              result = convert_mate_value(-var->pointsGoalSimulValueByMover, ply);
              return true;
          }
          result = convert_mate_value(VALUE_DRAW, ply);
          return true;
      }
      //Finally, rule on the simple cases.
      if (st->pointsCount[~stm]>=points_goal())
      {
          result = convert_mate_value(-var->pointsGoalValue, ply);
          return true;
      }
      if (st->pointsCount[stm]>=points_goal())
      {
          result = convert_mate_value(var->pointsGoalValue, ply);
          return true;
      };
  };
  return false;
}

bool Position::connection_game_end(Value& result, int ply, Color stm) const {
  if (!var->hasConnectionAdjudication)
      return false;
  auto wrapped_step = [&](Square cur, Direction d, Square& next) {
      auto [dr, df] = decode_direction(d);
      return wrapped_destination_square(cur, df, dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next);
  };

  auto has_connect_goal = [&](Color c) {
      const auto& goal = connect_piece_goal_types(c);
      if (goal.empty())
          return false;

      const bool matchColor = !connect_goal_by_type();

      // By default, a side's typed goal uses that side's pieces.  With
      // connectGoalByType, the goal is type-scoped instead, so pieces of
      // either color may complete the configured sequence.
      const bool palindrome = std::equal(goal.begin(), goal.end(), goal.rbegin());

      if (!var->connectLines.empty())
      {
          for (const auto& line : var->connectLines)
          {
              if (line.size() < goal.size())
                  continue;
              for (size_t off = 0; off + goal.size() <= line.size(); ++off)
              {
                  bool forward = true;
                  bool reverse = !palindrome;
                  for (size_t i = 0; i < goal.size() && (forward || reverse); ++i)
                  {
                      if (forward)
                      {
                          Piece forwardPc = piece_on(line[off + i]);
                          forward = forwardPc != NO_PIECE
                                 && type_of(forwardPc) == goal[i]
                                 && (!matchColor || color_of(forwardPc) == c);
                      }
                      if (reverse)
                      {
                          Piece reversePc = piece_on(line[off + goal.size() - 1 - i]);
                          reverse = reversePc != NO_PIECE
                                 && type_of(reversePc) == goal[i]
                                 && (!matchColor || color_of(reversePc) == c);
                      }
                  }
                  if (forward || reverse)
                      return true;
              }
          }
          return false;
      }

      if (topology_wraps())
      {
          for (Direction d : var->connectDirections)
          {
              Bitboard candidates = matchColor ? pieces(c, goal.front()) : pieces(goal.front());
              while (candidates)
              {
                  Square s = pop_lsb(candidates);

                  auto matches = [&](Direction dir, const std::vector<PieceType>& sequence) {
                      Square cur = s;
                      for (size_t i = 1; i < sequence.size(); ++i)
                      {
                          Square next = SQ_NONE;
                          if (!wrapped_step(cur, dir, next) || next == s)
                              return false;
                          Piece nextPc = piece_on(next);
                          if (nextPc == NO_PIECE
                              || type_of(nextPc) != sequence[i]
                              || (matchColor && color_of(nextPc) != c))
                              return false;
                          cur = next;
                      }
                      return true;
                  };

                  if (matches(d, goal) || (!palindrome && matches(-d, goal)))
                      return true;
              }
          }
          return false;
      }

      for (Direction d : var->connectDirections)
      {
          for (int pass = 0; pass < (palindrome ? 1 : 2); ++pass)
          {
              Direction dir = pass ? -d : d;
              Bitboard starts = matchColor ? pieces(c, goal.front()) : pieces(goal.front());
              while (starts)
              {
                  Square s = pop_lsb(starts);
                  Bitboard cur = square_bb(s);
                  bool matched = true;
                  for (size_t i = 1; i < goal.size(); ++i)
                  {
                      cur = shift(dir, cur);
                      Piece pc = cur ? piece_on(lsb(cur)) : NO_PIECE;
                      if (pc == NO_PIECE
                          || type_of(pc) != goal[i]
                          || (matchColor && color_of(pc) != c))
                      {
                          matched = false;
                          break;
                      }
                  }
                  if (matched)
                      return true;
              }
          }
      }
      return false;
  };

  auto has_connect_n_line = [&](Color c, int targetN) {
      Bitboard eligible = 0;
      for (PieceSet ps = connect_piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          eligible |= connect_goal_by_type() ? pieces(pt) : pieces(c, pt);
      }

      if (targetN < 2 || popcount(eligible) < targetN)
          return false;

      if (!var->connectLineMasks.empty())
      {
          for (size_t i = 0; i < var->connectLineMasks.size(); ++i)
              if (var->connectLines[i].size() == size_t(targetN)
                  && (eligible & var->connectLineMasks[i]) == var->connectLineMasks[i])
                  return true;
          return false;
      }

      if (topology_wraps())
      {
          const int maxSteps = popcount(board_bb());
          for (Direction d : var->connectDirections)
          {
              Bitboard starts = eligible;
              while (starts)
              {
                  Square start = pop_lsb(starts), cur = start;
                  int steps = 1;
                  while (steps < targetN && steps < maxSteps)
                  {
                      Square next = SQ_NONE;
                      if (!wrapped_step(cur, d, next) || next == start || !(eligible & square_bb(next)))
                          break;
                      cur = next;
                      ++steps;
                  }
                  if (steps >= targetN)
                      return true;
              }
          }
          return false;
      }

      for (Direction d : var->connectDirections)
      {
          Bitboard line = eligible;
          for (int i = 1; i < targetN && line; ++i)
              line &= shift(d, line);
          if (line)
              return true;
      }
      return false;
  };

  auto check_connection_adjudications = [&](Color c) {
      Bitboard eligible = 0;
      for (PieceSet ps = connect_piece_types(); ps;)
      {
          PieceType pt = pop_lsb(ps);
          eligible |= connect_goal_by_type() ? pieces(pt) : pieces(c, pt);
      }

      // Connect-n
      int targetN = connect_n() == -1 ? popcount(eligible) : connect_n();
      if (var->materialCounting != CONNECT_N_COUNT && (connect_n() != 0) && (targetN >= 2) && (popcount(eligible) >= targetN))
          if (has_connect_n_line(c, targetN))
              return true;

      auto connected_regions = [&](Bitboard region1, Bitboard region2, Bitboard region3 = 0) {
          Bitboard region1Pieces = region1 & eligible;
          Bitboard region2Pieces = region2 & eligible;
          Bitboard region3Pieces = region3 & eligible;

          if (!region1Pieces || !region2Pieces || (region3 && !region3Pieces))
              return false;

          Bitboard visited = 0;

          while (Bitboard frontierStart = region1Pieces & ~visited)
          {
              Bitboard frontier = frontierStart & -frontierStart;
              Bitboard current = frontier;
              bool hitsRegion2 = bool(frontier & region2Pieces);
              bool hitsRegion3 = !region3 || bool(frontier & region3Pieces);
              if (hitsRegion2 && hitsRegion3)
                  return true;

              while (frontier)
              {
                  Bitboard newBitboard = weak_connection_expansion(*this, frontier, eligible, c) & ~current;
                  if (!newBitboard)
                      break;

                  current |= newBitboard;
                  hitsRegion2 |= bool(newBitboard & region2Pieces);
                  hitsRegion3 |= !region3 || bool(newBitboard & region3Pieces);
                  if (hitsRegion2 && hitsRegion3)
                      return true;

                  frontier = newBitboard;
              }

              visited |= current;
          }

          return false;
      };

      if (connected_regions(var->connectRegion1[c], var->connectRegion2[c], var->connectRegion3[c]))
          return true;

      int targetNxN = connect_nxn();
      if (targetNxN == -1)
      {
          int count = popcount(eligible);
          int s = int(std::sqrt(count));
          if (s >= 2 && s * s == count)
              targetNxN = s;
          else
              targetNxN = 0;
      }
      if (targetNxN > 0 && popcount(eligible) >= targetNxN * targetNxN)
      {
          if (topology_wraps())
          {
              const int n = targetNxN;
              const int files = int(max_file()) + 1;
              const int ranks = int(max_rank()) + 1;

              if (files >= n && ranks >= n)
              {
                  Bitboard starts = eligible;
                  while (starts)
                  {
                      Square start = pop_lsb(starts);
                      bool fits = true;

                      for (int dr = 0; dr < n && fits; ++dr)
                          for (int df = 0; df < n; ++df)
                          {
                              Square sq = SQ_NONE;
                              if (!wrapped_destination_square(start, df, dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), sq)
                                  || !(eligible & square_bb(sq)))
                              {
                                  fits = false;
                                  break;
                              }
                          }

                      if (fits)
                          return true;
                  }
              }
          }
          else
          {
              Bitboard connectors = eligible;
              for (int i = 1; i < targetNxN && connectors; i++)
                  connectors &= shift<SOUTH>(connectors) & shift<EAST>(connectors) & shift<SOUTH_EAST>(connectors);
              if (connectors)
                  return true;
          }
      }

      // Collinear-n
      int targetCollinear = collinear_n() == -1 ? popcount(eligible) : collinear_n();
      if ((collinear_n() != 0) && (targetCollinear >= 2) && (popcount(eligible) >= targetCollinear)) {
          if (topology_wraps()) {
              const int maxSteps = popcount(board_bb());

              for (Direction d : var->connectDirections) {
                  Bitboard visitedLine = 0;
                  Bitboard starts = board_bb();
                  while (starts) {
                      Square s = pop_lsb(starts);
                      if (visitedLine & square_bb(s))
                          continue;

                      int cnt = 0;
                      Square cur = s;
                      for (int steps = 0; steps < maxSteps; ++steps) {
                          visitedLine |= square_bb(cur);
                          if (eligible & square_bb(cur))
                              ++cnt;
                          Square next = SQ_NONE;
                          if (!wrapped_step(cur, d, next) || next == s)
                              break;
                          cur = next;
                      }
                      if (cnt >= targetCollinear)
                          return true;
                  }
              }
          } else {
              for (Direction d : var->connectDirections) {
                  // Line starts: on-board squares with no on-board predecessor along d.
                  Bitboard starts = board_bb() & ~shift(d, board_bb());
                  while (starts) {
                      Square s = pop_lsb(starts);
                      int cnt = 0;
                      for (Bitboard cur = square_bb(s); cur; cur = shift(d, cur) & board_bb()) {
                          if (cur & eligible) {
                              ++cnt;
                          }
                      }
                      if (cnt >= targetCollinear)
                          return true;
                  }
              }
          }
      }

      // Connect-Group
      if (connect_group() != 0) {
          const auto& connectDirs = getConnectDirections();
          if (connect_group() == -1) {
              int totalPlayerPieces = popcount(eligible);
              if (totalPlayerPieces > 0) {
                  Bitboard connected = eligible & -eligible;
                  Bitboard frontier = connected;

                  if (!topology_wraps()) {
                      while (frontier) {
                          Bitboard expanded = 0;
                          for (Direction d : connectDirs)
                              expanded |= (shift(d, frontier) | shift(-d, frontier)) & eligible;
                          expanded &= ~connected;
                          frontier = expanded;
                          connected |= expanded;
                      }
                  } else {
                      Bitboard visited = connected;
                      std::deque<Square> q;
                      q.push_back(lsb(connected));

                      while (!q.empty()) {
                          Square s = q.front();
                          q.pop_front();

                          for (Direction d : connectDirs) {
                              Square next_sq = SQ_NONE;
                              auto [dr, df] = decode_direction(d);
                              for (int sign : {1, -1}) {
                                  if (!wrapped_destination_square(s, sign * df, sign * dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next_sq))
                                      continue;
                                  if (!(square_bb(next_sq) & eligible) || (square_bb(next_sq) & visited))
                                      continue;
                                  visited |= next_sq;
                                  connected |= next_sq;
                                  q.push_back(next_sq);
                              }
                          }
                      }
                  }

                  if (popcount(connected) == totalPlayerPieces)
                      return true;
              }
          } else {
              int targetGroupSize = connect_group();
              int totalPlayerPieces = popcount(eligible);
              if (targetGroupSize > 0 && totalPlayerPieces >= targetGroupSize) {
                  Bitboard visited = 0;
                  if (!topology_wraps()) {
                      while (eligible & ~visited) {
                          Bitboard group = eligible & ~visited;
                          group &= -group;
                          Bitboard frontier = group;

                          while (frontier && popcount(group) < targetGroupSize) {
                              Bitboard expanded = 0;
                              for (Direction d : connectDirs)
                                  expanded |= shift(d, frontier) | shift(-d, frontier);
                              expanded &= eligible & ~group;
                              group |= expanded;
                              frontier = expanded;
                          }

                          if (popcount(group) >= targetGroupSize)
                              return true;
                          visited |= group;
                      }
                  } else {
                      while (eligible & ~visited) {
                          Square start_sq = lsb(eligible & ~visited);
                          std::deque<Square> q;

                          q.push_back(start_sq);
                          visited |= square_bb(start_sq);
                          int group_size = 0;

                          while (!q.empty()) {
                              Square s = q.front();
                              q.pop_front();
                              if (++group_size >= targetGroupSize)
                                  return true;

                              for (Direction d : connectDirs) {
                                  Square next_sq = SQ_NONE;
                                  auto [dr, df] = decode_direction(d);
                                  for (int sign : {1, -1}) {
                                      if (!wrapped_destination_square(s, sign * df, sign * dr, max_file(), max_rank(), wraps_files(), wraps_ranks(), next_sq))
                                          continue;

                                      Bitboard next = square_bb(next_sq);
                                      if ((next & eligible) && !(next & visited)) {
                                          visited |= next;
                                          q.push_back(next_sq);
                                      }
                                  }
                              }
                          }
                      }
                  }
              }
          }
      }

      return false;
  };

  auto connection_met = [&](Color c) {
      return has_connect_goal(c) || check_connection_adjudications(c);
  };

  // Pousse uses the number of completed straights as its connection result.
  // A position ends as soon as one color has strictly more straights than the
  // other; equal counts remain playable.  This is distinct from ordinary
  // connect-N, where either side completing one line is sufficient.
  if (var->materialCounting == CONNECT_N_COUNT && connect_n() != 0)
  {
      int whiteLines = connect_line_count(WHITE);
      int blackLines = connect_line_count(BLACK);
      if (whiteLines != blackLines)
      {
          result = convert_mate_value(material_counting_result(), ply);
          return true;
      }
  }

  bool prevMoverConnected = connection_met(~stm);
  if (var->connectNForfeit
      && has_connect_n_line(~stm, var->connectNForfeit)
      && !has_connect_n_line(~stm, connect_n()))
  {
      result = convert_mate_value(VALUE_MATE, ply);
      return true;
  }
  // Without mechanics that complete the opponent's connection (see
  // Variant::connectionMoverOnly), only the mover's side can have changed,
  // except at the initial position, which has no mover.
  bool stmConnected = (!var->connectionMoverOnly || st->pliesFromNull == 0)
                      && connection_met(stm);
  if (prevMoverConnected && stmConnected)
  {
      if (var->connectGoalSimulValueByMover != VALUE_NONE)
      {
          result = convert_mate_value(-var->connectGoalSimulValueByMover, ply);
          return true;
      }
      result = convert_mate_value(VALUE_DRAW, ply); // default is draw
      return true;
  }
  if (prevMoverConnected)
  {
      result = convert_mate_value(-connect_value(), ply);
      return true;
  }
  if (stmConnected)
  {
      result = convert_mate_value(connect_value(), ply);
      return true;
  }
  return false;
}

/// Position::is_immediate_game_end() tests whether the position ends the game
/// immediately by a variant rule, i.e., there are no more legal moves.
/// It does not detect stalemates.

bool Position::is_immediate_game_end(Value& result, int ply) const {

  // Direct royal capture ends the game immediately in capture-the-royal flows.
  // Some variants (e.g. Xiangqi/Janggi) use king_type() as movement semantics
  // while the actual royal piece on board remains KING, so avoid treating
  // non-royal king_type captures (e.g. advisors) as immediate game end.
  // Two-leg moves can capture on the bend (st->extraCaptured) as well as the
  // destination (st->captured): a physical royal on either victim square ends
  // the game, e.g. an igui (from -> king -> from) or hit-and-run royal capture.
  for (int victimIdx = 0; victimIdx < 2; ++victimIdx)
  {
      const ReversiblePieceOnSquare& victim =
          victimIdx == 0 ? st->captured : st->extraCaptured;
      if (!is_direct_royal_capture(victim))
          continue;
      Color capturedColor = color_of(victim.piece.piece);
      result = capturedColor == sideToMove ? mated_in(ply) : mate_in(ply);
      return true;
  }

  // Laser destruction of a royal KING also ends the game immediately.
  // fire_laser() records destroyed pieces in bycatchSquares/bycatchPieces,
  // not in st->captured/extraCaptured. Transformed (stacked) or blast-promoted
  // pieces keep a live piece on the square and are excluded.
  if (laser_game())
  {
      bool destroyedRoyal[COLOR_NB] = { false, false };
      Bitboard destroyed = st->bycatchSquares
                         & ~(st->laserTransformedSquares | st->blastPromotedSquares);
      while (destroyed)
      {
          Square sq = pop_lsb(destroyed);
          Piece bpc = st->bycatchPieces[sq].piece();
          if (bpc == NO_PIECE)
              continue;
          PieceType destroyedType = type_of(bpc);
          Color destroyedColor = color_of(bpc);
          bool isRoyal = destroyedType == KING
                      && !(pseudo_royal_types() & piece_set(KING));
          if (!isRoyal && !(pseudo_royal_types() & piece_set(destroyedType))
              && king_type() != NO_PIECE_TYPE && destroyedType == king_type())
          {
              const bool usesPhysicalKings = count(WHITE, KING) + count(BLACK, KING) > 0;
              isRoyal = !usesPhysicalKings || count(destroyedColor, KING) == 0;
          }
          if (isRoyal)
              destroyedRoyal[destroyedColor] = true;
      }
      if (destroyedRoyal[WHITE] && destroyedRoyal[BLACK])
      {
          result = VALUE_DRAW;
          return true;
      }
      if (destroyedRoyal[WHITE] || destroyedRoyal[BLACK])
      {
          result = destroyedRoyal[sideToMove] ? mated_in(ply) : mate_in(ply);
          return true;
      }
  }

  // Pseudo-royal loss
  // Some variants transfer royal status across a family of piece types.
  // If a special capture removes the current pseudo-royal, the game ends
  // immediately only once the side has no remaining candidate pieces that can
  // still become pseudo-royal later in the game.
  if (pseudo_royal_value() != VALUE_NONE)
      for (Color c : { ~sideToMove, sideToMove })
          if (!(st->pseudoRoyals & pieces(c)) && popcount(pieces(c) & st->pseudoRoyalCandidates) == 0)
          {
              result = c == sideToMove ? pseudo_royal_value(ply) : -pseudo_royal_value(ply);
              return true;
          }

  // Sole-royal mate for no-check royal games (Chu/Dai Shogi): the sole
  // remaining royal is attacked and no legal reply saves it. Unrelated
  // moves elsewhere do not defeat mate.
  if (sole_pseudo_royal_mated())
  {
      result = pseudo_royal_value(ply);
      return true;
  }

  // Baring is checked only at material exhaustion: one side has no live
  // non-royal pieces and the other has exactly one. A promoted exempt piece
  // qualifies; dead pieces on their final rank do not.
  if (var->bareKingRule)
  {
      // A shogi knight is intrinsically immobile on the last two ranks, all
      // other dead types on the final rank.
      auto bare_king_dead = [&](Color c, PieceType pt, Square sq) {
          if (!(var->bareKingDeadTypes & piece_set(pt)))
              return false;
          Rank r = relative_rank(c, sq, max_rank());
          if (pt == SHOGI_KNIGHT)
              return r == max_rank() || r == max_rank() - 1;
          return r == max_rank();
      };
      auto active_material = [&](Color c) {
          Bitboard material = pieces(c) & ~st->pseudoRoyals;
          int count = 0;
          while (material)
          {
              Square sq = pop_lsb(material);
              PieceType pt = type_of(piece_on(sq));
              if (bare_king_dead(c, pt, sq))
                  continue;
              ++count;
          }
          return count;
      };
      auto qualifying_material = [&](Color c) {
          Bitboard material = pieces(c) & ~st->pseudoRoyals;
          Bitboard qualifying = 0;
          while (material)
          {
              Square sq = pop_lsb(material);
              PieceType pt = type_of(piece_on(sq));
              if (bare_king_dead(c, pt, sq))
                  continue;
              if (is_promoted(sq) || !(var->bareKingExemptTypes & piece_set(pt)))
                  qualifying |= square_bb(sq);
          }
          return qualifying;
      };

      Color bare = sideToMove;
      Color other = ~bare;
      Bitboard bareRoyals = st->pseudoRoyals & pieces(bare);
      Bitboard otherRoyals = st->pseudoRoyals & pieces(other);
      Bitboard qualifying = qualifying_material(other);
      if (popcount(bareRoyals) == 1 && popcount(otherRoyals) == 1
          && active_material(bare) == 0 && active_material(other) == 1
          && popcount(qualifying) == 1)
      {
          // Chu/Dai permit moving while in check, so a royal's attack map is
          // sufficient here and avoids generating moves during adjudication.
          // Lion captures are the exception: a protected distant Lion or a
          // trade-blocked retaliation attacks but cannot legally capture, so
          // fall back to a legal-move search when Lions are involved.
          bool canCaptureExtra = false;
          bool canCaptureRoyal = false;
          Square bareSq = lsb(bareRoyals);
          Square extraSq = lsb(qualifying);
          Square otherRoyalSq = lsb(otherRoyals);
          Piece barePiece = piece_on(bareSq);
          Piece extraPiece = piece_on(extraSq);
          Piece otherRoyalPiece = piece_on(otherRoyalSq);
          bool lionInvolved = var->lionCapturingRule
                           && (((barePiece != NO_PIECE
                                 && (var->lionMoveTypes & piece_set(type_of(barePiece))))
                                || (extraPiece != NO_PIECE
                                    && (var->lionMoveTypes & piece_set(type_of(extraPiece))))
                                || (otherRoyalPiece != NO_PIECE
                                    && (var->lionMoveTypes
                                        & piece_set(type_of(otherRoyalPiece))))));
          if (!lionInvolved)
          {
              canCaptureExtra = attackers_to(extraSq, pieces(), bare) & bareRoyals;
              canCaptureRoyal = attackers_to(otherRoyalSq, pieces(), bare) & bareRoyals;
          }
          else
          {
              // LEGAL would re-enter this adjudication before generating moves.
              for (const auto& m : MoveList<NON_EVASIONS>(*this))
                  if (from_sq(m) == bareSq && legal(m) && !virtual_drop(m))
                  {
                      Bitboard caps = is_two_leg(m) ? capture_squares(m)
                                                   : (capture(m) ? square_bb(capture_square(m))
                                                                 : Bitboard(0));
                      canCaptureExtra |= bool(caps & extraSq);
                      canCaptureRoyal |= bool(caps & otherRoyalSq);
                      if (canCaptureExtra && canCaptureRoyal)
                          break;
                  }
          }
          if (canCaptureRoyal)
              return false;
          if (canCaptureExtra)
          {
              result = VALUE_DRAW;
              return true;
          }
          result = mated_in(ply);
          return true;
      }
  }

  // Crush Chess: if both sides meet their extinction condition in the same
  // perimeter collapse, adjudicate as a draw rather than by extinction-loop order.
  if (var->crushTurns > 0 && bool(st->wallSquares)
      && extinction_met(WHITE, sideToMove) && extinction_met(BLACK, sideToMove)
      && var->extinctionValue.get(WHITE) == var->extinctionValue.get(BLACK))
  {
      result = VALUE_DRAW;
      return true;
  }

  // Extinction
  // Extinction does not apply for pseudo-royal pieces in normal capture rules,
  // because they cannot be captured directly.
  if (var->extinctionValue.get(WHITE) != VALUE_NONE || var->extinctionValue.get(BLACK) != VALUE_NONE)
  {
      for (Color c : { ~sideToMove, sideToMove })
      {
          if (extinction_met(c, sideToMove))
          {
              result = c == sideToMove ? extinction_value(c, ply) : -extinction_value(c, ply);
              return true;
          }
      }
  }
  if (flag_game_end(result, ply, sideToMove))
      return true;

  if (castling_win_game_end(result, ply, sideToMove))
      return true;

  // nCheck
  if (check_counting() && checks_remaining(~sideToMove) == 0)
  {
      result = mated_in(ply);
      return true;
  }

  // Immediate n-move adjudication (e.g. FIDE 75-move rule)
  if (   n_move_rule_immediate()
      && st->rule50 > (2 * n_move_rule_immediate() - 1)
      && (!evasion_checkers() || has_legal_move_ignoring_immediate_end()))
  {
      result = var->materialCounting ? convert_mate_value(material_counting_result(), ply) : VALUE_DRAW;
      return true;
  }

  // Immediate n-fold adjudication (e.g. FIDE fivefold repetition)
  if (n_fold_game_end(result, ply, n_fold_rule_immediate()))
      return true;

  if (points_game_end(result, ply, sideToMove))
      return true;

  if (connection_game_end(result, ply, sideToMove))
      return true;


  // Check for bikjang rule (Janggi), double passing, or board running full
  if (   (st->pliesFromNull > 0 && ((st->bikjang && st->previous->bikjang) || ((st->pass && st->previous->pass) && var->doublePassEndsGame && !wall_or_move())))
      || (var->adjudicateFullBoard && !(~pieces() & board_bb())))
  {
      result = var->materialCounting ? convert_mate_value(material_counting_result(), ply) : VALUE_DRAW;
      return true;
  }

  // Tsume mode: Assume that side with king wins when not in check
  if (tsumeMode && !count<KING>(~sideToMove) && count<KING>(sideToMove) && !evasion_checkers())
  {
      result = mate_in(ply);
      return true;
  }

 // Check for nMoveHardLimitRule (full-move based, like FEN fullmove counter)
 int fullMoveNumber = 1 + (gamePly - (sideToMove == BLACK)) / 2;
 if (n_move_hard_limit_rule() > 0 && fullMoveNumber > n_move_hard_limit_rule()) {

     if (material_counting()) { // VALUE_NONE signifies using material counting
         result = convert_mate_value(material_counting_result(), ply);
     } else {
         result = convert_mate_value(n_move_hard_limit_rule_value(), ply);
     }
     return true;
 }

  // Failing to checkmate with virtual pieces is a loss
  if (two_boards() && !evasion_checkers())
  {
      int virtualCount = 0;
      for (PieceSet ps = piece_types(); ps;)
          virtualCount += std::max(-count_in_hand(~sideToMove, pop_lsb(ps)), 0);

      if (virtualCount > 0)
      {
          result = mate_in(ply);
          return true;
      }
  }
  if (var->prisonPawnPromotion && count<KING>(~sideToMove) == 1)
  {
      Square royalSq = square<KING>(~sideToMove);
      if (   (pawn_attacks_bb(~sideToMove, royalSq)
             & pieces(sideToMove, PAWN)
             & ~pawnCannotCheckZone[sideToMove])
          )
      {
          result = mate_in(ply);
          return true;
      }
  }

  // Non-royal material threshold draw: when both sides have fewer than N
  // non-royal pieces the game is drawn. Delivered mates take precedence,
  // so the rule is only assessed when the side to move is not in check.
  // (A simultaneous non-draw stalemate is drawn by this rule instead.)
  if (var->nonRoyalDrawThreshold > 0 && !evasion_checkers())
  {
      bool thresholdMet = true;
      for (Color c : {WHITE, BLACK})
      {
          int nonRoyal = 0;
          PieceType royal = royal_piece_type(c);
          for (PieceSet ps = piece_types(); ps;)
          {
              PieceType pt = pop_lsb(ps);
              if (pt != royal)
                  nonRoyal += count_with_hand(c, pt);
          }
          if (nonRoyal >= var->nonRoyalDrawThreshold)
          {
              thresholdMet = false;
              break;
          }
      }
      if (thresholdMet)
      {
          result = VALUE_DRAW;
          return true;
      }
  }

  return false;
}

// Position::chased() tests whether the last move was a chase.

Bitboard Position::chased() const {
  Bitboard b = 0;
  if (st->move == MOVE_NONE || st->move == MOVE_NULL)
      return b;

  Bitboard pins = blockers_for_king(sideToMove);
  if (var->flyingGeneral)
  {
      Bitboard kingFilePieces = file_bb(file_of(square<KING>(~sideToMove))) & pieces(sideToMove);
      if ((kingFilePieces & pieces(sideToMove, KING)) && !more_than_one(kingFilePieces & ~pieces(KING)))
          pins |= kingFilePieces & ~pieces(KING);
  }
  if (var->diagonalGeneral)
  {
      Square enemyKing = square<KING>(~sideToMove);
      Square ourKing = square<KING>(sideToMove);
      int df = int(file_of(enemyKing)) - int(file_of(ourKing));
      int dr = int(rank_of(enemyKing)) - int(rank_of(ourKing));
      if (df == dr || df == -dr)
      {
          Bitboard kingDiagonalPieces = Stockfish::line_bb(enemyKing, ourKing) & pieces(sideToMove);
          if ((kingDiagonalPieces & pieces(sideToMove, KING))
              && !more_than_one(kingDiagonalPieces & ~pieces(KING)))
              pins |= kingDiagonalPieces & ~pieces(KING);
      }
  }
  auto addChased = [&](Square attackerSq, PieceType attackerType, Bitboard attacks) {
      if (attacks & ~b)
      {
          // Exclude attacks on unpromoted soldiers and checks
          attacks &= ~(pieces(sideToMove, KING, SOLDIER) ^ promoted_soldiers(sideToMove));
          // Attacks against stronger pieces
          if (attackerType == HORSE || attackerType == CANNON)
              b |= attacks & pieces(sideToMove, ROOK);
          if (attackerType == ELEPHANT || attackerType == FERS)
              b |= attacks & pieces(sideToMove, ROOK, CANNON, HORSE);
          // Exclude mutual/symmetric attacks
          // Exceptions:
          // - asymmetric pieces ("impaired horse")
          // - pins
          if (attackerType == HORSE && (PseudoAttacks[WHITE][FERS][attackerSq] & pieces()))
          {
              Bitboard horses = attacks & pieces(sideToMove, attackerType);
              while (horses)
              {
                  Square s = pop_lsb(horses);
                  if (attacks_from(sideToMove, attackerType, s, pieces()) & attackerSq)
                      attacks ^= s;
              }
          }
          else
              attacks &= ~pieces(sideToMove, attackerType) | pins;
          // Attacks against potentially unprotected pieces
          while (attacks)
          {
              Square s = pop_lsb(attacks);
              Bitboard roots = attackers_to(s, pieces() ^ attackerSq, sideToMove) & ~pins;
              Bitboard pinnedRoots = 0;
              Square ksq = square<KING>(sideToMove);
              Bitboard rootCandidates = roots & ~pieces(sideToMove, KING);
              while (is_ok(ksq) && rootCandidates)
              {
                  Square root = pop_lsb(rootCandidates);
                  if (attackers_to_king(ksq, pieces() ^ root, ~sideToMove))
                      pinnedRoots |= square_bb(root);
              }
              roots &= ~pinnedRoots;
              if (!roots
                  || (var->flyingGeneral && roots == pieces(sideToMove, KING)
                      && (attacks_bb(sideToMove, ROOK, square<KING>(~sideToMove), pieces() ^ attackerSq) & s))
                  || (var->diagonalGeneral && roots == pieces(sideToMove, KING)
                      && (attacks_bb(sideToMove, BISHOP, square<KING>(~sideToMove), pieces() ^ attackerSq) & s)))
                  b |= s;
          }
      }
  };

  // Chu/Dai count attacks by the mover and newly exposed attacks, including
  // defended targets. Unchanged attacks by stationary pieces do not count.
  if (var->chasingRule == ALL_ATTACKS_CHASING)
  {
      Square from = from_sq(st->move), to = to_sq(st->move);
      // A from==to igui that captures on the bend is still an attack.
      if (is_pass(st->move) || (from == to && !st->captured && !st->extraCaptured))
          return b;
      Color mover = ~sideToMove;
      // Drops have no origin square (from_sq() is SQ_NONE): all attacks of
      // the dropped piece are new and no square was vacated, so the previous
      // occupancy is the current one minus the destination square. OR-ing the
      // raw origin square would set a bogus bit (upstream #1092).
      const bool drop = type_of(st->move) == DROP;
      Bitboard beforeOccupied = pieces() & ~square_bb(to);
      if (!drop)
          beforeOccupied |= from;
      if (st->captured)
          beforeOccupied |= st->captured.square;
      if (st->extraCaptured)
          beforeOccupied |= st->extraCaptured.square;
      Bitboard beforeFriendly = pieces(mover) & ~square_bb(to);
      if (!drop)
          beforeFriendly |= from;
      Bitboard targets = pieces(sideToMove);
      while (targets)
      {
          Square sq = pop_lsb(targets);
          Bitboard attackers = attackers_to(sq, mover);
          if (attackers & to)
              b |= square_bb(sq);
          else while (attackers)
          {
              Square attacker = pop_lsb(attackers);
              PieceType pt = type_of(piece_on(attacker));
              if (!(attacks_from(mover, pt, attacker, beforeOccupied) & sq)
                  && !two_leg_attacks_square(mover, pt, attacker, sq, beforeOccupied,
                                             beforeFriendly & ~square_bb(sq)))
              {
                  b |= square_bb(sq);
                  break;
              }
          }
      }
      return b;
  }

  // Direct attacks
  // Drops have no origin square, so all their attacks are new and there are no
  // discovered attacks from a vacated square (upstream #1092).
  bool drop = type_of(st->move) == DROP;
  Square from = from_sq(st->move);
  Square to = to_sq(st->move);
  PieceType movedPiece = type_of(piece_on(to));
  if (movedPiece != NO_PIECE_TYPE && movedPiece != KING && movedPiece != SOLDIER)
  {
      Bitboard directAttacks = attacks_from(~sideToMove, movedPiece, to) & pieces(sideToMove);
      // Only new attacks count. This avoids expensive comparison of previous and new attacks.
      if (!drop && (movedPiece == ROOK || movedPiece == CANNON))
          directAttacks &= ~Stockfish::line_bb(from, to);
      addChased(to, movedPiece, directAttacks);
  }

  // Discovered attacks
  Bitboard discoveryCandidates = PseudoAttacks[WHITE][ROOK][to] & pieces(~sideToMove, CANNON);
  if (!drop)
      discoveryCandidates |=  (PseudoAttacks[WHITE][WAZIR][from] & pieces(~sideToMove, HORSE))
                            | (PseudoAttacks[WHITE][FERS][from] & pieces(~sideToMove, ELEPHANT))
                            | (PseudoAttacks[WHITE][ROOK][from] & pieces(~sideToMove, CANNON, ROOK));
  Bitboard previousOccupied = captured_piece() ? pieces() : pieces() ^ to;
  if (!drop)
      previousOccupied ^= from;
  while (discoveryCandidates)
  {
      Square s = pop_lsb(discoveryCandidates);
      PieceType discoveryPiece = type_of(piece_on(s));
      Bitboard discoveries =   pieces(sideToMove)
                            &  attacks_from(~sideToMove, discoveryPiece, s, pieces())
                            & ~attacks_from(~sideToMove, discoveryPiece, s, previousOccupied);
      addChased(s, discoveryPiece, discoveries);
  }

  // Changes in real roots and discovered checks
  if (st->pliesFromNull > 0)
  {
      // Fake roots
      Bitboard newPins = st->blockersForKing[sideToMove] & ~st->previous->blockersForKing[sideToMove] & pieces(sideToMove);
      if (movedPiece != KING && movedPiece != SOLDIER)
      {
          Square ksq = square<KING>(sideToMove);
          Bitboard blockerCandidates = pieces(sideToMove) & ~pieces(sideToMove, KING);
          while (is_ok(ksq) && blockerCandidates)
          {
              Square blocker = pop_lsb(blockerCandidates);
              if (attacks_from(~sideToMove, movedPiece, to, pieces() ^ blocker) & ksq)
                  newPins |= square_bb(blocker);
          }
      }
      while (newPins)
      {
          Square s = pop_lsb(newPins);
          PieceType pinnedPiece = type_of(piece_on(s));
          Bitboard fakeRooted =  pieces(sideToMove)
                               & ~(pieces(sideToMove, KING, SOLDIER) ^ promoted_soldiers(sideToMove))
                               & attacks_from(sideToMove, pinnedPiece, s, pieces());
          while (fakeRooted)
          {
              Square s2 = pop_lsb(fakeRooted);
              if (attackers_to(s2, ~sideToMove) & ~blockers_for_king(~sideToMove))
                  b |= s2;
          }
      }
      // Discovered checks
      Bitboard newDiscoverers = st->blockersForKing[sideToMove] & ~st->previous->blockersForKing[sideToMove] & pieces(~sideToMove);
      while (newDiscoverers)
      {
          Square s = pop_lsb(newDiscoverers);
          PieceType discoveryPiece = type_of(piece_on(s));
          Bitboard discoveryAttacks = attacks_from(~sideToMove, discoveryPiece, s) & pieces(sideToMove);
          // Include all captures except where the king can pseudo-legally recapture
          b |= discoveryAttacks & ~attacks_from(sideToMove, KING, square<KING>(sideToMove));
          // Include captures where king can not legally recapture
          discoveryAttacks &= attacks_from(sideToMove, KING, square<KING>(sideToMove));
          while (discoveryAttacks)
          {
              Square s2 = pop_lsb(discoveryAttacks);
              if (attackers_to(s2, pieces() ^ s ^ square<KING>(sideToMove), ~sideToMove) & ~square_bb(s))
                  b |= s2;
          }
      }
  }

  return b;
}

// Position::has_repeated() tests whether there has been at least one repetition
// of positions since the last capture or pawn move.

bool Position::has_repeated() const {

    StateInfo* stc = st;
    int end = captures_to_hand() ? st->pliesFromNull : std::min(st->rule50, st->pliesFromNull);
    while (end-- >= 4)
    {
        if (stc->repetition)
            return true;

        stc = stc->previous;
    }
    return false;
}


/// Position::has_game_cycle() tests if the position has a move which draws by repetition,
/// or an earlier position has a move that directly reaches the current position.

bool Position::has_game_cycle(int ply) const {

  int j;

  int end = captures_to_hand() ? st->pliesFromNull : std::min(st->rule50, st->pliesFromNull);

  // Only the twofold and threefold rules are modelled: stp->repetition
  // separates "occurred twice" from "occurred three times", which is what
  // "one more move draws" needs, and says nothing about longer rules.
  if (end < 3 || n_fold_rule() < 2 || n_fold_rule() > 3 || var->nFoldValue.get(WHITE) != VALUE_DRAW || var->nFoldValue.get(BLACK) != VALUE_DRAW || var->perpetualCheckIllegal || var->materialCounting || var->moveRepetitionIllegal || walling_rule() == DUCK || crush_active())
    return false;

  // The cuckoo heuristic assumes the shuttle move stays available and that a
  // further occurrence is still a draw. A forced capture or drop can remove
  // the quiet move, a frozen piece cannot play it at all, potion state is only
  // partly covered by the piece keys, and the same-player board rule makes the
  // extra repetition illegal rather than drawn.
  if (   var->mustCapture.get(WHITE) || var->mustCapture.get(BLACK)
      || var->mustDrop.get(WHITE) || var->mustDrop.get(BLACK)
      || var->freezePieceTypes
      || potions_enabled()
      || var->samePlayerBoardRepetitionIllegalAtN > 0)
    return false;

  // A repetition needs the whole position, hands included: a cycle that
  // returns the board but not the reserves is not a draw in a drop variant.
  // The window still ignores rule50 for capture-to-hand variants, where a
  // capture resets the counter but the reserves can come back later.
  Key originalKey = st->key;
  StateInfo* stp = st->previous;

  enum class CuckooMatch { NoMatch, Rejected, Found };
  auto check_cuckoo_slot = [&](int slot, int plyDistance, Key moveKey) {
      if (cuckoo[slot] != moveKey)
          return CuckooMatch::NoMatch;

      Move move = cuckooMove[slot];
      Square s1 = from_sq(move);
      Square s2 = to_sq(move);

      if ((between_bb(s1, s2) ^ s2) & pieces())
          return CuckooMatch::NoMatch;

      if (ply > plyDistance)
          return CuckooMatch::Found;

      // For nodes before or at the root, check that the move is a
      // repetition rather than a move to the current position.
      // In the cuckoo table, both moves Rc1c5 and Rc5c1 are stored in
      // the same location, so we have to select which square to check.
      Square checkSq = empty(s1) ? s2 : s1;
      if (empty(checkSq) || color_of(piece_on(checkSq)) != side_to_move())
          return CuckooMatch::Rejected;

      // For repetitions before or at the root, require one more
      return stp->repetition ? CuckooMatch::Found : CuckooMatch::NoMatch;
  };

  for (int i = 3; i <= end; i += 2)
  {
      stp = stp->previous->previous;

      Key moveKey = originalKey ^ stp->key;
      j = H1(moveKey);
      CuckooMatch match = check_cuckoo_slot(j, i, moveKey);
      if (match == CuckooMatch::NoMatch)
      {
          j = H2(moveKey);
          match = check_cuckoo_slot(j, i, moveKey);
      }

      if (match == CuckooMatch::Found)
          return true;
      if (match == CuckooMatch::Rejected)
          continue;
  }
  return false;
}

bool Position::see_pruning_unreliable() const {
#ifndef NDEBUG
  const bool reference = points_counting()
                      || points_goal() > 0
                      || var->captureDemotion
                      || var->twoStepPieceTypes
                      || var->hookPieceTypes
                      || var->freezePieceTypes
                      || var->trapRegion
                      || var->crushTurns > 0
                      || extinction_value(WHITE) != VALUE_NONE
                      || extinction_value(BLACK) != VALUE_NONE
                      || flag_region(WHITE) || flag_region(BLACK)
                      || var->castlingWins
                      || connect_n() != 0
                      || var->connectNForfeit != 0
                      || connect_nxn() != 0
                      || collinear_n() != 0
                      || var->connectRegion1[WHITE] || var->connectRegion2[WHITE] || var->connectRegion3[WHITE]
                      || var->connectRegion1[BLACK] || var->connectRegion2[BLACK] || var->connectRegion3[BLACK]
                      || !connect_piece_goal_types(WHITE).empty()
                      || !connect_piece_goal_types(BLACK).empty()
                      || connect_group() != 0;
  assert(reference != (var->seePruningPolicy == SeePruningPolicy::RELIABLE));
#endif

  return var->seePruningPolicy != SeePruningPolicy::RELIABLE;
}

bool Position::see_pruning_unreliable(Move m) const {
#ifndef NDEBUG
  assert(see_pruning_unreliable()
         == (var->seePruningPolicy != SeePruningPolicy::RELIABLE));
#endif

  if (is_two_leg(m))
      return true;
  if (var->seePruningPolicy == SeePruningPolicy::RELIABLE)
      return false;
  if (var->seePruningPolicy == SeePruningPolicy::ALWAYS_UNRELIABLE)
      return true;
  if (type_of(moved_piece(m)) == KING)
      return true;

  return see_pruning_unreliable(m, gives_check(m));
}

bool Position::see_pruning_unreliable(Move m, bool givesCheck) const {
#ifndef NDEBUG
  assert(see_pruning_unreliable()
         == (var->seePruningPolicy != SeePruningPolicy::RELIABLE));
#endif

  // SEE cannot model both victims of a two-leg capture.
  if (is_two_leg(m))
      return true;

  if (var->seePruningPolicy == SeePruningPolicy::RELIABLE)
      return false;

  if (var->seePruningPolicy == SeePruningPolicy::ALWAYS_UNRELIABLE)
      return true;

  if (type_of(moved_piece(m)) == KING)
      return true;

  if (givesCheck)
      return true;

  PieceType captured = type_of(piece_on(to_sq(m)));
  Color them = ~side_to_move();
  if (captured != NO_PIECE_TYPE)
  {
      if (captured == KING
          || is_actual_runtime_royal(them, captured)
          || (pseudo_royal_types() & captured)
          || (anti_royal_types() & captured))
          return true;
      if (extinction_value(them) != VALUE_NONE)
      {
          if (count(them, captured) <= 2)
              return true;
      }
  }

  if (flag_region(side_to_move()) && (flag_region(side_to_move()) & to_sq(m)))
      return true;

  return false;
}


/// Position::count_limit() returns the counting limit in full moves.

int Position::count_limit(Color sideToCount) const {

  assert(counting_rule());

  switch (counting_rule())
  {
  case MAKRUK_COUNTING:
      // No counting for side to move
      if (count<PAWN>() || count<ALL_PIECES>(~sideToCount) == 1)
          return 0;
      // Board's honor rule
      if (count<ALL_PIECES>(sideToCount) > 1)
          return 64;
      // Pieces' honor rule
      if (count<ROOK>(~sideToCount) > 1)
          return 8;
      if (count<ROOK>(~sideToCount) == 1)
          return 16;
      if (count<KHON>(~sideToCount) > 1)
          return 22;
      if (count<KNIGHT>(~sideToCount) > 1)
          return 32;
      if (count<KHON>(~sideToCount) == 1)
          return 44;

      return 64;

  case CAMBODIAN_COUNTING:
      // No counting for side to move
      if (count<ALL_PIECES>(sideToCount) > 3 || count<ALL_PIECES>(~sideToCount) == 1)
          return 0;
      // Board's honor rule
      if (count<ALL_PIECES>(sideToCount) > 1)
          return 63;
      // Pieces' honor rule
      if (count<PAWN>())
          return 0;
      if (count<ROOK>(~sideToCount) > 1)
          return 7;
      if (count<ROOK>(~sideToCount) == 1)
          return 15;
      if (count<KHON>(~sideToCount) > 1)
          return 21;
      if (count<KNIGHT>(~sideToCount) > 1)
          return 31;
      if (count<KHON>(~sideToCount) == 1)
          return 43;

      return 63;

  case ASEAN_COUNTING:
      if (count<PAWN>() || count<ALL_PIECES>(sideToCount) > 1)
          return 0;
      if (count<ROOK>(~sideToCount))
          return 16;
      if (count<KHON>(~sideToCount))
          return 44;
      if (count<KNIGHT>(~sideToCount))
          return 64;

      return 0;

  default:
      assert(false);
      return 0;
  }

}


/// Position::flip() flips position with the white and black sides reversed. This
/// is only useful for debugging e.g. for finding evaluation symmetry bugs.

void Position::flip() {

  string f, token;
  std::stringstream ss(fen());

  for (Rank r = max_rank(); r >= RANK_1; --r) // Piece placement
  {
      std::getline(ss, token, r > RANK_1 ? '/' : ' ');
      size_t bracketPos = token.find('[');
      if (bracketPos != string::npos)
      {
          f.insert(0, token.substr(0, bracketPos) + (f.empty() ? "" : "/"));
          f += token.substr(bracketPos);
      }
      else
          f.insert(0, token + (f.empty() ? "" : "/"));
  }
  f += " ";

  ss >> token; // Active color
  f += (token == "w" ? "B " : "W "); // Will be lowercased later

  ss >> token; // Castling availability
  f += token + " ";

  std::transform(f.begin(), f.end(), f.begin(),
                 [](char c) {
                     unsigned char uc = static_cast<unsigned char>(c);
                     return char(std::islower(uc) ? std::toupper(uc) : std::tolower(uc));
                 });

  ss >> token; // En passant square
  if (token == "-")
      f += token;
  else
  {
      Square ep = parse_fen_square(*this, token);
      if (is_ok(ep))
      {
          f += char('a' + file_of(ep));
          // Flip always mirrors ranks; using ~side_to_move() would leave
          // the EP square unmirrored when Black is to move.
          f += std::to_string(relative_rank(BLACK, ep, max_rank()) + 1);
      }
      else
          f += "-";
  }

  std::getline(ss, token); // Half and full moves, trailing option fields
  // Rank order is reversed above, so reflect square-based history (D:/T:)
  // along with the board. Files are unchanged by flip.
  for (const std::string& tag : { std::string(" D:"), std::string(" T:") })
  {
      size_t tagPos = token.find(tag);
      if (tagPos == std::string::npos)
          continue;
      size_t listBegin = tagPos + tag.size();
      size_t listEnd = token.find(' ', listBegin);
      if (listEnd == std::string::npos)
          listEnd = token.size();
      std::string mirrored;
      size_t sqBegin = listBegin;
      bool firstSq = true;
      while (sqBegin <= listEnd)
      {
          size_t sqEnd = token.find(',', sqBegin);
          if (sqEnd == std::string::npos || sqEnd > listEnd)
              sqEnd = listEnd;
          std::string spec = token.substr(sqBegin, sqEnd - sqBegin);
          if (!firstSq)
              mirrored += ",";
          firstSq = false;
          if (spec.size() >= 2)
          {
              int rankNumber = 0;
              bool numeric = true;
              for (size_t i = 1; i < spec.size(); ++i)
                  if (std::isdigit(static_cast<unsigned char>(spec[i])))
                      rankNumber = rankNumber * 10 + (spec[i] - '0');
                  else
                      numeric = false;
              if (numeric && rankNumber >= 1 && rankNumber <= max_rank() + 1)
                  mirrored += spec[0] + std::to_string(max_rank() + 2 - rankNumber);
              else
                  mirrored += spec;
          }
          else
              mirrored += spec;
          sqBegin = sqEnd + 1;
      }
      token.replace(listBegin, listEnd - listBegin, mirrored);
  }
  f += token;

  set(variant(), f, is_chess960(), st, this_thread());

  assert(pos_is_ok());
}

void Position::updatePawnCheckZone() {
    if (!var->prisonPawnPromotion) {
        pawnCannotCheckZone[WHITE] = Bitboard(0);
        pawnCannotCheckZone[BLACK] = Bitboard(0);
        return;
    }
    for (Color color : { BLACK, WHITE }) {
        if (count<KING>(~color) == 0) {
            pawnCannotCheckZone[color] = Bitboard(0);
        } else {
            bool canPromotion = false;
            for (PieceSet prom = promotion_piece_types(color) & rescueFor(PAWN); prom; ) {
                PieceType pt = pop_lsb(prom);
                if (count_in_prison(~color, pt) > 0) {
                    canPromotion = true;
                    break;
                }
            }
            Bitboard pz = promotion_zone(color, PAWN);
            pawnCannotCheckZone[color] = canPromotion
                    ? Bitboard(0)
                    : color == WHITE ? shift(SOUTH, pz) : shift(NORTH, pz);
        }
    }
}

/// Position::pos_is_ok() performs some consistency checks for the
/// position object and raises an asserts if something wrong is detected.
/// This is meant to be helpful when debugging.

bool Position::pos_is_ok() const {

#if defined(DEBUG_STATEINFO)
  constexpr bool Fast = false;
#else
  constexpr bool Fast = true;
#endif

  if (   (sideToMove != WHITE && sideToMove != BLACK)
      || (count<KING>(WHITE) == 1 && piece_on(square<KING>(WHITE)) != make_piece(WHITE, KING))
      || (count<KING>(BLACK) == 1 && piece_on(square<KING>(BLACK)) != make_piece(BLACK, KING))
      || (ep_squares() & ~(var->enPassantRegion[WHITE] | var->enPassantRegion[BLACK])))
      assert(0 && "pos_is_ok: Default");

  if (Fast)
      return true;

  // Variants with allowChecks intentionally permit a side to leave the
  // opposing King attacked, so the orthodox reachability invariant does not
  // apply to them.
  if (   !allow_checks()
      && pieceCount[make_piece(~sideToMove, KING)] == 1
      && (attackers_to_king(square<KING>(~sideToMove), sideToMove) & pieces(sideToMove)))
      assert(0 && "pos_is_ok: Kings");

  if (   pieceCount[make_piece(WHITE, PAWN)] > SQUARE_NB
      || pieceCount[make_piece(BLACK, PAWN)] > SQUARE_NB)
      assert(0 && "pos_is_ok: Pawns");

  if (   (pieces(WHITE) & pieces(BLACK))
      || (pieces(WHITE) | pieces(BLACK)) != pieces()
      || popcount(pieces(WHITE)) > SQUARE_NB
      || popcount(pieces(BLACK)) > SQUARE_NB)
      assert(0 && "pos_is_ok: Bitboards");

  for (PieceType p1 = PAWN; p1 <= KING; ++p1)
      for (PieceType p2 = PAWN; p2 <= KING; ++p2)
          if (p1 != p2 && (pieces(p1) & pieces(p2)))
              assert(0 && "pos_is_ok: Bitboards");

  Bitboard orientedPieces = 0;
  for (PieceSet ps = var->orientedPieceTypes; ps; )
      orientedPieces |= pieces(pop_lsb(ps));
  if ((st->orientationBB[0] | st->orientationBB[1]) & ~orientedPieces)
      assert(0 && "pos_is_ok: Piece state");

  StateInfo si = *st;
  ASSERT_ALIGNED(&si, Eval::NNUE::CacheLineSize);

  set_state(&si);
  if (has_auto_move())
  {
      // Null search can flip sides without advancing gamePly. Check the key
      // against the actual in-memory phase in that speculative position.
      si.autoMoveCount[WHITE] = st->autoMoveCount[WHITE];
      si.autoMoveCount[BLACK] = st->autoMoveCount[BLACK];
      recompute_state_hashes_and_material(&si);
  }
  bool sameState =
      si.key == st->key
      && si.reserveKey == st->reserveKey
      && st->reserveKey == reserve_key()
      && (var->samePlayerBoardRepetitionIllegalAtN <= 0 || si.layoutKey == st->layoutKey)
      && si.pawnKey == st->pawnKey
      && si.materialKey == st->materialKey
      && same_array(si.nonPawnMaterial, st->nonPawnMaterial)
      && si.checkersBB == st->checkersBB
      && si.evasionCheckersBB == st->evasionCheckersBB
      && same_array(si.blockersForKing, st->blockersForKing)
      && same_array(si.pinners, st->pinners)
      && same_array(si.checkSquares, st->checkSquares)
      && si.nonSlidingRiders == st->nonSlidingRiders
      && si.pseudoRoyalCandidates == st->pseudoRoyalCandidates
      && si.pseudoRoyals == st->pseudoRoyals
      && same_array(si.extinctionSeen, st->extinctionSeen)
      && si.chased == st->chased
      && si.jcsaCheck == st->jcsaCheck
      && si.shak == st->shak
      && si.bikjang == st->bikjang;

  if (!sameState)
      assert(0 && "pos_is_ok: State");

  for (Color c : {WHITE, BLACK})
      for (PieceType pt = PAWN; pt <= KING; ++pt)
      {
          Piece pc = make_piece(c, pt);
          if (   pieceCount[pc] != popcount(pieces(c, pt))
              || pieceCount[pc] != std::count(board, board + SQUARE_NB, pc))
              assert(0 && "pos_is_ok: Pieces");
      }

  for (Color c : { WHITE, BLACK })
      for (CastlingRights cr : {c & KING_SIDE, c & QUEEN_SIDE})
      {
          if (!can_castle(cr))
              continue;

          if (   !(castling_rook_pieces(c) & type_of(piece_on(castlingRookSquare[cr])))
              || castlingRightsMask[castlingRookSquare[cr]] != cr
              || (count<KING>(c) && (castlingRightsMask[square<KING>(c)] & cr) != cr))
              assert(0 && "pos_is_ok: Castling");
      }

  if (!material_key_is_ok())
      assert(0 && "pos_is_ok: materialKey");

  return true;
}

PieceType Position::committed_piece_type(Move m, bool castlingRook) const {
    PieceType result = NO_PIECE_TYPE;
    if (commit_gates()) {
        if (castlingRook && type_of(m) != CASTLING)
            return result;

        Square source = castlingRook ? to_sq(m) : from_sq(m);
        if (!is_ok(source))
            return result;

        Rank r = rank_of(source);
        if (r == RANK_1){
            result = committed_piece_type(WHITE, file_of(source));
        } else if (r == max_rank()){
            result = committed_piece_type(BLACK, file_of(source));
        }
        // A non-backrank source has no committed gate piece. Protocol callers
        // can pass arbitrary (including corrupt) moves here, so this is not an
        // engine invariant worth aborting over.
    }
    return result;
}

bool Position::violates_mutual_hop_restriction(Square from, Square to, PieceType movePt) const {
  if ((var->mutuallyHopIllegalTypes & movePt) && (pieceMap.get(movePt)->has_hopper_like_movement()))
  {
      Bitboard between = between_bb(from, to);
      Bitboard hopIllegalPieces = 0;
      for (PieceSet ps = var->mutuallyHopIllegalTypes; ps;)
          hopIllegalPieces |= pieces(pop_lsb(ps));
      if ((between & pieces()) && ((between | to) & hopIllegalPieces))
          return true;
  }
  return false;
}

Direction Position::orientation_to_direction(int orientation, bool diagonal) const {
    if (diagonal) {
        switch (orientation) {
            case 0: return NORTH_EAST;
            case 1: return SOUTH_EAST;
            case 2: return SOUTH_WEST;
            case 3: return NORTH_WEST;
            default: return NORTH_EAST;
        }
    } else {
        switch (orientation) {
            case 0: return NORTH;
            case 1: return EAST;
            case 2: return SOUTH;
            case 3: return WEST;
            default: return NORTH;
        }
    }
}

static int direction_to_orientation(Direction d, bool diagonal) {
    if (diagonal) {
        if (d == NORTH_EAST) return 0;
        if (d == SOUTH_EAST) return 1;
        if (d == SOUTH_WEST) return 2;
        if (d == NORTH_WEST) return 3;
    } else {
        if (d == NORTH) return 0;
        if (d == EAST) return 1;
        if (d == SOUTH) return 2;
        if (d == WEST) return 3;
    }
    return 0;
}

bool Position::laser_portal_exit(Square entrance, Square& exit, Direction& direction) const {
    Piece entrancePc = piece_on(entrance);
    if (entrancePc == NO_PIECE)
        return false;

    Bitboard portals = pieces(color_of(entrancePc)) & ~square_bb(entrance);
    while (portals) {
        Square candidate = pop_lsb(portals);
        Piece pc = piece_on(candidate);
        PieceType pt = type_of(pc);
        int orientation = is_oriented(pt) ? orientation_on(candidate) : 0;
        for (int face = 0; face < 4; ++face) {
            Variant::LaserOutcome outcome = var->pieceOptics[pt][orientation].outcomes[face];
            if (outcome == Variant::OUTCOME_PORTAL_OUT
                || outcome == Variant::OUTCOME_PORTAL_BIDIRECTIONAL) {
                exit = candidate;
                direction = orientation_to_direction((orientation + face) % 4,
                                                     var->laserDiagonal);
                return true;
            }
        }
    }
    return false;
}

Bitboard Position::laser_rotation_candidates(Color us) const {
    struct LaserBeam { Square sq; Direction dir; };
    std::vector<LaserBeam> beams;
    Bitboard candidates = 0;

    for (Color c : {WHITE, BLACK}) {
        for (size_t i = 0; i < var->staticEmitters[c].size(); ++i)
            beams.push_back({var->staticEmitters[c][i], var->staticEmitterDirs[c][i]});

        if (var->emitterPieceType != NO_PIECE_TYPE) {
            Bitboard emitters = pieces_oriented_group(c, var->emitterPieceType);
            while (emitters) {
                Square sq = pop_lsb(emitters);
                if (color_of(piece_on(sq)) == us)
                    candidates |= sq;
                for (int i = 0; i < 4; ++i)
                    beams.push_back({sq, orientation_to_direction(i, var->laserDiagonal)});
            }
        }
    }

    Bitboard visited[4] = {};
    for (size_t i = 0; i < beams.size(); ++i) {
        Square sq = beams[i].sq;
        Direction dir = beams[i].dir;
        while (true) {
            int beamOrient = direction_to_orientation(dir, var->laserDiagonal);
            Bitboard blockers = LaserRay[var->laserDiagonal][beamOrient][sq] & pieces();
            if (!blockers)
                break;
            bool increasing = var->laserDiagonal ? beamOrient == 0 || beamOrient == 3
                                                 : beamOrient < 2;
            sq = increasing ? lsb(blockers) : msb(blockers);
            if (visited[beamOrient] & sq)
                break;
            visited[beamOrient] |= sq;

            Piece pc = piece_on(sq);
            if (color_of(pc) == us && is_oriented(type_of(pc)))
                candidates |= sq;
            int pieceOrient = is_oriented(type_of(pc)) ? orientation_on(sq) : 0;
            int face = (beamOrient + 2 - pieceOrient + 4) % 4;
            Variant::LaserOutcome outcome = var->pieceOptics[type_of(pc)][pieceOrient].outcomes[face];

            if (outcome == Variant::OUTCOME_PORTAL_IN
                || outcome == Variant::OUTCOME_PORTAL_BIDIRECTIONAL) {
                Square exit;
                Direction exitDir;
                if (laser_portal_exit(sq, exit, exitDir)) {
                    Piece exitPc = piece_on(exit);
                    if (color_of(exitPc) == us && is_oriented(type_of(exitPc)))
                        candidates |= exit;
                    sq = exit;
                    dir = exitDir;
                    continue;
                }
                outcome = var->laserPortalFallback;
            } else if (outcome == Variant::OUTCOME_PORTAL_OUT)
                outcome = var->laserPortalFallback;

            if (outcome == Variant::OUTCOME_DESTROY_CONTINUE || outcome == Variant::OUTCOME_TRANSMIT)
                continue;
            if (outcome == Variant::OUTCOME_REFLECT_RIGHT)
                dir = orientation_to_direction((beamOrient + 1) % 4, var->laserDiagonal);
            else if (outcome == Variant::OUTCOME_REFLECT_LEFT)
                dir = orientation_to_direction((beamOrient + 3) % 4, var->laserDiagonal);
            else if (outcome == Variant::OUTCOME_REFLECT_BACK)
                dir = orientation_to_direction((beamOrient + 2) % 4, var->laserDiagonal);
            else if (outcome == Variant::OUTCOME_SPLIT) {
                beams.push_back({sq, orientation_to_direction((beamOrient + 3) % 4, var->laserDiagonal)});
                beams.push_back({sq, orientation_to_direction((beamOrient + 1) % 4, var->laserDiagonal)});
                break;
            } else if (outcome == Variant::OUTCOME_SPLIT_FORWARD_LEFT)
                beams.push_back({sq, orientation_to_direction((beamOrient + 3) % 4, var->laserDiagonal)});
            else if (outcome == Variant::OUTCOME_SPLIT_FORWARD_RIGHT)
                beams.push_back({sq, orientation_to_direction((beamOrient + 1) % 4, var->laserDiagonal)});
            else if (outcome == Variant::OUTCOME_EXIT_FACE)
                dir = orientation_to_direction(pieceOrient, var->laserDiagonal);
            else if (outcome == Variant::OUTCOME_EXIT_BACK_FACE)
                dir = orientation_to_direction((pieceOrient + 2) % 4, var->laserDiagonal);
            else
                break;
        }
    }
    return candidates;
}

void Position::fire_laser(Color us, Key& k, Square selectedEmitter) {
    struct LaserBeam {
        Square sq;
        Direction dir;
    };
    std::vector<LaserBeam> active_beams;
    active_beams.reserve(var->staticEmitters[us].size() + count(us, ALL_PIECES));

    for (size_t i = 0; i < var->staticEmitters[us].size(); ++i) {
        Square eq = var->staticEmitters[us][i];
        Direction ed = var->staticEmitterDirs[us][i];
        active_beams.push_back({eq, ed});
    }

    if (var->emitterPieceType != NO_PIECE_TYPE) {
        Bitboard emitters = pieces_oriented_group(us, var->emitterPieceType);
        if (var->laserFireSelectedEmitter && selectedEmitter != SQ_NONE)
            emitters &= square_bb(selectedEmitter);
        while (emitters) {
            Square sq = pop_lsb(emitters);
            int orientation = orientation_on(sq);
            Direction dir = orientation_to_direction((orientation + var->laserEmitterOrientationOffset) % 4,
                                                     var->laserDiagonal);
            active_beams.push_back({sq, dir});
        }
    }

    Bitboard destroyed_squares = 0;
    // Beam resolution is deterministic from a piece/direction state and only
    // accumulates a set of destroyed squares, so revisiting a state from an
    // independent emitter or split path cannot add a new outcome.
    Bitboard visited[4] = {};

    for (size_t i = 0; i < active_beams.size(); ++i) {
        LaserBeam beam = active_beams[i];
        Square sq = beam.sq;
        Direction dir = beam.dir;

        while (true) {
            int beam_orient = direction_to_orientation(dir, var->laserDiagonal);
            Bitboard blockers = LaserRay[var->laserDiagonal][beam_orient][sq] & pieces();
            if (!blockers)
                break;
            bool increasing = var->laserDiagonal ? beam_orient == 0 || beam_orient == 3
                                                 : beam_orient < 2;
            sq = increasing ? lsb(blockers) : msb(blockers);

            // Reflections can only change direction at occupied squares, so a
            // repeated piece/direction pair is sufficient to detect beam cycles.
            if (visited[beam_orient] & sq)
                break;
            visited[beam_orient] |= sq;

            Piece pc = piece_on(sq);
            if (pc != NO_PIECE) {
                int piece_orient = is_oriented(type_of(pc)) ? orientation_on(sq) : 0;
                int face = (beam_orient + 2 - piece_orient + 4) % 4;

                Variant::LaserOutcome outcome = var->pieceOptics[type_of(pc)][piece_orient].outcomes[face];

                if (outcome == Variant::OUTCOME_PORTAL_IN
                    || outcome == Variant::OUTCOME_PORTAL_BIDIRECTIONAL) {
                    Square exit;
                    Direction exitDir;
                    if (laser_portal_exit(sq, exit, exitDir)) {
                        sq = exit;
                        dir = exitDir;
                        continue;
                    }
                    outcome = var->laserPortalFallback;
                } else if (outcome == Variant::OUTCOME_PORTAL_OUT)
                    outcome = var->laserPortalFallback;

                if (outcome == Variant::OUTCOME_DESTROY
                    || outcome == Variant::OUTCOME_DESTROY_CONTINUE) {
                    destroyed_squares |= sq;
                    if (outcome == Variant::OUTCOME_DESTROY_CONTINUE)
                        continue;
                    break;
                } else if (outcome == Variant::OUTCOME_ABSORB) {
                    break;
                } else if (outcome == Variant::OUTCOME_TRANSMIT) {
                    continue;
                } else if (outcome == Variant::OUTCOME_REFLECT_RIGHT) {
                    int new_orient = (beam_orient + 1) % 4;
                    dir = orientation_to_direction(new_orient, var->laserDiagonal);
                } else if (outcome == Variant::OUTCOME_REFLECT_LEFT) {
                    int new_orient = (beam_orient + 3) % 4;
                    dir = orientation_to_direction(new_orient, var->laserDiagonal);
                } else if (outcome == Variant::OUTCOME_REFLECT_BACK) {
                    int new_orient = (beam_orient + 2) % 4;
                    dir = orientation_to_direction(new_orient, var->laserDiagonal);
                } else if (outcome == Variant::OUTCOME_SPLIT) {
                    int left_orient = (beam_orient + 3) % 4;
                    int right_orient = (beam_orient + 1) % 4;
                    Direction left_dir = orientation_to_direction(left_orient, var->laserDiagonal);
                    Direction right_dir = orientation_to_direction(right_orient, var->laserDiagonal);
                    active_beams.push_back({sq, left_dir});
                    active_beams.push_back({sq, right_dir});
                    break;
                } else if (outcome == Variant::OUTCOME_SPLIT_FORWARD_LEFT) {
                    int left_orient = (beam_orient + 3) % 4;
                    Direction left_dir = orientation_to_direction(left_orient, var->laserDiagonal);
                    active_beams.push_back({sq, left_dir});
                } else if (outcome == Variant::OUTCOME_SPLIT_FORWARD_RIGHT) {
                    int right_orient = (beam_orient + 1) % 4;
                    Direction right_dir = orientation_to_direction(right_orient, var->laserDiagonal);
                    active_beams.push_back({sq, right_dir});
                } else if (outcome == Variant::OUTCOME_EXIT_FACE) {
                    dir = orientation_to_direction(piece_orient, var->laserDiagonal);
                } else if (outcome == Variant::OUTCOME_EXIT_BACK_FACE) {
                    dir = orientation_to_direction((piece_orient + 2) % 4, var->laserDiagonal);
                } else {
                    break;
                }
            }
        }
    }

    // A destroyed piece leaves the game for good, which makes the move
    // irreversible and can take a castling rook (or the king) with it. The
    // do_move() castling block only sees the mover's own squares, so both
    // effects are applied here, per destroyed square, for the plain and the
    // stacked (top level removed) cases alike.
    auto destroy_on_square = [&](Square sq) {
        if (st->castlingRights && castlingRightsMask[sq])
        {
            k ^= Zobrist::castling[st->castlingRights];
            st->castlingRights &= ~castlingRightsMask[sq];
            k ^= Zobrist::castling[st->castlingRights];
        }
        st->rule50 = 0;
    };

    while (destroyed_squares) {
        Square sq = pop_lsb(destroyed_squares);
        Piece pc = piece_on(sq);
        if (pc != NO_PIECE) {
            PieceType baseType = var->unstackedPieceType[type_of(pc)];
            if (baseType != NO_PIECE_TYPE) {
                int orientation = orientation_on(sq);
                Piece base = make_piece(color_of(pc), baseType);
                Piece unpromoted = unpromoted_piece_on(sq);
                st->bycatchSquares |= sq;
                st->laserTransformedSquares |= sq;
                st->bycatchPieces[sq].set(pc, is_promoted(sq), unpromoted);
                remove_piece(sq);
                k ^= Zobrist::psq[pc][sq];
                st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]];
                if (type_of(pc) == PAWN)
                    st->pawnKey ^= Zobrist::psq[pc][sq];
                else
                    st->nonPawnMaterial[color_of(pc)] -= PieceValue[MG][pc];

                put_piece(base, sq);
                if (is_oriented(baseType))
                    set_orientation(sq, orientation);
                k ^= Zobrist::psq[base][sq];
                st->materialKey ^= Zobrist::psq[base][pieceCount[base] - 1];
                if (baseType == PAWN)
                    st->pawnKey ^= Zobrist::psq[base][sq];
                else
                    st->nonPawnMaterial[color_of(base)] += PieceValue[MG][base];
                if (Eval::useNNUE)
                {
                    append_dirty(st, pc, sq, SQ_NONE);
                    append_dirty(st, base, SQ_NONE, sq);
                }
                destroy_on_square(sq);
                continue;
            }

            // undo_move() undoes a capture transfer for every bycatch square
            // that is not blast-promoted or laser-transformed, so a destroyed
            // piece has to enter the hand/prison through the same path. A
            // square a blast already claimed keeps its original record: undo
            // restores the pre-move piece from it.
            const bool alreadyRecorded = bool(st->bycatchPieces[sq]);
            const bool capturedPromoted = is_promoted(sq);
            Piece unpromoted = unpromoted_piece_on(sq);
            int dirtyIdx = -1;
            if (Eval::useNNUE)
                dirtyIdx = append_dirty(st, pc, sq, SQ_NONE);

            if (!alreadyRecorded)
            {
                st->bycatchSquares |= sq;
                st->bycatchPieces[sq].set(pc, capturedPromoted, unpromoted);
                if (points_counting())
                    add_capture_points(st, us, pc);
            }

            remove_piece(sq);

            if (!alreadyRecorded)
            {
                Piece transferPiece = reserve_transfer_piece(*this, us, pc, capturedPromoted, unpromoted,
                                                             drop_loop(), var->captureToHandSide,
                                                             main_promotion_pawn_type(color_of(pc)));
                bool transferred = add_capture_transfer(st, transferPiece, &k);
                if (Eval::useNNUE && dirtyIdx >= 0 && transferred && capture_type() == HAND)
                {
                    // See remove_extra_capture: prison transfers carry no NNUE
                    // hand-feature delta and must not read the hand bucket.
                    st->dirtyPiece.handPiece[dirtyIdx] = transferPiece;
                    st->dirtyPiece.handCount[dirtyIdx] =
                        pieceCountInHand[color_of(transferPiece)][type_of(transferPiece)];
                }
            }

            k ^= Zobrist::psq[pc][sq];
            st->materialKey ^= Zobrist::psq[pc][pieceCount[pc]];
            if (type_of(pc) == PAWN)
                st->pawnKey ^= Zobrist::psq[pc][sq];
            else
                st->nonPawnMaterial[color_of(pc)] -= PieceValue[MG][pc];
            destroy_on_square(sq);
        }
    }
}

} // namespace Stockfish
