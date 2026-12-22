/*
  ffish.dll/.so - C API for Fairy-Stockfish (move generation / move validation)
  Derived from ffish.js, but without Emscripten bindings.
*/

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "misc.h"
#include "types.h"
#include "bitboard.h"
#include "evaluate.h"
#include "position.h"
#include "search.h"
#include "syzygy/tbprobe.h"
#include "thread.h"
#include "tt.h"
#include "uci.h"
#include "piece.h"
#include "variant.h"
#include "movegen.h"
#include "apiutil.h"

using namespace Stockfish;

typedef void* fsf_board;

typedef enum fsf_error_code {
  FSF_ERROR_NONE = 0,
  FSF_ERROR_INVALID_ARGUMENT = 1,
  FSF_ERROR_OOM = 2,
  FSF_ERROR_INTERNAL = 3
} fsf_error_code;

namespace {

constexpr const char* DELIM = " ";

thread_local fsf_error_code last_error_code = FSF_ERROR_NONE;

template <typename T>
T error_fallback();
template <>
const char* error_fallback<const char*>() { return nullptr; }
template <>
bool error_fallback<bool>() { return false; }
template <>
int error_fallback<int>() { return 0; }
template <>
fsf_board error_fallback<fsf_board>() { return nullptr; }

template <typename T, typename Fn>
T call_fsf(Fn&& fn) noexcept {
  last_error_code = FSF_ERROR_NONE;
  try {
    return fn();
  } catch (const std::bad_alloc&) {
    last_error_code = FSF_ERROR_OOM;
  } catch (const std::exception&) {
    last_error_code = FSF_ERROR_INTERNAL;
  } catch (...) {
    last_error_code = FSF_ERROR_INTERNAL;
  }
  return error_fallback<T>();
}

template <typename Fn>
void call_fsf_void(Fn&& fn) noexcept {
  last_error_code = FSF_ERROR_NONE;
  try {
    fn();
  } catch (const std::bad_alloc&) {
    last_error_code = FSF_ERROR_OOM;
  } catch (const std::exception&) {
    last_error_code = FSF_ERROR_INTERNAL;
  } catch (...) {
    last_error_code = FSF_ERROR_INTERNAL;
  }
}

void initialize_stockfish() {
  pieceMap.init();
  variants.init();
  UCI::init(Options);
  Bitboards::init();
  Position::init();
  Bitbases::init();
}

std::once_flag stockfish_init_flag;
std::atomic<fsf_error_code> init_error{FSF_ERROR_NONE};
// Process-wide lock for global variant state (piece maps, attack tables,
// variant registry). Every public Board method holds it for its whole body
// so a table refresh and the consumption of those tables are atomic against
// other threads' boards. Throughput note: this serializes all Board calls,
// including same-variant boards that would never trigger a rebuild. That is
// the simplest safe discipline; do not narrow the lock scope (e.g. locking
// only the refresh) without re-proving cross-variant exclusion.
std::recursive_mutex variant_state_mutex;

inline void ensure_stockfish_initialized() {
  const fsf_error_code previous = init_error.load(std::memory_order_acquire);
  if (previous == FSF_ERROR_OOM)
    throw std::bad_alloc();
  if (previous != FSF_ERROR_NONE)
    throw std::runtime_error("Fairy-Stockfish DLL initialization failed");
  try {
    std::call_once(stockfish_init_flag, []() { initialize_stockfish(); });
  } catch (const std::bad_alloc&) {
    init_error.store(FSF_ERROR_OOM, std::memory_order_release);
    throw;
  } catch (...) {
    init_error.store(FSF_ERROR_INTERNAL, std::memory_order_release);
    throw;
  }
}

inline void save_pop_back(std::string& s) {
  if (!s.empty())
    s.pop_back();
}

const Variant* get_variant(const std::string& uciVariant) {
  if (uciVariant.empty() || uciVariant == "Standard" || uciVariant == "standard")
    return variants.get("chess");
  // Unknown names resolve to nullptr so callers must diagnose them instead
  // of silently substituting another variant.
  return variants.get(uciVariant);
}

template <bool isUCI>
inline bool is_move_none(Move move, const std::string&, const Position&) {
  if (move == MOVE_NONE)
    return true;
  return false;
}

char* to_cstr(const std::string& s) {
  char* out = new char[s.size() + 1];
  std::memcpy(out, s.c_str(), s.size() + 1);
  return out;
}

Notation to_notation(int n) {
  switch (n) {
  case NOTATION_SAN: return NOTATION_SAN;
  case NOTATION_LAN: return NOTATION_LAN;
  case NOTATION_SHOGI_HOSKING: return NOTATION_SHOGI_HOSKING;
  case NOTATION_SHOGI_HODGES: return NOTATION_SHOGI_HODGES;
  case NOTATION_SHOGI_HODGES_NUMBER: return NOTATION_SHOGI_HODGES_NUMBER;
  case NOTATION_JANGGI: return NOTATION_JANGGI;
  case NOTATION_XIANGQI_WXF: return NOTATION_XIANGQI_WXF;
  case NOTATION_THAI_SAN: return NOTATION_THAI_SAN;
  case NOTATION_THAI_LAN: return NOTATION_THAI_LAN;
  default: return NOTATION_DEFAULT;
  }
}

}  // namespace

class Board {
private:
  const Variant* v = nullptr;
  StateListPtr states;
  Position pos;
  Thread* thread = nullptr;
  std::vector<Move> moveStack;
  std::vector<std::string> moveStackUCI;
  bool is960;

public:
  Board() : Board("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false) {}
  Board(std::string uciVariant) : Board(uciVariant, "", false) {}
  Board(std::string uciVariant, std::string fen) : Board(uciVariant, fen, false) {}
  Board(std::string uciVariant, std::string fen, bool is960) { init(uciVariant, fen, is960); }
  bool valid() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    return v != nullptr;
  }

  std::string legal_moves() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::string moves;
    for (const ExtMove& move : MoveList<LEGAL>(pos)) {
      moves += UCI::move(pos, move);
      moves += DELIM;
    }
    save_pop_back(moves);
    return moves;
  }

  std::string legal_moves_san() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::string movesSan;
    for (const ExtMove& move : MoveList<LEGAL>(pos)) {
      movesSan += SAN::move_to_san(pos, move, NOTATION_SAN);
      movesSan += DELIM;
    }
    save_pop_back(movesSan);
    return movesSan;
  }

  int number_legal_moves() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return MoveList<LEGAL>(pos).size();
  }

  bool push(std::string uciMove) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    const Move move = UCI::to_move(pos, uciMove);
    if (is_move_none<true>(move, uciMove, pos))
      return false;
    do_move(move, uciMove);
    return true;
  }

  bool push_san(std::string sanMove) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    return push_san(sanMove, NOTATION_SAN);
  }

  bool push_san(std::string sanMove, Notation notation) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    Move foundMove = MOVE_NONE;
    for (const ExtMove& move : MoveList<LEGAL>(pos)) {
      if (sanMove == SAN::move_to_san(pos, move, notation)) {
        foundMove = move;
        break;
      }
    }
    if (is_move_none<false>(foundMove, sanMove, pos))
      return false;
    do_move(foundMove, UCI::move(pos, foundMove));
    return true;
  }

  bool pop() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    if (moveStack.empty() || states->size() <= 1)
      return false;
    pos.undo_move(moveStack.back());
    moveStack.pop_back();
    moveStackUCI.pop_back();
    states->pop_back();
    return true;
  }

  void reset() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    set_fen(v->startFen);
  }

  bool is_960() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    return is960;
  }

  std::string fen() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.fen();
  }
  std::string fen(bool showPromoted) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.fen(false, showPromoted);
  }
  std::string fen(bool showPromoted, int countStarted) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.fen(false, showPromoted, countStarted);
  }

  bool set_fen(std::string fenStr) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    if (FEN::validate_fen(fenStr, v, is960) != FEN::FEN_OK)
      return false;
    resetStates();
    moveStack.clear();
    moveStackUCI.clear();
    pos.set(v, fenStr, is960, &states->back(), thread);
    return true;
  }

  std::string san_move(std::string uciMove) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    return san_move(uciMove, NOTATION_SAN);
  }

  std::string san_move(std::string uciMove, Notation notation) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    const Move move = UCI::to_move(pos, uciMove);
    if (is_move_none<true>(move, uciMove, pos))
      return "";
    return SAN::move_to_san(pos, move, notation);
  }

  std::string variation_san(std::string uciMoves, Notation notation, bool moveNumbers) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::stringstream ss(uciMoves);
    std::vector<Move> moves;
    std::string variationSan;
    std::string uciMove;
    bool first = true;
    std::size_t pushedStates = 0;

    auto rollback = [&]() {
      for (auto rIt = std::rbegin(moves); rIt != std::rend(moves); ++rIt)
        pos.undo_move(*rIt);
      for (std::size_t i = 0; i < pushedStates; ++i)
        states->pop_back();
      pushedStates = 0;
    };

    while (std::getline(ss, uciMove, ' ')) {
      if (uciMove.empty())
        continue;
      const Move move = UCI::to_move(pos, uciMove);
      if (is_move_none<true>(move, uciMove, pos)) {
        rollback();
        return "";
      }
      moves.emplace_back(move);
      if (first)
      {
        first = false;
        if (moveNumbers)
        {
          variationSan = std::to_string(fullmove_number());
          variationSan += (pos.side_to_move() == WHITE) ? ". " : "...";
        }
      }
      else
      {
        if (moveNumbers && pos.side_to_move() == WHITE)
        {
          variationSan += DELIM;
          variationSan += std::to_string(fullmove_number());
          variationSan += ".";
        }
        variationSan += DELIM;
      }
      variationSan += SAN::move_to_san(pos, moves.back(), notation);
      states->emplace_back();
      pos.do_move(moves.back(), states->back());
      ++pushedStates;
    }

    rollback();

    return variationSan;
  }

  bool turn() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return !pos.side_to_move();
  }
  int fullmove_number() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.game_ply() / 2 + 1;
  }
  int halfmove_clock() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.rule50_count();
  }
  int game_ply() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.game_ply();
  }

  bool has_insufficient_material(bool turnColor) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return Stockfish::has_insufficient_material(turnColor ? WHITE : BLACK, pos);
  }

  bool is_insufficient_material() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    if (pos.count<KING>() == 0 && pos.king_type() == NO_PIECE_TYPE && !pos.pseudo_royal_types() && !pos.anti_royal_types())
      return false;
    return Stockfish::has_insufficient_material(WHITE, pos) && Stockfish::has_insufficient_material(BLACK, pos);
  }

  bool is_game_over(bool claim_draw) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    Value result;
    if (pos.is_immediate_game_end(result))
      return true;
    if (is_insufficient_material())
      return true;
    if (claim_draw && pos.is_optional_game_end())
      return true;
    return MoveList<LEGAL>(pos).size() == 0;
  }

  std::string result(bool claim_draw) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    Value res;
    bool gameEnd = pos.is_immediate_game_end(res);
    if (!gameEnd && is_insufficient_material()) {
      gameEnd = true;
      res = VALUE_DRAW;
    }
    if (!gameEnd && MoveList<LEGAL>(pos).size() == 0) {
      gameEnd = true;
      res = pos.evasion_checkers() ? pos.checkmate_value() : pos.stalemate_value();
    }
    if (!gameEnd && claim_draw)
      gameEnd = pos.is_optional_game_end(res);

    if (!gameEnd)
      return "*";
    if (res == 0) {
      if (pos.material_counting())
        res = pos.material_counting_result();
      if (res == 0)
        return "1/2-1/2";
    }
    if (pos.side_to_move() == BLACK)
      res = -res;
    return (res > 0) ? "1-0" : "0-1";
  }

  std::string checked_pieces() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    Bitboard checked = Stockfish::checked(pos);
    std::string squares;
    while (checked) {
      Square sr = pop_lsb(checked);
      squares += UCI::square(pos, sr);
      squares += DELIM;
    }
    save_pop_back(squares);
    return squares;
  }

  std::string evasion_checked_pieces() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    Bitboard checked = Stockfish::evasion_checked(pos);
    std::string squares;
    while (checked) {
      Square sr = pop_lsb(checked);
      squares += UCI::square(pos, sr);
      squares += DELIM;
    }
    save_pop_back(squares);
    return squares;
  }

  bool is_check() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return Stockfish::checked(pos);
  }
  bool is_real_check() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.evasion_checkers();
  }
  bool is_bikjang() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    return pos.bikjang();
  }
  bool is_capture(std::string uciMove) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    bool result = false;
    try_is_capture(uciMove, result);
    return result;
  }

  bool try_is_capture(std::string uciMove, bool& result) const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    const Move move = UCI::to_move(pos, uciMove);
    if (is_move_none<true>(move, uciMove, pos))
      return false;
    result = pos.capture(move);
    return true;
  }

  std::string move_stack() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::string moves;
    for (const auto& uci : moveStackUCI) {
      moves += uci;
      moves += DELIM;
    }
    save_pop_back(moves);
    return moves;
  }

  void push_moves(std::string uciMoves) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    int applied;
    push_moves_checked(uciMoves, applied);
  }

  bool push_moves_checked(std::string uciMoves, int& applied) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    applied = 0;
    std::stringstream ss(uciMoves);
    std::string uciMove;
    while (std::getline(ss, uciMove, ' ')) {
      if (uciMove.empty())
        continue;
      if (!push(uciMove))
        return false;
      ++applied;
    }
    return true;
  }

  void push_san_moves(std::string sanMoves, Notation notation = NOTATION_SAN) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    int applied;
    push_san_moves_checked(sanMoves, notation, applied);
  }

  bool push_san_moves_checked(std::string sanMoves, Notation notation, int& applied) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    applied = 0;
    std::stringstream ss(sanMoves);
    std::string sanMove;
    while (std::getline(ss, sanMove, ' ')) {
      if (sanMove.empty())
        continue;
      if (!push_san(sanMove, notation))
        return false;
      ++applied;
    }
    return true;
  }

  std::string pocket(bool color) {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    const Color c = Color(!color);
    std::string pocketStr;
    for (PieceType pt = KING; pt >= PAWN; --pt)
      for (int i = 0; i < pos.count_in_hand(c, pt); ++i)
        pocketStr += pos.piece_to_char()[make_piece(BLACK, pt)];
    return pocketStr;
  }

  std::string to_string() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::string stringBoard;
    for (Rank r = pos.max_rank(); r >= RANK_1; --r) {
      for (File f = FILE_A; f <= pos.max_file(); ++f) {
        if (f != FILE_A)
          stringBoard += " ";
        const Piece p = pos.piece_on(make_square(f, r));
        stringBoard += (p == NO_PIECE) ? '.' : pos.piece_to_char()[p];
      }
      if (r != RANK_1)
        stringBoard += "\n";
    }
    return stringBoard;
  }

  std::string to_verbose_string() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    sync_tables();
    std::stringstream ss;
    operator<<(ss, pos);
    return ss.str();
  }

  std::string variant() {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    for (auto it = variants.begin(); it != variants.end(); ++it)
      if (it->second == v)
        return it->first;
    return "unknown";
  }

private:
  // Rebuild global piece/attack tables for this board's variant (see the
  // ffishjs twin). Every public Board method holds variant_state_mutex for
  // its whole body, so refresh and table consumption are atomic against
  // other threads' boards: a thread cannot rewrite the tables (or free
  // PieceInfo via PieceMap::clear_all) while another thread generates
  // moves. The mutex is recursive because Board methods delegate to each
  // other (reset->set_fen, is_game_over/result->is_insufficient_material,
  // variation_san->fullmove_number, is_capture->try_is_capture,
  // push_*->push). Private helpers below run under the caller's lock.
  // sync_tables() re-locks defensively: harmless under the recursive mutex,
  // and keeps the refresh safe if a future caller forgets the outer lock.
  void sync_tables() const {
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    UCI::init_variant(v);
  }

  void resetStates() { states = StateListPtr(new std::deque<StateInfo>(1)); }

  void do_move(Move move, const std::string& uciMove) {
    states->emplace_back();
    pos.do_move(move, states->back());
    moveStack.emplace_back(move);
    moveStackUCI.emplace_back(uciMove);
  }

  void init(std::string uciVariant, std::string fen, bool is960Flag) {
    ensure_stockfish_initialized();
    std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
    v = get_variant(uciVariant);
    if (!v)
      return;
    UCI::init_variant(v);
    if (fen.empty())
      fen = v->startFen;
    if (FEN::validate_fen(fen, v, is960Flag) != FEN::FEN_OK) {
      v = nullptr;
      return;
    }
    resetStates();
    pos.set(v, fen, is960Flag, &states->back(), thread);
    is960 = is960Flag;
  }
};

namespace ffish {

std::string info() { return engine_info(); }

template <typename T>
bool set_option(std::string name, T value) {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  if (!Options.count(name))
    return false;
  Options[name] = value;
  return true;
}

std::string available_variants() {
  ensure_stockfish_initialized();
  std::string available;
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  for (const std::string& variant : variants.get_keys()) {
    available += variant;
    available += DELIM;
  }
  save_pop_back(available);
  return available;
}

int try_load_variant_config(std::string variantInitContent) {
  std::stringstream ss(variantInitContent);
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  const size_t before = variants.size();
  variants.parse_istream<false>(ss);
  Options["UCI_Variant"].set_combo(variants.get_keys());
  // Existing variant names are skipped, never replaced.
  return int(variants.size() - before);
}

void load_variant_config(std::string variantInitContent) {
  (void)try_load_variant_config(std::move(variantInitContent));
}

bool captures_to_hand(std::string uciVariant) {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  const Variant* v = get_variant(uciVariant);
  return v && v->captureType != MOVE_OUT;
}

std::string starting_fen(std::string uciVariant) {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  const Variant* v = get_variant(uciVariant);
  return v ? v->startFen : "";
}

int validate_fen(std::string fen, std::string uciVariant, bool chess960) {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  const Variant* v = get_variant(uciVariant);
  if (!v)
      return FEN::FEN_INVALID_VARIANT;
  return FEN::validate_fen(fen, v, chess960);
}

int validate_position(std::string fen, std::string uciVariant, std::string uciMoves, bool chess960) {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  const Variant* v = get_variant(uciVariant);
  if (!v)
      return FEN::FEN_INVALID_VARIANT;
  std::stringstream ss(uciMoves);
  std::string token;
  std::vector<std::string> moves;
  while (std::getline(ss, token, ' ')) {
    if (!token.empty())
      moves.push_back(token);
  }
  return FEN::validate_position(fen, v, moves, chess960);
}

}  // namespace ffish

#if defined(_WIN32)
#  define FSF_API __declspec(dllexport)
#else
#  define FSF_API __attribute__((visibility("default")))
#endif

extern "C" {

FSF_API void fsf_init() {
  call_fsf_void([&]() {
    ensure_stockfish_initialized();
  });
}

FSF_API fsf_error_code fsf_last_error_code() {
  return last_error_code;
}

FSF_API fsf_board fsf_new_board(const char* variant, const char* fen, bool is960) {
  return call_fsf<fsf_board>([&]() -> fsf_board {
  auto* board = new Board(variant ? variant : "chess", fen ? fen : "", is960);
  if (board->valid())
    return board;
  delete board;
  return nullptr;
  });
}

FSF_API void fsf_free_board(fsf_board b) {
  call_fsf_void([&]() { delete static_cast<Board*>(b);
  });
}

FSF_API const char* fsf_legal_moves(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->legal_moves() : "");
  });
}
FSF_API const char* fsf_legal_moves_san(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->legal_moves_san() : "");
  });
}
FSF_API int fsf_number_legal_moves(fsf_board b) {
  return call_fsf<int>([&]() -> int { return b ? static_cast<Board*>(b)->number_legal_moves() : 0;
  });
}

FSF_API bool fsf_push(fsf_board b, const char* uci) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->push(uci ? uci : "");
  });
}
FSF_API bool fsf_push_san(fsf_board b, const char* san, int notation) {
  return call_fsf<bool>([&]() -> bool {
  return b && static_cast<Board*>(b)->push_san(san ? san : "", to_notation(notation));
  });
}
FSF_API void fsf_pop(fsf_board b) {
  call_fsf_void([&]() { if (b) (void)static_cast<Board*>(b)->pop();
  });
}
FSF_API void fsf_reset(fsf_board b) {
  call_fsf_void([&]() { if (b) static_cast<Board*>(b)->reset();
  });
}

FSF_API const char* fsf_fen(fsf_board b, bool showPromoted, int countStarted) {
  return call_fsf<const char*>([&]() -> const char* {
  return to_cstr(b ? static_cast<Board*>(b)->fen(showPromoted, countStarted) : "");
  });
}

FSF_API bool fsf_set_fen(fsf_board b, const char* fen) {
  return call_fsf<bool>([&]() -> bool {
  return b && static_cast<Board*>(b)->set_fen(fen ? fen : "");
  });
}

FSF_API const char* fsf_san_move(fsf_board b, const char* uciMove, int notation) {
  return call_fsf<const char*>([&]() -> const char* {
  return to_cstr(b ? static_cast<Board*>(b)->san_move(uciMove ? uciMove : "", to_notation(notation)) : "");
  });
}

FSF_API const char* fsf_variation_san(fsf_board b, const char* uciMoves, int notation, bool moveNumbers) {
  return call_fsf<const char*>([&]() -> const char* {
  return to_cstr(b ? static_cast<Board*>(b)->variation_san(uciMoves ? uciMoves : "", to_notation(notation), moveNumbers) : "");
  });
}

FSF_API bool fsf_turn(fsf_board b) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->turn();
  });
}
FSF_API int fsf_fullmove_number(fsf_board b) {
  return call_fsf<int>([&]() -> int { return b ? static_cast<Board*>(b)->fullmove_number() : 0;
  });
}
FSF_API int fsf_halfmove_clock(fsf_board b) {
  return call_fsf<int>([&]() -> int { return b ? static_cast<Board*>(b)->halfmove_clock() : 0;
  });
}
FSF_API int fsf_game_ply(fsf_board b) {
  return call_fsf<int>([&]() -> int { return b ? static_cast<Board*>(b)->game_ply() : 0;
  });
}

FSF_API bool fsf_has_insufficient_material(fsf_board b, bool turnColor) {
  return call_fsf<bool>([&]() -> bool {
  return b && static_cast<Board*>(b)->has_insufficient_material(turnColor);
  });
}
FSF_API bool fsf_is_insufficient_material(fsf_board b) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->is_insufficient_material();
  });
}

FSF_API bool fsf_is_game_over(fsf_board b, bool claim_draw) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->is_game_over(claim_draw);
  });
}
FSF_API const char* fsf_result(fsf_board b, bool claim_draw) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->result(claim_draw) : "");
  });
}

FSF_API const char* fsf_checked_pieces(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->checked_pieces() : "");
  });
}
FSF_API const char* fsf_evasion_checked_pieces(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->evasion_checked_pieces() : "");
  });
}
FSF_API bool fsf_is_check(fsf_board b) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->is_check();
  });
}
FSF_API bool fsf_is_real_check(fsf_board b) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->is_real_check();
  });
}
FSF_API bool fsf_is_bikjang(fsf_board b) {
  return call_fsf<bool>([&]() -> bool { return b && static_cast<Board*>(b)->is_bikjang();
  });
}
FSF_API bool fsf_is_capture(fsf_board b, const char* uciMove) {
  return call_fsf<bool>([&]() -> bool {
  return b && static_cast<Board*>(b)->is_capture(uciMove ? uciMove : "");
  });
}
FSF_API bool fsf_try_is_capture(fsf_board b, const char* uciMove, bool* result) {
  return call_fsf<bool>([&]() -> bool {
    if (!result)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    *result = false;
    return b && static_cast<Board*>(b)->try_is_capture(uciMove ? uciMove : "", *result);
  });
}

FSF_API const char* fsf_move_stack(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->move_stack() : "");
  });
}
FSF_API void fsf_push_moves(fsf_board b, const char* uciMoves) {
  call_fsf_void([&]() { if (b) static_cast<Board*>(b)->push_moves(uciMoves ? uciMoves : "");
  });
}
FSF_API void fsf_push_san_moves(fsf_board b, const char* sanMoves, int notation) {
  call_fsf_void([&]() {
  if (b) static_cast<Board*>(b)->push_san_moves(sanMoves ? sanMoves : "", to_notation(notation));
  });
}
FSF_API bool fsf_try_push_moves(fsf_board b, const char* uciMoves, int* applied) {
  return call_fsf<bool>([&]() -> bool {
    if (!applied)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    *applied = 0;
    return b && static_cast<Board*>(b)->push_moves_checked(uciMoves ? uciMoves : "", *applied);
  });
}
FSF_API bool fsf_try_push_san_moves(fsf_board b, const char* sanMoves, int notation, int* applied) {
  return call_fsf<bool>([&]() -> bool {
    if (!applied)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    *applied = 0;
    return b && static_cast<Board*>(b)->push_san_moves_checked(sanMoves ? sanMoves : "", to_notation(notation), *applied);
  });
}

FSF_API const char* fsf_pocket(fsf_board b, bool color) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->pocket(color) : "");
  });
}
FSF_API const char* fsf_board_string(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->to_string() : "");
  });
}
FSF_API const char* fsf_board_verbose_string(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->to_verbose_string() : "");
  });
}
FSF_API const char* fsf_board_variant(fsf_board b) {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(b ? static_cast<Board*>(b)->variant() : "");
  });
}

FSF_API const char* fsf_available_variants() {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(ffish::available_variants());
  });
}
FSF_API const char* fsf_variant_info(const char* variant) {
  return call_fsf<const char*>([&]() -> const char* {
  ensure_stockfish_initialized();
  std::lock_guard<std::recursive_mutex> lock(variant_state_mutex);
  return to_cstr(variant_info_json(variant ? variant : ""));
  });
}
FSF_API void fsf_load_variant_config(const char* content) {
  call_fsf_void([&]() {
  ffish::load_variant_config(content ? content : "");
  });
}
FSF_API int fsf_try_load_variant_config(const char* content) {
  return call_fsf<int>([&]() -> int {
  return ffish::try_load_variant_config(content ? content : "");
  });
}
FSF_API int fsf_validate_fen(const char* fen, const char* variant, bool is960) {
  return call_fsf<int>([&]() -> int {
  return ffish::validate_fen(fen ? fen : "", variant ? variant : "chess", is960);
  });
}
FSF_API int fsf_validate_position(const char* fen, const char* variant, bool is960, const char* uciMoves) {
  return call_fsf<int>([&]() -> int {
  return ffish::validate_position(fen ? fen : "", variant ? variant : "chess", uciMoves ? uciMoves : "", is960);
  });
}
FSF_API const char* fsf_starting_fen(const char* variant) {
  return call_fsf<const char*>([&]() -> const char* {
  return to_cstr(ffish::starting_fen(variant ? variant : "chess"));
  });
}
FSF_API bool fsf_captures_to_hand(const char* variant) {
  return call_fsf<bool>([&]() -> bool {
  return ffish::captures_to_hand(variant ? variant : "chess");
  });
}

FSF_API const char* fsf_info() {
  return call_fsf<const char*>([&]() -> const char* { return to_cstr(ffish::info());
  });
}
FSF_API void fsf_set_option_str(const char* name, const char* value) {
  call_fsf_void([&]() {
  if (name && value) ffish::set_option<std::string>(name, value);
  });
}
FSF_API void fsf_set_option_int(const char* name, int value) {
  call_fsf_void([&]() {
  if (name) ffish::set_option<int>(name, value);
  });
}
FSF_API void fsf_set_option_bool(const char* name, bool value) {
  call_fsf_void([&]() {
  if (name) ffish::set_option<bool>(name, value);
  });
}
FSF_API bool fsf_try_set_option_str(const char* name, const char* value) {
  return call_fsf<bool>([&]() -> bool {
    if (!name || !value)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    return ffish::set_option<std::string>(name, value);
  });
}
FSF_API bool fsf_try_set_option_int(const char* name, int value) {
  return call_fsf<bool>([&]() -> bool {
    if (!name)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    return ffish::set_option<int>(name, value);
  });
}
FSF_API bool fsf_try_set_option_bool(const char* name, bool value) {
  return call_fsf<bool>([&]() -> bool {
    if (!name)
    {
      last_error_code = FSF_ERROR_INVALID_ARGUMENT;
      return false;
    }
    return ffish::set_option<bool>(name, value);
  });
}

FSF_API void fsf_free(const char* p) {
  call_fsf_void([&]() { delete[] p;
  });
}

}  // extern "C"
