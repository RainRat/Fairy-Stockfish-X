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

#ifndef MOVEGEN_H_INCLUDED
#define MOVEGEN_H_INCLUDED

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <new>
#include <type_traits>

#include "types.h"

namespace Stockfish {

class Position;

enum GenType {
  CAPTURES,
  QUIETS,
  QUIET_CHECKS,
  EVASIONS,
  EVASION_CANDIDATES,
  NON_EVASIONS,
  LEGAL
};

struct ExtMove {
  Move move;
  int value;

  operator Move() const { return move; }
  void operator=(Move m) { move = m; }

  // Inhibit unwanted implicit conversions to Move
  // with an ambiguity that yields to a compile error.
  operator float() const = delete;
};

static_assert(std::is_trivially_copyable<ExtMove>::value, "ExtMove must be trivially copyable");

inline bool operator<(const ExtMove& f, const ExtMove& s) {
  return f.value < s.value;
}

constexpr size_t MOVE_BUFFER_RETENTION_CAP = size_t(DEFAULT_MOVE_BUFFER_CAPACITY) * 4;
constexpr size_t MAX_MOVE_BUFFER_CAPACITY = size_t(1) << 20;

/// Non-copyable, non-movable RAII lease from the thread-local move buffer pool.
class MoveBuffer {
public:
  MoveBuffer() = default;
  explicit MoveBuffer(size_t minCapacity) { acquire(minCapacity); }
  ~MoveBuffer() { release(); }

  MoveBuffer(const MoveBuffer&) = delete;
  MoveBuffer& operator=(const MoveBuffer&) = delete;
  MoveBuffer(MoveBuffer&&) = delete;
  MoveBuffer& operator=(MoveBuffer&&) = delete;

  void acquire(size_t minCapacity = DEFAULT_MOVE_BUFFER_CAPACITY);
  void release();
  void grow(size_t minCapacity, size_t usedCount);

  bool acquired() const { return data_ != nullptr; }
  ExtMove* data() { return data_; }
  const ExtMove* data() const { return data_; }
  size_t capacity() const { return capacity_; }

private:
  void* ownerPool_ = nullptr;
  size_t slotIndex_ = 0;
  ExtMove* data_ = nullptr;
  size_t capacity_ = 0;
};

template<GenType>
size_t generate(const Position& pos, MoveBuffer& buffer, size_t startOffset = 0);

template<GenType>
size_t generate_without_potions(const Position& pos, MoveBuffer& buffer, size_t startOffset = 0);

template<> size_t generate<EVASION_CANDIDATES>(const Position&, MoveBuffer&, size_t);
template<> size_t generate_without_potions<EVASION_CANDIDATES>(const Position&, MoveBuffer&, size_t);
template<> size_t generate<LEGAL>(const Position&, MoveBuffer&, size_t);

template<GenType>
size_t append_potions(const Position& pos, MoveBuffer& buffer,
                      size_t listBeginOffset, size_t baseEndOffset,
                      bool pruneUseless = false);

// Validate one encoded potion move without expanding the complete potion list.
bool potion_move_pseudo_legal(const Position& pos, Move move);

/// The MoveList struct is a simple wrapper around generate(). It sometimes comes
/// in handy to use this class instead of the low level generate() function.
template<GenType T>
struct MoveList {

  MoveList(const MoveList&) = delete;
  MoveList& operator=(const MoveList&) = delete;
  MoveList(MoveList&&) = delete;
  MoveList& operator=(MoveList&&) = delete;

  explicit MoveList(const Position& pos);
  ~MoveList() = default;

  const ExtMove* begin() const { return buffer.data(); }
  const ExtMove* end() const { return buffer.data() + count; }
  size_t size() const { return count; }
  bool contains(Move move) const {
    return std::find(begin(), end(), move) != end();
  }

private:
  MoveBuffer buffer;
  size_t count = 0;
};

} // namespace Stockfish

#endif // #ifndef MOVEGEN_H_INCLUDED
