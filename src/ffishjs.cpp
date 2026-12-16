/*
  ffish.js, a JavaScript chess variant library derived from Fairy-Stockfish
  Copyright (C) 2022 Fabian Fichter, Johannes Czech

  ffish.js is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  ffish.js is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <emscripten.h>
#include <emscripten/bind.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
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

using namespace emscripten;

using namespace Stockfish;

void initialize_stockfish();

namespace {
std::atomic<bool> logReadGamePgnMoves{false};
std::once_flag stockfish_init_flag;
std::mutex variant_state_mutex;

void ensure_stockfish_initialized() {
  std::call_once(stockfish_init_flag, []() { initialize_stockfish(); });
}

[[noreturn]] void throw_js_error(const std::string& message) {
  val::global("Error").new_(message).throw_();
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

#define DELIM " "

inline void save_pop_back(std::string& s) {
  if (s.size() != 0) {
    s.pop_back();
  }
}

const Variant* get_variant(const std::string& uciVariant) {
  if (uciVariant.size() == 0 || uciVariant == "Standard" || uciVariant == "standard")
    return variants.get("chess");
  return variants.get(uciVariant);
}

template <bool isUCI>
inline bool is_move_none(Move move, const std::string&, const Position&) {
  if (move == MOVE_NONE)
    return true;
  return false;
}

class Board {
  // note: we can't use references for strings here due to conversion to JavaScript
private:
  const Variant* v;
  StateListPtr states;
  Position pos;
  std::vector<Move> moveStack;
  std::vector<std::string> moveStackUCI;
  bool is960;

public:
  Board():
    Board("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1" , false) {
  }

  Board(std::string uciVariant):
    Board(uciVariant, "", false) {
  }

  Board(std::string uciVariant, std::string fen):
    Board(uciVariant, fen, false) {
  }

  Board(std::string uciVariant, std::string fen, bool is960) {
    init(uciVariant, fen, is960);
  }

  std::string legal_moves() {
    sync_tables();
    std::string moves;
    for (const ExtMove& move : MoveList<LEGAL>(this->pos)) {
      moves += UCI::move(this->pos, move);
      moves += DELIM;
    }
    save_pop_back(moves);
    return moves;
  }

  std::string legal_moves_san() {
    sync_tables();
    std::string movesSan;
    for (const ExtMove& move : MoveList<LEGAL>(this->pos)) {
      movesSan += SAN::move_to_san(this->pos, move, NOTATION_SAN);
      movesSan += DELIM;
    }
    save_pop_back(movesSan);
    return movesSan;
  }

  int number_legal_moves() const {
    sync_tables();
    return MoveList<LEGAL>(pos).size();
  }

  bool push(std::string uciMove) {
    sync_tables();
    const Move move = UCI::to_move(this->pos, uciMove);
    if (is_move_none<true>(move, uciMove, pos))
      return false;
    do_move(move);
    moveStackUCI.emplace_back(uciMove);
    return true;
  }

  bool push_san(std::string sanMove) {
    return push_san(sanMove, NOTATION_SAN);
  }

  // Leave the position unchanged if the SAN move doesn't match a legal move.
  bool push_san(std::string sanMove, Notation notation) {
    sync_tables();
    Move foundMove = MOVE_NONE;
    for (const ExtMove& move : MoveList<LEGAL>(pos)) {
      if (sanMove == SAN::move_to_san(this->pos, move, notation)) {
        foundMove = move;
        break;
      }
    }
    if (is_move_none<false>(foundMove, sanMove, pos))
      return false;
    std::string uciMove = UCI::move(this->pos, foundMove);
    do_move(foundMove);
    moveStackUCI.emplace_back(uciMove);
    return true;
  }

  bool pop() {
    sync_tables();
    if (moveStack.empty() || states->size() <= 1)
      return false;

    pos.undo_move(this->moveStack.back());
    moveStack.pop_back();
    moveStackUCI.pop_back();
    states->pop_back();
    return true;
  }

  void reset() {
    set_fen(v->startFen);
  }

  bool is_960() const {
    return is960;
  }

  std::string fen() const {
    sync_tables();
    return this->pos.fen();
  }

  std::string fen(bool showPromoted) const {
    sync_tables();
    return this->pos.fen(false, showPromoted);
  }

  std::string fen(bool showPromoted, int countStarted) const {
    sync_tables();
    return this->pos.fen(false, showPromoted, countStarted);
  }

  void set_fen(std::string fen) {
    sync_tables();
    const FEN::FenValidation validation = FEN::validate_fen(fen, v, is960);
    if (validation != FEN::FEN_OK)
        throw_js_error("Invalid FEN (validation error " + std::to_string(validation) + ").");
    resetStates();
    moveStack.clear();
    moveStackUCI.clear();
    pos.set(v, fen, is960, &states->back(), Threads.empty() ? nullptr : Threads.main());
  }

  // note: const identifier for pos not possible due to SAN::move_to_san()
  std::string san_move(std::string uciMove) {
    return san_move(uciMove, NOTATION_SAN);
  }

  std::string san_move(std::string uciMove, Notation notation) {
    sync_tables();
    const Move move = UCI::to_move(this->pos, uciMove);
    if (is_move_none<true>(move, uciMove, pos))
      return "";
    return SAN::move_to_san(this->pos, move, notation);
  }

  std::string variation_san(std::string uciMoves) {
    return variation_san(uciMoves, NOTATION_SAN, true);
  }

  std::string variation_san(std::string uciMoves, Notation notation) {
    return variation_san(uciMoves, notation, true);
  }

  std::string variation_san(std::string uciMoves, Notation notation, bool moveNumbers) {
    sync_tables();
    std::stringstream ss(uciMoves);
    std::vector<Move> moves;
    std::string variationSan = "";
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
      const Move move = UCI::to_move(this->pos, uciMove);
      if (is_move_none<true>(move, uciMove, pos))
      {
        rollback();
        return "";
      }
      moves.emplace_back(move);
      if (first) {
        first = false;
        if (moveNumbers) {
          variationSan = std::to_string(fullmove_number());
          if (pos.side_to_move() == WHITE)
          variationSan += ". ";
          else
          variationSan += "...";
        }
        variationSan += SAN::move_to_san(this->pos, moves.back(), Notation(notation));
      }
      else {
        if (moveNumbers && pos.side_to_move() == WHITE) {
          variationSan += DELIM;
          variationSan += std::to_string(fullmove_number());
          variationSan += ".";
        }
        variationSan += DELIM;
        variationSan += SAN::move_to_san(this->pos, moves.back(), Notation(notation));
      }
      states->emplace_back();
      pos.do_move(moves.back(), states->back());
      ++pushedStates;
    }

    // recover initial state
    rollback();

    return variationSan;
  }

  // returns true for WHITE and false for BLACK
  bool turn() const {
    sync_tables();
    return !pos.side_to_move();
  }

  int fullmove_number() const {
    sync_tables();
    return pos.game_ply() / 2 + 1;
  }

  int halfmove_clock() const {
    sync_tables();
    return pos.rule50_count();
  }

  int game_ply() const {
    sync_tables();
    return pos.game_ply();
  }

  bool has_insufficient_material(bool turn) const {
    sync_tables();
    return Stockfish::has_insufficient_material(turn ? WHITE : BLACK, pos);
  }

  bool is_insufficient_material() const {
    sync_tables();
    if (pos.count<KING>() == 0 && pos.king_type() == NO_PIECE_TYPE && !pos.pseudo_royal_types() && !pos.anti_royal_types())
      return false;
    return Stockfish::has_insufficient_material(WHITE, pos) && Stockfish::has_insufficient_material(BLACK, pos);
  }

  bool is_game_over() const {
    return is_game_over(false);
  }

  bool is_game_over(bool claim_draw) const {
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

  std::string result() const {
    return result(false);
  }

  std::string result(bool claim_draw) const {
    sync_tables();
    Value result;
    bool gameEnd = pos.is_immediate_game_end(result);
    if (!gameEnd) {
      if (is_insufficient_material()) {
        gameEnd = true;
        result = VALUE_DRAW;
      }
    }
    if (!gameEnd && MoveList<LEGAL>(pos).size() == 0) {
      gameEnd = true;
      result = pos.evasion_checkers() ? pos.checkmate_value() : pos.stalemate_value();
    }
    if (!gameEnd && claim_draw)
      gameEnd = pos.is_optional_game_end(result);

    if (!gameEnd)
      return "*";
    if (result == 0) {
      if (pos.material_counting())
        result = pos.material_counting_result();
      if (result == 0)
        return "1/2-1/2";
    }
    if (pos.side_to_move() == BLACK)
      result = -result;
    if (result > 0)
      return "1-0";
    else
      return "0-1";
  }

  std::string checked_pieces() const {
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
    sync_tables();
    return Stockfish::checked(pos);
  }

  bool is_real_check() const {
    sync_tables();
    return pos.evasion_checkers();
  }

  bool is_bikjang() const {
    sync_tables();
    return pos.bikjang();
  }

  bool is_capture(std::string uciMove) const {
    sync_tables();
    Move move = UCI::to_move(pos, uciMove);
    if (move == MOVE_NONE)
      throw_js_error("Invalid move '" + uciMove + "'");
    return pos.capture(move);
  }

  std::string move_stack() const {
    sync_tables();
    std::string moves;
    for(auto it = std::begin(moveStackUCI); it != std::end(moveStackUCI); ++it) {
      moves += *it;
      moves += DELIM;
    }
    save_pop_back(moves);
    return moves;
  }

  void push_moves(std::string uciMoves) {
    std::stringstream ss(uciMoves);
    std::string uciMove;
    while (std::getline(ss, uciMove, ' ')) {
      if (uciMove.empty())
        continue;
      if (!push(uciMove))
        break;
    }
  }

  void push_san_moves(std::string sanMoves) {
    return push_san_moves(sanMoves, NOTATION_SAN);
  }

  void push_san_moves(std::string sanMoves, Notation notation) {
    std::stringstream ss(sanMoves);
    std::string sanMove;
    while (std::getline(ss, sanMove, ' ')) {
      if (sanMove.empty())
        continue;
      if (!push_san(sanMove, notation))
        break;
    }
  }

  std::string pocket(bool color) {
    sync_tables();
    const Color c = Color(!color);
    std::string pocket;
    for (PieceType pt = KING; pt >= PAWN; --pt) {
      for (int i = 0; i < pos.count_in_hand(c, pt); ++i) {
        // only create BLACK pieces in order to convert to lower case
        pocket += pos.piece_to_char()[make_piece(BLACK, pt)];
      }
    }
    return pocket;
  }

  std::string to_string() {
    sync_tables();
    std::string stringBoard;
    for (Rank r = pos.max_rank(); r >= RANK_1; --r) {
      for (File f = FILE_A; f <= pos.max_file(); ++f) {
        if (f != FILE_A)
          stringBoard += " ";
        const Piece p = pos.piece_on(make_square(f, r));
        switch(p) {
        case NO_PIECE:
          stringBoard += '.';
          break;
        default:
          stringBoard += pos.piece_to_char()[p];
        }
      }
      if (r != RANK_1)
        stringBoard += "\n";
    }
    return stringBoard;
  }

  std::string to_verbose_string() {
    sync_tables();
    std::stringstream ss;
    operator<<(ss, pos);
    return ss.str();
  }

  std::string variant() {
    std::lock_guard<std::mutex> lock(variant_state_mutex);
    // Iterate through the variants map
    for (auto it = variants.begin(); it != variants.end(); ++it)
      if (it->second == v)
        return it->first;
    return "unknown";
  }

  bool potions_enabled() const {
    return v->potions;
  }

private:
  // Rebuild global piece/attack tables for this board's variant. Boards do
  // not own those tables, so creating a board of another variant (or loading
  // new variant configs) would otherwise leave stale tables behind for this
  // board. Cheap when already current (UCI::init_variant caches the variant).
  // Single-threaded wasm build: no locking needed here; the ffishdll twin
  // instead holds its process-wide recursive mutex for the whole body of
  // every public Board method (refresh plus consumption must be atomic).
  void sync_tables() const { UCI::init_variant(v); }

  void resetStates() {
    this->states = StateListPtr(new std::deque<StateInfo>(1));
  }

  void do_move(Move move) {
    states->emplace_back();
    this->pos.do_move(move, states->back());
    this->moveStack.emplace_back(move);
  }

  void init(std::string uciVariant, std::string fen, bool is960) {
    ensure_stockfish_initialized();
    std::string error;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      v = get_variant(uciVariant);
      if (!v)
        error = "No such variant '" + uciVariant + "'";
      else {
        UCI::init_variant(v);
        if (fen.empty())
          fen = v->startFen;
        const FEN::FenValidation validation = FEN::validate_fen(fen, v, is960);
        if (validation != FEN::FEN_OK)
          error = "Invalid FEN (validation error " + std::to_string(validation) + ").";
        else {
          this->resetStates();
          this->pos.set(this->v, fen, is960, &this->states->back(), Threads.empty() ? nullptr : Threads.main());
        }
      }
    }
    if (!error.empty())
      throw_js_error(error);
    this->is960 = is960;
  }
};

namespace ffish {
  // returns the version of the Fairy-Stockfish binary
  std::string info() {
    return engine_info();
  }

  template <typename T>
  void set_option(std::string name, T value) {
    ensure_stockfish_initialized();
    bool found;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      found = Options.count(name);
      if (found) {
        Options[name] = value;
      }
    }
    if (!found)
      throw_js_error("No such option '" + name + "'");
  }

  std::string available_variants() {
    ensure_stockfish_initialized();
    std::lock_guard<std::mutex> lock(variant_state_mutex);
    std::string availableVariants;
    for (std::string variant : variants.get_keys()) {
      availableVariants += variant;
      availableVariants += DELIM;
    }
    save_pop_back(availableVariants);
    return availableVariants;
  }

  std::string variant_info(std::string uciVariant) {
    ensure_stockfish_initialized();
    std::lock_guard<std::mutex> lock(variant_state_mutex);
    return variant_info_json(uciVariant);
  }

  int load_variant_config(std::string variantInitContent) {
    std::stringstream ss(variantInitContent);
    ensure_stockfish_initialized();
    std::lock_guard<std::mutex> lock(variant_state_mutex);
    const size_t before = variants.size();
    variants.parse_istream<false>(ss);
    Options["UCI_Variant"].set_combo(variants.get_keys());
    // Existing variant names are skipped, never replaced.
    return int(variants.size() - before);
  }

  bool captures_to_hand(std::string uciVariant) {
    ensure_stockfish_initialized();
    const Variant* v;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      v = get_variant(uciVariant);
    }
    if (!v)
      throw_js_error("No such variant '" + uciVariant + "'");
    return v->captureType != MOVE_OUT;
  }

  std::string starting_fen(std::string uciVariant) {
    ensure_stockfish_initialized();
    const Variant* v;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      v = get_variant(uciVariant);
    }
    if (!v)
      throw_js_error("No such variant '" + uciVariant + "'");
    return v->startFen;
  }

  int validate_fen(std::string fen, std::string uciVariant, bool chess960) {
    ensure_stockfish_initialized();
    int result = FEN::FEN_INVALID_VARIANT;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      if (const Variant* v = get_variant(uciVariant))
        result = FEN::validate_fen(fen, v, chess960);
    }
    if (result == FEN::FEN_INVALID_VARIANT)
      throw_js_error("No such variant '" + uciVariant + "'");
    return result;
  }

  int validate_position(std::string fen, std::string uciVariant, std::string uciMoves, bool chess960) {
    ensure_stockfish_initialized();
    int result = FEN::FEN_INVALID_VARIANT;
    {
      std::lock_guard<std::mutex> lock(variant_state_mutex);
      if (const Variant* v = get_variant(uciVariant)) {
        std::stringstream ss(uciMoves);
        std::string token;
        std::vector<std::string> moves;
        while (std::getline(ss, token, ' ')) {
          if (!token.empty())
            moves.push_back(token);
        }
        result = FEN::validate_position(fen, v, moves, chess960);
      }
    }
    if (result == FEN::FEN_INVALID_VARIANT)
      throw_js_error("No such variant '" + uciVariant + "'");
    return result;
  }

  int validate_fen(std::string fen, std::string uciVariant) {
    return validate_fen(fen, uciVariant, false);
  }

  int validate_fen(std::string fen) {
    return validate_fen(fen, "chess");
  }
}

class Game {
private:
  std::unordered_map<std::string, std::string> header;
  std::unique_ptr<Board> board;
  std::string variant = "chess";
  std::string fen = ""; // start pos
  bool is960 = false;
  bool parsedGame = false;
public:
  std::string header_keys() {
    std::string keys;
    for (auto it = header.begin(); it != header.end(); ++it) {
      keys += it->first;
      keys += DELIM;
    }
    save_pop_back(keys);
    return keys;
  }

  std::string headers(std::string item) {
    auto it = header.find(item);
    if (it == header.end())
      return "";
    return it->second;
  }

  std::string mainline_moves() {
    if (!parsedGame)
    return "";
    return board->move_stack();
  }

  friend Game read_game_pgn(std::string);
};


bool skip_comment(const std::string& pgn, size_t& curIdx, size_t& lineEnd) {
  curIdx = pgn.find('}', curIdx);
  if (curIdx == std::string::npos)
    return false;
  if (curIdx > lineEnd)
  {
    lineEnd = pgn.find('\n', curIdx);
    if (lineEnd == std::string::npos)
      lineEnd = pgn.size();
  }
  return true;
}

Game read_game_pgn(std::string pgn) {
  Game game;
  size_t lineStart = 0;
  bool headersParsed = false;

  while(true) {
    if (lineStart >= pgn.size())
      return game;

    size_t lineEnd = pgn.find('\n', lineStart);

    if (lineEnd == std::string::npos)
      lineEnd = pgn.size();

    size_t currentLineStart = lineStart;
    while (currentLineStart < lineEnd && std::isspace(static_cast<unsigned char>(pgn[currentLineStart])))
      ++currentLineStart;

    // Blank lines may separate headers, including in CRLF files. Do not
    // commit the header set until the first non-header, non-empty line.
    if (currentLineStart == lineEnd)
    {
      lineStart = lineEnd + 1;
      continue;
    }

    if (currentLineStart < lineEnd && !headersParsed && pgn[currentLineStart] == '[') {
      // parse header
      // look for item
      size_t firstQuote = pgn.find('"', currentLineStart);
      if (firstQuote != std::string::npos && firstQuote < lineEnd) {
        size_t headerKeyStart = currentLineStart + 1;
        size_t headerKeyEnd = pgn.find(' ', headerKeyStart);
        if (headerKeyEnd == std::string::npos || headerKeyEnd > firstQuote)
          headerKeyEnd = firstQuote;

        std::string key = pgn.substr(headerKeyStart, headerKeyEnd - headerKeyStart);
        size_t headerItemStart = firstQuote + 1;
        size_t headerItemEnd = pgn.find('"', headerItemStart);
        if (headerItemEnd != std::string::npos && headerItemEnd < lineEnd) {
          game.header[key] = pgn.substr(headerItemStart, headerItemEnd - headerItemStart);
        }
      }
    }
    else {
      if (!headersParsed) {
        headersParsed = true;
        auto it = game.header.find("Variant");
        if (it != game.header.end()) {
          game.is960 = it->second.size() >= 3 && it->second.find("960", it->second.size() - 3) != std::string::npos;
          if (game.is960) {
            game.variant = it->second.substr(0, it->second.size() - 3);
          } else {
            game.variant = it->second;
          }
          std::transform(game.variant.begin(), game.variant.end(), game.variant.begin(),
          [](unsigned char c){ return std::tolower(c); });
        }

        it = game.header.find("FEN");
        if (it != game.header.end())
          game.fen = it->second;

        game.board = std::make_unique<Board>(game.variant, game.fen, game.is960);
        game.parsedGame = true;
      }

      // game line
      size_t curIdx = lineStart;
      while (curIdx < lineEnd) {
        while (curIdx < lineEnd && std::isspace(static_cast<unsigned char>(pgn[curIdx])))
          ++curIdx;

        if (curIdx >= lineEnd || curIdx >= pgn.size())
          break;

        if (pgn[curIdx] == '*')
          return game;

        // Standard result tokens terminate movetext just like '*'. Without
        // this, a trailing "1-0" fell into the move-number skip below, and a
        // later '.' on the same line (e.g. inside a comment) mis-skipped
        // into a bogus move that failed parsing and discarded the game.
        {
          auto at_result_token = [&](const char* token, size_t len) {
              if (pgn.compare(curIdx, len, token) != 0)
                  return false;
              size_t end = curIdx + len;
              return end >= pgn.size() || end >= lineEnd
                  || std::isspace(static_cast<unsigned char>(pgn[end]))
                  || pgn[end] == '*' || pgn[end] == '{' || pgn[end] == '('
                  || pgn[end] == ')' || pgn[end] == ';' || pgn[end] == '.';
          };
          if (at_result_token("1-0", 3) || at_result_token("0-1", 3)
              || at_result_token("1/2-1/2", 7))
              return game;
        }

        if (pgn[curIdx] == ';')
          break;

        if (pgn[curIdx] == ')' || pgn[curIdx] == '}') {
          ++curIdx;
          continue;
        }

        if (pgn[curIdx] == '{') {
          if (!skip_comment(pgn, curIdx, lineEnd))
            return game;
          ++curIdx;
          continue;
        }

        // Movetext RAV (Recursive Annotation Variation)
        bool hadRAV = false;
        size_t openedRAV = 0;
        if (pgn[curIdx] == '(') {
          hadRAV = true;
          openedRAV = 1;
          ++curIdx;
        }
        while (openedRAV != 0) {
          if (curIdx >= pgn.size())
            return game;

          switch (pgn[curIdx]) {
            case '(':
              ++openedRAV;
              break;
            case ')':
              --openedRAV;
              break;
            case ';':
              curIdx = lineEnd;
              break;
            case '{':
              if (!skip_comment(pgn, curIdx, lineEnd))
                return game;
              break;
            default: ;  // pass
          }
          ++curIdx;
          if (curIdx >= lineEnd)
          {
            lineEnd = pgn.find('\n', curIdx);
            if (lineEnd == std::string::npos)
              lineEnd = pgn.size();
          }
        }

        if (curIdx >= lineEnd || curIdx >= pgn.size())
          break;

        // Re-dispatch after a variation so a result token touching the
        // closing parenthesis (or any other delimiter) is handled first.
        if (hadRAV)
          continue;

        if (pgn[curIdx] == '$') {
          // A numeric annotation glyph can touch the move or a comment.
          ++curIdx;
          while (curIdx < lineEnd && std::isdigit(static_cast<unsigned char>(pgn[curIdx])))
            ++curIdx;
          continue;
        }

        if (pgn[curIdx] >= '0' && pgn[curIdx] <= '9') {
          // we are at a move number -> look for next point
          size_t dotPos = pgn.find('.', curIdx);
          if (dotPos == std::string::npos || dotPos >= lineEnd)
            break;
          curIdx = dotPos + 1;
          // increment if we're at a space
          while (curIdx < lineEnd && std::isspace(static_cast<unsigned char>(pgn[curIdx])))
            ++curIdx;
          // increment if we're at a point
          while (curIdx < lineEnd && pgn[curIdx] == '.')
            ++curIdx;
          if (curIdx >= lineEnd)
            break;
        }
        // extract sanMove
        size_t sanMoveEnd = std::min(pgn.find_first_of(" \t\r\n{};()$*", curIdx), lineEnd);
        if (sanMoveEnd > curIdx) {
          std::string sanMove = pgn.substr(curIdx, sanMoveEnd-curIdx);
          // clean possible ? and ! from string
          size_t annotationChar1 = sanMove.find('?');
          size_t annotationChar2 = sanMove.find('!');
          if (annotationChar1 != std::string::npos || annotationChar2 != std::string::npos)
            sanMove = sanMove.substr(0, std::min(annotationChar1, annotationChar2));
          if (logReadGamePgnMoves.load())
            std::cerr << sanMove << " ";
          if (!game.board->push_san(sanMove))
          {
            game.parsedGame = false;
            return game;
          }
        }
        curIdx = sanMoveEnd;
      }
    }
    lineStart = lineEnd+1;

    if (lineStart >= pgn.size())
      return game;
  }
  return game;
}


// binding code
EMSCRIPTEN_BINDINGS(ffish_js) {
  class_<Board>("Board")
    .constructor<>()
    .constructor<std::string>()
    .constructor<std::string, std::string>()
    .constructor<std::string, std::string, bool>()
    .function("legalMoves", &Board::legal_moves)
    .function("legalMovesSan", &Board::legal_moves_san)
    .function("numberLegalMoves", &Board::number_legal_moves)
    .function("push", &Board::push)
    .function("pushSan", select_overload<bool(std::string)>(&Board::push_san))
    .function("pushSan", select_overload<bool(std::string, Notation)>(&Board::push_san))
    .function("pop", &Board::pop)
    .function("reset", &Board::reset)
    .function("is960", &Board::is_960)
    .function("fen", select_overload<std::string()const>(&Board::fen))
    .function("fen", select_overload<std::string(bool)const>(&Board::fen))
    .function("fen", select_overload<std::string(bool, int)const>(&Board::fen))
    .function("setFen", &Board::set_fen)
    .function("sanMove", select_overload<std::string(std::string)>(&Board::san_move))
    .function("sanMove", select_overload<std::string(std::string, Notation)>(&Board::san_move))
    .function("variationSan", select_overload<std::string(std::string)>(&Board::variation_san))
    .function("variationSan", select_overload<std::string(std::string, Notation)>(&Board::variation_san))
    .function("variationSan", select_overload<std::string(std::string, Notation, bool)>(&Board::variation_san))
    .function("turn", &Board::turn)
    .function("fullmoveNumber", &Board::fullmove_number)
    .function("halfmoveClock", &Board::halfmove_clock)
    .function("gamePly", &Board::game_ply)
    .function("hasInsufficientMaterial", &Board::has_insufficient_material)
    .function("isInsufficientMaterial", &Board::is_insufficient_material)
    .function("isGameOver", select_overload<bool() const>(&Board::is_game_over))
    .function("isGameOver", select_overload<bool(bool) const>(&Board::is_game_over))
    .function("result", select_overload<std::string() const>(&Board::result))
    .function("result", select_overload<std::string(bool) const>(&Board::result))
    .function("checkedPieces", &Board::checked_pieces)
    .function("evasionCheckedPieces", &Board::evasion_checked_pieces)
    .function("isCheck", &Board::is_check)
    .function("isRealCheck", &Board::is_real_check)
    .function("isBikjang", &Board::is_bikjang)
    .function("isCapture", &Board::is_capture)
    .function("moveStack", &Board::move_stack)
    .function("pushMoves", &Board::push_moves)
    .function("pushSanMoves", select_overload<void(std::string)>(&Board::push_san_moves))
    .function("pushSanMoves", select_overload<void(std::string, Notation)>(&Board::push_san_moves))
    .function("pocket", &Board::pocket)
    .function("toString", &Board::to_string)
    .function("toVerboseString", &Board::to_verbose_string)
    .function("variant", &Board::variant)
    .function("potionsEnabled", &Board::potions_enabled);
  class_<Game>("Game")
    .function("headerKeys", &Game::header_keys)
    .function("headers", &Game::headers)
    .function("mainlineMoves", &Game::mainline_moves);
  // usage: e.g. ffish.Notation.DEFAULT
  enum_<Notation>("Notation")
    .value("DEFAULT", NOTATION_DEFAULT)
    .value("SAN", NOTATION_SAN)
    .value("LAN", NOTATION_LAN)
    .value("SHOGI_HOSKING", NOTATION_SHOGI_HOSKING)
    .value("SHOGI_HODGES", NOTATION_SHOGI_HODGES)
    .value("SHOGI_HODGES_NUMBER", NOTATION_SHOGI_HODGES_NUMBER)
    .value("JANGGI", NOTATION_JANGGI)
    .value("XIANGQI_WXF", NOTATION_XIANGQI_WXF)
    .value("THAI_SAN", NOTATION_THAI_SAN)
    .value("THAI_LAN", NOTATION_THAI_LAN);
  // usage: e.g. ffish.Termination.CHECKMATE
  enum_<Termination>("Termination")
    .value("ONGOING", ONGOING)
    .value("CHECKMATE", CHECKMATE)
    .value("STALEMATE", STALEMATE)
    .value("INSUFFICIENT_MATERIAL", INSUFFICIENT_MATERIAL)
    .value("N_MOVE_RULE", N_MOVE_RULE)
    .value("N_FOLD_REPETITION", N_FOLD_REPETITION)
    .value("VARIANT_END", VARIANT_END);
  function("info", &ffish::info);
  function("setOption", &ffish::set_option<std::string>);
  function("setOptionInt", &ffish::set_option<int>);
  function("setOptionBool", &ffish::set_option<bool>);
  function("setReadGamePGNLoggingEnabled", optional_override([](bool enabled) {
    logReadGamePgnMoves.store(enabled);
  }));
  function("readGamePGN", optional_override([](std::string pgn) {
    return new Game(read_game_pgn(std::move(pgn)));
  }), allow_raw_pointers());
  function("variants", &ffish::available_variants);
  function("loadVariantConfig", &ffish::load_variant_config);
  function("variantInfo", &ffish::variant_info);
  function("capturesToHand", &ffish::captures_to_hand);
  function("startingFen", &ffish::starting_fen);
  function("validateFen", select_overload<int(std::string)>(&ffish::validate_fen));
  function("validateFen", select_overload<int(std::string, std::string)>(&ffish::validate_fen));
  function("validateFen", select_overload<int(std::string, std::string, bool)>(&ffish::validate_fen));
  function("validatePosition", select_overload<int(std::string, std::string, std::string, bool)>(&ffish::validate_position));
}
