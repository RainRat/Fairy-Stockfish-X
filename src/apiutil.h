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

#ifndef APIUTIL_H_INCLUDED
#define APIUTIL_H_INCLUDED

#include <array>
#include <vector>
#include <string>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <limits>
#include <iostream>

#include "types.h"
#include "position.h"
#include "thread.h"
#include "uci.h"
#include "variant.h"

namespace Stockfish {

// Return the current FSX schema-2 JSON description of the resolved variant
// configuration. An empty string denotes an unknown variant.
std::string variant_info_json(const std::string& name);

enum Notation {
    NOTATION_DEFAULT,
    // https://en.wikipedia.org/wiki/Algebraic_notation_(chess)
    NOTATION_SAN,
    NOTATION_LAN,
    // https://en.wikipedia.org/wiki/Shogi_notation#Western_notation
    NOTATION_SHOGI_HOSKING, // Examples: P76, S’34
    NOTATION_SHOGI_HODGES, // Examples: P-7f, S*3d
    NOTATION_SHOGI_HODGES_NUMBER, // Examples: P-76, S*34
    // http://www.janggi.pl/janggi-notation/
    NOTATION_JANGGI,
    // https://en.wikipedia.org/wiki/Xiangqi#Notation
    NOTATION_XIANGQI_WXF,
    // https://web.archive.org/web/20180817205956/http://bgsthai.com/2018/05/07/lawofthaichessc/
    NOTATION_THAI_SAN,
    NOTATION_THAI_LAN,
};

inline Notation default_notation(const Variant* v) {
    if (v->variantTemplate == "shogi")
        return NOTATION_SHOGI_HODGES_NUMBER;
    return NOTATION_SAN;
}

enum Termination {
    ONGOING,
    CHECKMATE,
    STALEMATE,
    INSUFFICIENT_MATERIAL,
    N_MOVE_RULE,
    N_FOLD_REPETITION,
    VARIANT_END,
};

const std::array<std::string, 12> THAI_FILES = {"ก", "ข", "ค", "ง", "จ", "ฉ", "ช", "ญ", "ต", "ถ", "ธ", "น"};
const std::array<std::string, 12> THAI_RANKS = {"๑", "๒", "๓", "๔", "๕", "๖", "๗", "๘", "๙", "๑๐", "๑๑", "๑๒"};

namespace SAN {

inline bool use_extended_janggi_coordinates(const Position& pos) {
    return pos.files() > 10 || pos.ranks() > 10;
}

enum Disambiguation {
    NO_DISAMBIGUATION,
    FILE_DISAMBIGUATION,
    RANK_DISAMBIGUATION,
    SQUARE_DISAMBIGUATION,
};

inline bool is_shogi(Notation n) {
    return n == NOTATION_SHOGI_HOSKING || n == NOTATION_SHOGI_HODGES || n == NOTATION_SHOGI_HODGES_NUMBER;
}

inline bool is_thai(Notation n) {
    return n == NOTATION_THAI_SAN || n == NOTATION_THAI_LAN;
}

// is there more than one file with a pair of pieces?
inline bool multi_tandem(Bitboard b) {
    int tandems = 0;
    for (File f = FILE_A; f <= FILE_MAX; ++f)
        if (more_than_one(b & file_bb(f)))
            tandems++;
    return tandems >= 2;
}

inline std::string piece_to_thai_char(Piece pc, bool promoted) {
    switch(type_of(pc)) {
        case KING:
            return "ข";
        case KHON:
            return "ค";
        case FERS:
            return promoted ? "ง" : "ม็";
        case KNIGHT:
            return "ม";
        case ROOK:
            return "ร";
        case PAWN:
            return "บ";
        case AIWOK:
            return "ว";
        default:
            return "X";
    }
}

inline std::string display_symbol(std::string symbol) {
    if (!symbol.empty())
        symbol[0] = char(std::toupper(static_cast<unsigned char>(symbol[0])));
    return symbol;
}

inline std::string piece(const Position& pos, Move m, Notation n) {
    Color us = pos.side_to_move();
    Square from = from_sq(m);
    Piece pc = pos.moved_piece(m);
    PieceType pt = type_of(pc);
    // Quiet pawn moves
    if ((n == NOTATION_SAN || n == NOTATION_LAN || n == NOTATION_THAI_SAN) && type_of(pc) == PAWN && !is_drop_move(m))
        return "";
    // Tandem pawns
    else if (n == NOTATION_XIANGQI_WXF && popcount(pos.pieces(us, pt) & file_bb(from)) >= 3 - multi_tandem(pos.pieces(us, pt)))
        return std::to_string(popcount(forward_file_bb(us, from) & pos.pieces(us, pt)) + 1);
    // Moves of promoted pieces
    else if (is_shogi(n) && !is_drop_move(m) && pos.unpromoted_piece_on(from))
        return "+" + display_symbol(pos.piece_symbol(pos.unpromoted_piece_on(from)));
    // Promoted drops
    else if (is_shogi(n) && is_drop_move(m) && dropped_piece_type(m) != in_hand_piece_type(m))
        return "+" + display_symbol(pos.piece_symbol(make_piece(us, in_hand_piece_type(m))));
    else if (is_thai(n))
        return piece_to_thai_char(pc, pos.is_promoted(from));
    else if (!pos.piece_symbol_synonym(pc).empty())
        return display_symbol(pos.piece_symbol_synonym(pc));
    else
        return display_symbol(pos.piece_symbol(pc));
}

inline std::string file(const Position& pos, Square s, Notation n) {
    switch (n)
    {
    case NOTATION_SHOGI_HOSKING:
    case NOTATION_SHOGI_HODGES:
    case NOTATION_SHOGI_HODGES_NUMBER:
        return std::to_string(pos.max_file() - file_of(s) + 1);
    case NOTATION_JANGGI:
        return use_extended_janggi_coordinates(pos)
            ? std::string(1, char('a' + file_of(s)))
            : std::to_string(file_of(s) + 1);
    case NOTATION_XIANGQI_WXF:
        return std::to_string((pos.side_to_move() == WHITE ? pos.max_file() - file_of(s) : file_of(s)) + 1);
    case NOTATION_THAI_SAN:
    case NOTATION_THAI_LAN:
        return int(file_of(s)) < int(THAI_FILES.size()) ? THAI_FILES[file_of(s)]
                                               : std::string(1, char('a' + file_of(s)));
    default:
        return std::string(1, char('a' + file_of(s)));
    }
}

inline std::string rank(const Position& pos, Square s, Notation n) {
    switch (n)
    {
    case NOTATION_SHOGI_HOSKING:
    case NOTATION_SHOGI_HODGES_NUMBER:
        return std::to_string(pos.max_rank() - rank_of(s) + 1);
    case NOTATION_SHOGI_HODGES:
        return std::string(1, char('a' + pos.max_rank() - rank_of(s)));
    case NOTATION_JANGGI:
    {
        if (use_extended_janggi_coordinates(pos))
            return std::to_string(rank_of(s) + 1);

        int boardHeight = pos.ranks();
        int rawRank = pos.max_rank() - rank_of(s) + 1;
        // Janggi notation uses 0 for the back rank on 10-rank boards.
        int displayRank = rawRank % boardHeight;
        return std::to_string(displayRank);
    }
    case NOTATION_XIANGQI_WXF:
    {
        if (pos.empty(s))
            // Handle piece drops
            return std::to_string(relative_rank(pos.side_to_move(), s, pos.max_rank()) + 1);
        else if (pos.pieces(pos.side_to_move(), type_of(pos.piece_on(s))) & forward_file_bb(pos.side_to_move(), s))
            return "-";
        else
            return "+";
    }
    case NOTATION_THAI_SAN:
    case NOTATION_THAI_LAN:
        return int(rank_of(s)) < int(THAI_RANKS.size()) ? THAI_RANKS[rank_of(s)]
                                               : std::to_string(rank_of(s) + 1);
    default:
        return std::to_string(rank_of(s) + 1);
    }
}

inline std::string square(const Position& pos, Square s, Notation n) {
    switch (n)
    {
    case NOTATION_JANGGI:
        return use_extended_janggi_coordinates(pos)
            ? file(pos, s, n) + rank(pos, s, n)
            : rank(pos, s, n) + file(pos, s, n);
    default:
        return file(pos, s, n) + rank(pos, s, n);
    }
}

inline Disambiguation disambiguation_level(const Position& pos, Move m, Notation n) {
    // Drops never need disambiguation
    if (is_drop_move(m))
        return NO_DISAMBIGUATION;

    // NOTATION_LAN and Janggi always use disambiguation
    if (n == NOTATION_LAN || n == NOTATION_THAI_LAN || n == NOTATION_JANGGI)
        return SQUARE_DISAMBIGUATION;

    Color us = pos.side_to_move();
    Square from = from_sq(m);
    Square to = to_sq(m);
    Piece pc = pos.moved_piece(m);
    PieceType pt = type_of(pc);

    // Xiangqi uses either file disambiguation or +/- if two pieces on file
    if (n == NOTATION_XIANGQI_WXF)
    {
        // Disambiguate by rank (+/-) if target square of other piece is valid
        if (popcount(pos.pieces(us, pt) & file_bb(from)) == 2 && !multi_tandem(pos.pieces(us, pt)))
        {
            Square otherFrom = lsb((pos.pieces(us, pt) & file_bb(from)) ^ from);
            Square otherTo = otherFrom + Direction(to) - Direction(from);
            if (is_ok(otherTo) && (pos.board_bb(us, pt) & otherTo))
                return RANK_DISAMBIGUATION;
        }
        return FILE_DISAMBIGUATION;
    }

    // Pawn captures always use disambiguation
    if ((n == NOTATION_SAN || n == NOTATION_THAI_SAN) && pt == PAWN)
    {
        if (pos.capture(m))
            return FILE_DISAMBIGUATION;
        if (is_promotion_move(m) && from != to && pos.sittuyin_promotion())
            return SQUARE_DISAMBIGUATION;
    }

    // A disambiguation occurs if we have more than one piece of type 'pt'
    // that can reach 'to' with a legal move.
    Bitboard b = pos.pieces(us, pt) ^ from;
    Bitboard others = 0;

    while (b)
    {
        Square s = pop_lsb(b);
        // Construct a potential move with identical special move flags
        // and only a different "from" square.
        Move testMove = Move(m ^ make_move(from, to) ^ make_move(s, to));
        if (      pos.pseudo_legal(testMove)
               && pos.legal(testMove)
               && !(is_shogi(n) && pos.unpromoted_piece_on(s) != pos.unpromoted_piece_on(from)))
            others |= s;
    }

    if (!others)
        return NO_DISAMBIGUATION;
    else if (is_shogi(n))
        return SQUARE_DISAMBIGUATION;
    else if (!(others & file_bb(from)))
        return FILE_DISAMBIGUATION;
    else if (!(others & rank_bb(from)))
        return RANK_DISAMBIGUATION;
    else
        return SQUARE_DISAMBIGUATION;
}

inline std::string disambiguation(const Position& pos, Square s, Notation n, Disambiguation d) {
    switch (d)
    {
    case FILE_DISAMBIGUATION:
        return file(pos, s, n);
    case RANK_DISAMBIGUATION:
        return rank(pos, s, n);
    case SQUARE_DISAMBIGUATION:
        return square(pos, s, n);
    default:
        assert(d == NO_DISAMBIGUATION);
        return "";
    }
}

inline const std::string move_to_san(Position& pos, Move m, Notation n) {
    std::string san = "";
    Color us = pos.side_to_move();
    Square from = from_sq(m);
    Square to = to_sq(m);

    if (is_two_leg(m))
    {
        san = square(pos, from, n) + square(pos, via_sq(m), n) + square(pos, to, n);
        if (is_any_promotion(m))
        {
            Piece mover = pos.moved_piece(m);
            PieceType promotedTo = mover != NO_PIECE ? pos.promoted_piece_type(type_of(mover)) : NO_PIECE_TYPE;
            if (promotedTo != NO_PIECE_TYPE && !is_shogi(n))
                san += std::string("=") + display_symbol(pos.piece_symbol(make_piece(us, promotedTo)));
            else
                san += "+";
        }
    }
    else if (type_of(m) == CASTLING)
    {
        san = to > from ? "O-O" : "O-O-O";

        if (is_gating(m))
        {
            san += std::string("/") + display_symbol(pos.piece_symbol(make_piece(us, gating_type(m))));
            san += square(pos, pos.gate_square(m), n);
        }
    }
    else
    {
        // Piece
        san += piece(pos, m, n);

        if (n == NOTATION_THAI_LAN)
            san += " ";

        // Origin square, disambiguation
        Disambiguation d = disambiguation_level(pos, m, n);
        san += disambiguation(pos, from, n, d);

        // Separator/Operator
        if (is_drop_move(m))
            san += n == NOTATION_SHOGI_HOSKING ? '\'' : is_shogi(n) ? '*' : '@';
        else if (n == NOTATION_XIANGQI_WXF)
        {
            if (rank_of(from) == rank_of(to))
                san += '=';
            else if (relative_rank(us, to, pos.max_rank()) > relative_rank(us, from, pos.max_rank()))
                san += '+';
            else
                san += '-';
        }
        else if (pos.capture(m))
            san += 'x';
        else if (n == NOTATION_LAN || n == NOTATION_THAI_LAN || (is_shogi(n) && (n != NOTATION_SHOGI_HOSKING || d == SQUARE_DISAMBIGUATION)) || n == NOTATION_JANGGI || (n == NOTATION_THAI_SAN && type_of(pos.moved_piece(m)) != PAWN))
            san += '-';

        // Destination square
        if (n == NOTATION_XIANGQI_WXF && type_of(m) != DROP)
            san += file_of(to) == file_of(from) ? std::to_string(std::abs(rank_of(to) - rank_of(from))) : file(pos, to, n);
        else
            san += square(pos, to, n);

        // Suffix
        if (is_promotion_move(m))
            san += std::string("=") + display_symbol(pos.piece_symbol(make_piece(us, promotion_type(m))));
        else if (type_of(m) == PIECE_PROMOTION)
            san += is_shogi(n) ? std::string("+") : std::string("=") + display_symbol(pos.piece_symbol(make_piece(us, pos.promoted_piece_type(type_of(pos.moved_piece(m))))));
        else if (type_of(m) == PIECE_DEMOTION)
            san += is_shogi(n) ? std::string("-") : std::string("=") + display_symbol(pos.piece_symbol(pos.unpromoted_piece_on(from)));
        else if (type_of(m) == NORMAL && is_shogi(n) && pos.pseudo_legal(make<PIECE_PROMOTION>(from, to)))
            san += std::string("=");
        if (pos.paired_drop(m))
            san += "," + square(pos, pos.secondary_drop_square(m), n);
        else if (is_insert_move(m))
            san += "," + square(pos, from, n);
        if (is_gating(m))
            san += std::string("/") + display_symbol(pos.piece_symbol(make_piece(us, gating_type(m))));
    }

    // Wall square
    if (pos.walling(us) && is_gating(m))
        san += "," + square(pos, pos.gate_square(m), n);

    // Check and checkmate
    // gives_check() does not detect pseudo-royal checks, so in those variants
    // test the post-move broad check state instead (upstream #1056).
    const bool givesCheck = pos.gives_check(m);
    const bool crushCollapse = pos.crush_due_next();
    // Under allowChecks the post-move checkers() mask is empty, so the probe
    // cannot add a suffix. Skip it for pseudo-royal variants in those games
    // (chu/dai-style) where gives_check() is also blind.
    if ((givesCheck || crushCollapse || (!pos.allow_checks() && pos.pseudo_royal_types()))
        && !is_shogi(n) && n != NOTATION_XIANGQI_WXF)
    {
        StateInfo st;
        pos.do_move(m, st);
        bool checkAfter = givesCheck || pos.checkers();
        if (crushCollapse)
        {
            Value collapseResult = VALUE_NONE;
            checkAfter = false;
            if (!pos.is_immediate_game_end(collapseResult))
            {
                checkAfter = bool(pos.checkers());
                // allowChecks variants keep checkers() empty, so check direct attacks
                // on a surviving opponent king after the collapse.
                Square royalSq = pos.royal_square(pos.side_to_move());
                if (!checkAfter && royalSq != SQ_NONE && pos.piece_on(royalSq) != NO_PIECE)
                    checkAfter = bool(pos.attackers_to_king(royalSq, ~pos.side_to_move()));
            }
        }
        if (checkAfter)
            san += MoveList<LEGAL>(pos).size() ? "+" : "#";
        pos.undo_move(m);
    }

    return san;
}

} // namespace SAN

inline bool has_insufficient_material(Color c, const Position& pos) {

    auto is_dark_square = [](Square s) {
        return ((int(file_of(s)) + int(rank_of(s))) & 1) != 0;
    };
    auto has_both_square_colors = [&](Bitboard bb) {
        bool hasDark = false;
        bool hasLight = false;
        while (bb)
        {
            Square s = pop_lsb(bb);
            if (is_dark_square(s))
                hasDark = true;
            else
                hasLight = true;
            if (hasDark && hasLight)
                return true;
        }
        return false;
    };

    // Other win rules
    if (   pos.captures_to_hand()
        || pos.free_drops()
        || pos.enclosing_drop()
        || pos.count_in_hand(c, ALL_PIECES)
        || (pos.extinction_value() != VALUE_NONE && (pos.extinction_piece_types(c) & ~pos.pseudo_royal_types()))
        || (pos.variant()->nFoldRule && pos.variant()->nFoldValue != VALUE_DRAW)
        || (pos.flag_region(c) && pos.pieces(c, pos.flag_piece_types(c)))
        || pos.points_goal() > 0
        || pos.check_counting()
        || pos.material_counting() != NO_MATERIAL_COUNTING
        || pos.variant()->extinctionPseudoRoyal
        || pos.connect_n() != 0
        || pos.connect_nxn() != 0
        || pos.collinear_n() != 0
        || pos.connect_group() != 0
        || !pos.connect_piece_goal_types(c).empty()
        || pos.variant()->castlingWins
        || pos.variant()->connectRegion1[c]
        || pos.variant()->connectRegion2[c]
        || pos.variant()->connectRegion3[c]
        || pos.has_two_leg_moves())
        return false;

    // Precalculate if any promotion pawn types have pieces
    bool hasPromotingPawn = false;
    for (PieceSet pawnTypes = pos.promotion_pawn_types(c); pawnTypes; )
    {
        PieceType pawnType = pop_lsb(pawnTypes);
        if (pos.count(c, pawnType) > 0)
        {
            hasPromotingPawn = true;
            break;
        }
    }

    // Determine checkmating potential of present pieces
    constexpr PieceSet MAJOR_PIECES = piece_set(ROOK) | QUEEN | ARCHBISHOP | CHANCELLOR
                                     | SILVER | GOLD | COMMONER | CENTAUR | AMAZON | BERS;
    constexpr PieceSet COLORBOUND_PIECES = piece_set(BISHOP) | FERS | FERS_ALFIL | ALFIL | ELEPHANT;
    auto custom_attack_profile = [&](PieceType pt) {
        bool hasAttack = false;
        bool changesSquareColor = false;
        Bitboard fromSquares = pos.board_bb(c, pt) & pos.board_bb();
        while (fromSquares)
        {
            Square from = pop_lsb(fromSquares);
            Bitboard attacks = PseudoAttacks[c][pt][from] & pos.board_bb();
            if (!attacks)
                continue;
            hasAttack = true;
            const bool fromDark = is_dark_square(from);
            Bitboard atk = attacks;
            while (atk)
            {
                const Square to = pop_lsb(atk);
                if (fromDark != is_dark_square(to))
                {
                    changesSquareColor = true;
                    break;
                }
            }
            if (changesSquareColor)
                break;
        }
        return std::make_pair(hasAttack, changesSquareColor);
    };

    Bitboard restricted = pos.pieces(KING);
    Bitboard colorbound = 0;
    for (PieceSet ps = pos.piece_types(); ps;)
    {
        PieceType pt = pop_lsb(ps);

        // Constrained pieces
        if (pt == KING || !(pos.board_bb(c, pt) & pos.board_bb(~c, KING)) || (pos.pseudo_royal_types() & pt))
            restricted |= pos.pieces(c, pt);

        // Known major pieces are considered to have mating potential.
        else if (MAJOR_PIECES & pt)
        {
            // Check if piece is already on the board
            if (pos.count(c, pt) > 0)
                return false;

            // Check if any pawn can promote to this piece type
            if (hasPromotingPawn && (pos.promotion_piece_types(c) & pt))
                return false;
        }
        else if (is_custom(pt))
        {
            const auto [hasAttack, changesSquareColor] = custom_attack_profile(pt);

            // Fully immobile custom pieces can never contribute to mating nets.
            if (!hasAttack)
                restricted |= pos.pieces(c, pt);
            // Color-bound custom pieces behave like bishops/fers/alfil for
            // insufficient-material heuristics.
            else if (!changesSquareColor)
                colorbound |= pos.pieces(pt);
            else
            {
                if (pos.count(c, pt) > 0)
                    return false;
                if (hasPromotingPawn && (pos.promotion_piece_types(c) & pt))
                    return false;
            }
        }

        // Collect color-bound pieces
        else if (COLORBOUND_PIECES & pt)
            colorbound |= pos.pieces(pt);
    }

    Bitboard unbound = pos.pieces() ^ restricted ^ colorbound;

    // Color-bound pieces
    if ((colorbound & pos.pieces(c)) && (has_both_square_colors(colorbound) || unbound || pos.stalemate_value() != VALUE_DRAW || pos.check_counting() || pos.makpong()))
        return false;

    // Unbound pieces require one helper piece of either color
    if ((pos.pieces(c) & unbound) && (popcount(pos.pieces() ^ restricted) >= 2 || pos.stalemate_value() != VALUE_DRAW || pos.check_counting() || pos.makpong()))
        return false;

    // Non-draw stalemate with lone custom king
    if (   pos.stalemate_value() != VALUE_DRAW && pos.king_type() != KING
        && pos.pieces(c, KING) && (pos.board_bb(c, KING) & pos.board_bb(~c, KING)))
        return false;

    return true;
}

inline Bitboard checked(const Position& pos) {
    Square royalSq = pos.royal_square(pos.side_to_move());
    if (royalSq == SQ_NONE && (pos.variant()->bikjangRule || pos.variant()->flyingGeneral) && pos.count<KING>(pos.side_to_move()) == 1)
        royalSq = pos.square<KING>(pos.side_to_move());
    Bitboard checkedKing = pos.evasion_checkers() && royalSq != SQ_NONE ? square_bb(royalSq) : Bitboard(0);
    return checkedKing
        | (pos.pseudo_royal_types() ? pos.checked_pseudo_royals(pos.side_to_move()) : Bitboard(0))
        | (pos.anti_royal_types() ? pos.checked_anti_royals(pos.side_to_move()) : Bitboard(0));
}

inline Bitboard evasion_checked(const Position& pos) {
    Square royalSq = pos.royal_square(pos.side_to_move());
    if (royalSq == SQ_NONE && (pos.variant()->bikjangRule || pos.variant()->flyingGeneral) && pos.count<KING>(pos.side_to_move()) == 1)
        royalSq = pos.square<KING>(pos.side_to_move());
    return pos.evasion_checkers() && royalSq != SQ_NONE ? square_bb(royalSq) : Bitboard(0);
}

namespace FEN {

enum FenValidation : int {
    FEN_INVALID_AUTOMOVE_COUNT = -18,
    FEN_INVALID_VARIANT = -17,
    FEN_INVALID_MOVE = -16,
    FEN_INVALID_POINTS_INFO = -15,
    FEN_INVALID_COUNTING_RULE = -14,
    FEN_INVALID_CHECK_COUNT = -13,
    FEN_INVALID_PROMOTED_PIECE = -12,
    FEN_INVALID_NB_PARTS = -11,
    FEN_INVALID_CHAR = -10,
    FEN_TOUCHING_KINGS = -9,
    FEN_INVALID_BOARD_GEOMETRY = -8,
    FEN_INVALID_POCKET_INFO = -7,
    FEN_INVALID_SIDE_TO_MOVE = -6,
    FEN_INVALID_CASTLING_INFO = -5,
    FEN_INVALID_EN_PASSANT_SQ = -4,
    FEN_INVALID_NUMBER_OF_KINGS = -3,
    FEN_INVALID_HALF_MOVE_COUNTER = -2,
    FEN_INVALID_MOVE_COUNTER = -1,
    FEN_EMPTY = 0,
    FEN_OK = 1
};
enum Validation : int {
    NOK,
    OK
};

struct CharSquare {
    int rowIdx;
    int fileIdx;
    CharSquare() : rowIdx(-1), fileIdx(-1) {}
    CharSquare(int row, int file) : rowIdx(row), fileIdx(file) {}
};

inline bool operator==(const CharSquare& s1, const CharSquare& s2) {
    return s1.rowIdx == s2.rowIdx && s1.fileIdx == s2.fileIdx;
}

inline bool operator!=(const CharSquare& s1, const CharSquare& s2) {
    return !(s1 == s2);
}

inline int non_root_euclidian_distance(const CharSquare& s1, const CharSquare& s2) {
    int rowDelta = s1.rowIdx - s2.rowIdx;
    int fileDelta = s1.fileIdx - s2.fileIdx;
    return rowDelta * rowDelta + fileDelta * fileDelta;
}

class CharBoard {
private:
    const Variant* variant;
    int nbRanks;
    int nbFiles;
    std::vector<Piece> board;  // fill an array where the pieces are for later geometry checks
public:
    CharBoard(int ranks, int files, const Variant* v) : variant(v), nbRanks(ranks), nbFiles(files) {
        assert(nbFiles > 0 && nbRanks > 0);
        board = std::vector<Piece>(nbRanks * nbFiles, NO_PIECE);
    }
    Validation set_piece(int rankIdx, int fileIdx, Piece pc) {
        if (rankIdx < 0 || rankIdx >= nbRanks || fileIdx < 0 || fileIdx >= nbFiles)
        {
            std::cerr << "Invalid board index (rank: " << rankIdx << ", file: " << fileIdx
                      << ") for board of size " << nbRanks << "x" << nbFiles << "." << std::endl;
            return NOK;
        }
        board[rankIdx * nbFiles + fileIdx] = pc;
        return OK;
    }
    Piece get_piece(int rowIdx, int fileIdx) const {
        return board[rowIdx * nbFiles + fileIdx];
    }
    int get_nb_ranks() const {
        return nbRanks;
    }
    int get_nb_files() const {
        return nbFiles;
    }
    /// Returns the square of a given character
    CharSquare get_square_for_piece(Piece piece) const {
        CharSquare s;
        for (int r = 0; r < nbRanks; ++r)
        {
            for (int c = 0; c < nbFiles; ++c)
            {
                if (get_piece(r, c) == piece)
                {
                    s.rowIdx = r;
                    s.fileIdx = c;
                    return s;
                }
            }
        }
        return s;
    }
    /// Returns all square positions for a given piece
    std::vector<CharSquare> get_squares_for_pieces(Color color, PieceSet ps) const {
        std::vector<CharSquare> squares;
        for (int r = 0; r < nbRanks; ++r)
            for (int c = 0; c < nbFiles; ++c)
            {
                Piece pc = get_piece(r, c);
                if (pc != NO_PIECE && (ps & type_of(pc)) && color_of(pc) == color)
                    squares.emplace_back(CharSquare(r, c));
            }
        return squares;
    }
    int count_piece(Piece piece) const {
        return std::count(board.begin(), board.end(), piece);
    }
    friend std::ostream& operator<<(std::ostream& os, const CharBoard& board);
};

inline std::ostream& operator<<(std::ostream& os, const CharBoard& board) {
    for (int r = 0; r < board.nbRanks; ++r)
    {
        for (int c = 0; c < board.nbFiles; ++c)
        {
            Piece pc = board.get_piece(r, c);
            const std::string symbol = pc == NO_PIECE ? " " : board.variant->piece_symbol(pc);
            os << "[" << symbol << "] ";
        }
        os << std::endl;
    }
    return os;
}

inline bool contains(const std::string& str, char c) {
    return str.find(c) != std::string::npos;
}

inline std::string read_piece_symbol(const std::string& text, size_t& idx) {
    if (idx >= text.size() || !Variant::is_piece_id_start(text[idx]))
        return "";
    std::string symbol(1, text[idx++]);
    if (idx < text.size() && Variant::is_piece_id_suffix(text[idx]))
        symbol.push_back(text[idx++]);
    return symbol;
}

inline bool read_fen_number(const std::string& text, size_t& idx, int& value) {
    value = 0;
    while (idx < text.size() && std::isdigit(static_cast<unsigned char>(text[idx])))
    {
        int digit = text[idx++] - '0';
        if (value > (std::numeric_limits<int>::max() - digit) / 10)
            return false;
        value = 10 * value + digit;
    }
    return true;
}

inline Validation check_for_valid_characters(const std::string& firstFenPart, const std::string& validSpecialCharactersFirstField, const Variant* v) {
    PieceType lastPt = NO_PIECE_TYPE;
    Piece lastPc = NO_PIECE;
    bool orientationSeen = false;
    bool promotedPrefix = false;
    for (size_t i = 0; i < firstFenPart.size();)
    {
        char c = firstFenPart[i];
        if (c == '+')
        {
            if (v && v->shogiStylePromotions)
            {
                lastPt = NO_PIECE_TYPE;
                lastPc = NO_PIECE;
                promotedPrefix = true;
                ++i;
                continue;
            }
            std::cerr << "Invalid piece character: '+'." << std::endl;
            return NOK;
        }
        if (c == '~' && i + 1 < firstFenPart.size() && firstFenPart[i + 1] == ':')
        {
            if (lastPt == NO_PIECE_TYPE)
            {
                std::cerr << "Promotion origin specified without a promoted piece." << std::endl;
                return NOK;
            }
            i += 2;
            std::string originSymbol = read_piece_symbol(firstFenPart, i);
            Piece origin = v ? v->piece_from_symbol(originSymbol) : NO_PIECE;
            if (!v || origin == NO_PIECE || v->promotedPieceType[type_of(origin)] != lastPt
                || lastPc == NO_PIECE || color_of(origin) != color_of(lastPc))
            {
                std::cerr << "Invalid promoted-piece origin: '" << originSymbol << "'." << std::endl;
                return NOK;
            }
            lastPt = NO_PIECE_TYPE;
            lastPc = NO_PIECE;
            orientationSeen = false;
            continue;
        }
        if (c == '(' && v && v->laserGame)
        {
            if (orientationSeen || i == 0 || i + 2 >= firstFenPart.size()
                || !std::isdigit(static_cast<unsigned char>(firstFenPart[i + 1]))
                || firstFenPart[i + 2] != ')')
            {
                std::cerr << "Invalid orientation suffix: '('." << std::endl;
                return NOK;
            }
            if (lastPt == NO_PIECE_TYPE || !v->is_oriented(lastPt))
            {
                std::cerr << "Orientation specified for unoriented piece." << std::endl;
                return NOK;
            }
            int orient = firstFenPart[i + 1] - '0';
            if (orient < 0 || orient >= v->orientation_count(lastPt))
            {
                std::cerr << "Invalid orientation digit: '" << firstFenPart[i + 1] << "'." << std::endl;
                return NOK;
            }
            orientationSeen = true;
            i += 3;
            continue;
        }
        if (Variant::is_piece_id_start(c))
        {
            std::string symbol = read_piece_symbol(firstFenPart, i);
            Piece pc = v ? v->piece_from_symbol(symbol) : NO_PIECE;
            if (pc != NO_PIECE)
            {
                lastPt = promotedPrefix ? v->promotedPieceType[type_of(pc)] : type_of(pc);
                lastPc = lastPt == NO_PIECE_TYPE ? NO_PIECE : make_piece(color_of(pc), lastPt);
                promotedPrefix = false;
                orientationSeen = false;
                continue;
            }
            std::cerr << "Invalid piece character: '" << symbol << "'." << std::endl;
            return NOK;
        }
        lastPt = NO_PIECE_TYPE;
        lastPc = NO_PIECE;
        promotedPrefix = false;
        orientationSeen = false;
        ++i;
        if (!std::isdigit(static_cast<unsigned char>(c))
            && !contains(validSpecialCharactersFirstField, c))
        {
            std::cerr << "Invalid piece character: '" << c << "'." << std::endl;
            return NOK;
        }
        if (c == '#')
        {
            size_t pocketStart = firstFenPart.find('[');
            size_t pocketEnd = firstFenPart.find(']');
            if (v->captureType != PRISON || pocketStart == std::string::npos
                || pocketEnd == std::string::npos || i <= pocketStart || i >= pocketEnd)
            {
                std::cerr << "Prison separator is only valid inside a prison pocket." << std::endl;
                return NOK;
            }
        }
    }
    return OK;
}

inline Validation check_promoted_pieces(const std::string& firstFenPart, const Variant* v) {
    // Only check promoted pieces if the variant supports shogi-style promotions
    if (!v || !v->shogiStylePromotions)
        return OK;

    for (size_t i = 0; i < firstFenPart.length(); ++i) {
        // Look for promoted pieces ('+' followed by piece character)
        if (firstFenPart[i] == '+' && i + 1 < firstFenPart.length()) {
            size_t symbolIdx = i + 1;
            char pieceChar = firstFenPart[symbolIdx];

            // Skip if next character is not a piece character or is a special character
            if (std::isdigit(static_cast<unsigned char>(pieceChar)) || pieceChar == '/' || pieceChar == ' ' || pieceChar == '[')
                continue;

            std::string symbol = read_piece_symbol(firstFenPart, symbolIdx);
            PieceType pt = v->piece_type_from_symbol(symbol);
            if (pt == NO_PIECE_TYPE)
                continue;

            // Check if this piece type has a promoted form
            if (pt != NO_PIECE_TYPE && v->promotedPieceType[pt] == NO_PIECE_TYPE) {
                std::cerr << "Invalid promoted piece: '+' followed by '" << symbol
                         << "'. This piece cannot be promoted in variant." << std::endl;
                return NOK;
            }
            i = symbolIdx - 1;
        }
    }
    return OK;
}

inline std::vector<std::string> get_fen_parts(const std::string& fullFen, char delim) {
    std::vector<std::string> fenParts;
    std::string curPart;
    std::stringstream ss(fullFen);
    while (std::getline(ss, curPart, delim))
        if (!curPart.empty())
            fenParts.emplace_back(curPart);
    return fenParts;
}

/// fills the character board according to a given FEN string
inline Validation fill_char_board(CharBoard& board, const std::string& fenBoard, const std::string& validSpecialCharactersFirstField, const Variant* v) {
    int rankIdx = 0;
    int fileIdx = 0;
    bool firstRankSkipped = false;
    bool expectingTrailingCommitRow = false;
    bool sawLeadingCommitRow = false;
    bool sawTrailingCommitRow = false;

    for (size_t i = 0; i < fenBoard.size();)
    {
        char c = fenBoard[i];
        if (c == ' ' || c == '[')
            break;
        bool inLeadingCommitRow = v->commitGates && rankIdx == 0 && !firstRankSkipped;
        bool inTrailingCommitRow = v->commitGates && expectingTrailingCommitRow;
        if ((inLeadingCommitRow || inTrailingCommitRow) && c != '/')
        {
            if (std::isdigit(static_cast<unsigned char>(c)))
            {
                int run;
                if (!read_fen_number(fenBoard, i, run) || run > board.get_nb_files() - fileIdx)
                    return NOK;
                fileIdx += run;
            }
            else if (Variant::is_piece_id_start(c))
            {
                read_piece_symbol(fenBoard, i);
                ++fileIdx;
            }
            else
            {
                ++i;
                ++fileIdx;
            }
            continue;
        }
        if (c == '(' && v && v->laserGame)
        {
            i += (i + 2 < fenBoard.size()
               && std::isdigit(static_cast<unsigned char>(fenBoard[i + 1]))
               && fenBoard[i + 2] == ')') ? 3 : 1;
            continue;
        }
        if (c == '+' && v && v->laserGame)
        {
            i += 1;
            continue;
        }
        if (c == '*' || c == '^' || c == '_')
        {
            ++i;
            ++fileIdx;
        }
        else if (std::isdigit(static_cast<unsigned char>(c)))
        {
            int run;
            if (!read_fen_number(fenBoard, i, run) || run > board.get_nb_files() - fileIdx)
                return NOK;
            fileIdx += run;
        }
        else if (c == '/')
        {
            ++i;
            if (v->commitGates && rankIdx == 0 && !firstRankSkipped) {
                if (fileIdx != board.get_nb_files())
                {
                    std::cerr << "Invalid committed gate row width: " << fileIdx << " != " << board.get_nb_files() << std::endl;
                    return NOK;
                }
                sawLeadingCommitRow = true;
                firstRankSkipped = true;
                // ignore starting 'xx******/'
            }
            else {
                if (expectingTrailingCommitRow)
                {
                    std::cerr << "Too many rows in committed gates FEN board section." << std::endl;
                    return NOK;
                }
                ++rankIdx;
                if (fileIdx != board.get_nb_files())
                {
                    std::cerr << "curRankWidth != nbFiles: " << fileIdx << " != " << board.get_nb_files() << std::endl;
                    return NOK;
                }
            }
            if (v->commitGates && rankIdx == board.get_nb_ranks())
            {
                expectingTrailingCommitRow = true;
                fileIdx = 0;
                continue;
            }
            if (rankIdx == board.get_nb_ranks())
                break;
            fileIdx = 0;
        }
        else if (Variant::is_piece_id_start(c))
        {  // normal piece
            std::string symbol = read_piece_symbol(fenBoard, i);
            Piece pc = v->piece_from_symbol(symbol);
            if (pc == NO_PIECE)
            {
                std::cerr << "Unknown piece symbol '" << symbol << "'." << std::endl;
                return NOK;
            }
            if (fileIdx >= board.get_nb_files())
            {
                std::cerr << "File index: " << fileIdx << " for piece '" << symbol << "' exceeds maximum of allowed number of files: " << board.get_nb_files() << "." << std::endl;
                return NOK;
            }
            if (board.set_piece(v->maxRank-rankIdx, fileIdx, pc) == NOK)
                return NOK;
            // we mirror the rank index because the black pieces are given first in the FEN
            ++fileIdx;
        }
        else if (c == '~')
        {
            ++i;
            if (i < fenBoard.size() && fenBoard[i] == ':')
            {
                ++i;
                read_piece_symbol(fenBoard, i);
            }
        }
        else if (!contains(validSpecialCharactersFirstField, c))
        {
            std::cerr << "Invalid board token '" << c << "'." << std::endl;
            return NOK;
        }
        else
            ++i;
    }

    if (v->commitGates && expectingTrailingCommitRow && fileIdx != board.get_nb_files())
    {
        std::cerr << "Invalid committed gate row width: " << fileIdx << " != " << board.get_nb_files() << std::endl;
        return NOK;
    }
    if (v->commitGates && expectingTrailingCommitRow)
        sawTrailingCommitRow = true;
    if (v->commitGates && (!sawLeadingCommitRow || !sawTrailingCommitRow))
    {
        std::cerr << "Committed-gates FEN must include both leading and trailing gate rows." << std::endl;
        return NOK;
    }

    // In commit-gates variants, rankIdx counts only playable board ranks once
    // the trailing committed-gate row is entered.
    int parsedRanks = v->commitGates && expectingTrailingCommitRow ? rankIdx : rankIdx + 1;

    if (v->pieceDrops)
    { // pockets can either be defined by [] or /
        if (parsedRanks != board.get_nb_ranks() && rankIdx != board.get_nb_ranks())
        {
            std::cerr << "Invalid number of ranks. Expected: " << board.get_nb_ranks() << " Actual: " << parsedRanks << std::endl;
            return NOK;
        }
    }
    else
    {
        if (parsedRanks != board.get_nb_ranks())
        {
            std::cerr << "Invalid number of ranks. Expected: " << board.get_nb_ranks() << " Actual: " << parsedRanks << std::endl;
            return NOK;
        }
    }
    return OK;
}

inline Validation check_touching_kings(const CharBoard& board, const std::array<CharSquare, 2>& kingPositions) {
    if (non_root_euclidian_distance(kingPositions[WHITE], kingPositions[BLACK]) <= 2)
    {
        std::cerr << "King pieces are next to each other." << std::endl;
        std::cerr << board << std::endl;
        return NOK;
    }
    return OK;
}

inline Validation fill_castling_info_splitted(const std::string& castlingInfo, std::array<std::string, 2>& castlingInfoSplitted, int boardFiles = -1) {
    // Optional extended syntax:
    //   <legacy-castling-and-gating>|<white-gating-mask>/<black-gating-mask>
    // Validation keeps backward compatibility by parsing legacy flags exactly as before.
    // A present mask suffix must be well-formed (0/1 runs separated by a single '/')
    // and match the board width, mirroring Position::set, which otherwise ignores it.
    std::string legacyCastlingInfo = castlingInfo;
    std::size_t sep = castlingInfo.find('|');
    if (sep != std::string::npos)
    {
        legacyCastlingInfo = castlingInfo.substr(0, sep);
        std::string maskSpec = castlingInfo.substr(sep + 1);
        std::size_t slash = maskSpec.find('/');
        bool wellFormed = slash != std::string::npos
                       && maskSpec.find('/', slash + 1) == std::string::npos;
        std::string whiteMask = wellFormed ? maskSpec.substr(0, slash) : "";
        std::string blackMask = wellFormed ? maskSpec.substr(slash + 1) : "";
        auto isMask = [](const std::string& s) {
            return !s.empty() && s.find_first_not_of("01") == std::string::npos;
        };
        if (!wellFormed || !isMask(whiteMask) || !isMask(blackMask)
            || whiteMask.size() != blackMask.size()
            || (boardFiles > 0 && int(whiteMask.size()) != boardFiles))
        {
            std::cerr << "Invalid gating mask specification: '" << maskSpec << "'." << std::endl;
            return NOK;
        }
    }

    for (char c : legacyCastlingInfo)
    {
        if (c != '-')
        {
            if (!std::isalpha(static_cast<unsigned char>(c)))
            {
                std::cerr << "Invalid castling specification: '" << c << "'." << std::endl;
                return NOK;
            }
            else if (std::isupper(static_cast<unsigned char>(c)))
                castlingInfoSplitted[WHITE] += std::tolower(static_cast<unsigned char>(c));
            else
                castlingInfoSplitted[BLACK] += c;
        }
    }
    return OK;
}

inline std::string color_to_string(Color c) {
    switch (c)
    {
    case WHITE:
        return "WHITE";
    case BLACK:
        return "BLACK";
    case COLOR_NB:
        return "COLOR_NB";
    default:
        return "INVALID_COLOR";
    }
}

inline std::string castling_rights_to_string(CastlingRights castlingRights) {
    switch (castlingRights)
    {
    case KING_SIDE:
        return "KING_SIDE";
    case QUEEN_SIDE:
        return "QUEEN_SIDE";
    case WHITE_OO:
        return "WHITE_OO";
    case WHITE_OOO:
        return "WHITE_OOO";
    case BLACK_OO:
        return "BLACK_OO";
    case BLACK_OOO:
        return "BLACK_OOO";
    case WHITE_CASTLING:
        return "WHITE_CASTLING";
    case BLACK_CASTLING:
        return "BLACK_CASTLING";
    case ANY_CASTLING:
        return "ANY_CASTLING";
    case CASTLING_RIGHT_NB:
        return "CASTLING_RIGHT_NB";
    default:
        return "INVALID_CASTLING_RIGHTS";
    }
}

inline Validation check_castling_rank(const std::array<std::string, 2>& castlingInfoSplitted, const CharBoard& board,
                            const std::array<CharSquare, 2>& kingPositions, const Variant* v) {

    for (Color c : {WHITE, BLACK})
    {
        const Rank castlingRank = relative_rank(c, v->castlingRank, v->maxRank);
        for (char castlingFlag : castlingInfoSplitted[c])
        {
            char displayFlag = c == WHITE
                             ? std::toupper(static_cast<unsigned char>(castlingFlag))
                             : std::tolower(static_cast<unsigned char>(castlingFlag));
            if (std::tolower(static_cast<unsigned char>(castlingFlag)) == 'k'
                || std::tolower(static_cast<unsigned char>(castlingFlag)) == 'q')
            {
                if (kingPositions[c].rowIdx != castlingRank)
                {
                    std::cerr << "The " << color_to_string(c) << " king must be on rank " << castlingRank << " if castling is enabled for " << color_to_string(c) << "." << std::endl;
                    return NOK;
                }
                bool kingside = std::tolower(static_cast<unsigned char>(castlingFlag)) == 'k';
                bool castlingRook = false;
                for (int f = kingside ? board.get_nb_files() - 1 : 0; f != kingPositions[c].fileIdx; kingside ? f-- : f++)
                {
                    Piece pc = board.get_piece(castlingRank, f);
                    if (pc != NO_PIECE
                        && (v->castlingRookPieces[c] & type_of(pc))
                        && color_of(pc) == c)
                    {
                        castlingRook = true;
                        break;
                    }
                }
                if (!castlingRook)
                {
                    std::cerr << "No castling rook for flag " << displayFlag
                              << " on castling rank " << castlingRank + 1 << "." << std::endl;
                    return NOK;
                }
            }
            else
            {
                const int fileIdx = std::tolower(static_cast<unsigned char>(castlingFlag)) - 'a';
                if (fileIdx < 0 || fileIdx >= board.get_nb_files())
                {
                    std::cerr << "Invalid castling/gating flag: " << displayFlag << std::endl;
                    return NOK;
                }
                Piece boardPiece = board.get_piece(castlingRank, fileIdx);
                // With a non-king castling piece a leading file letter can
                // disambiguate which of several such pieces may castle
                // (upstream #1087/#1089, e.g. two queens with "ega").
                // Position::set() reads that letter as the castling piece
                // square, so validation must accept it too.
                const bool castlingPieceFlag = v->castlingKingPiece[c] != KING
                                            && boardPiece == make_piece(c, v->castlingKingPiece[c]);
                if (boardPiece == NO_PIECE && !castlingPieceFlag)
                {
                    if (v->castling && v->gating)
                        std::cerr << "No castling rook or gating piece on file "
                                  << char('A' + fileIdx) << " for flag " << displayFlag << "." << std::endl;
                    else if (v->castling)
                        std::cerr << "No castling rook on file "
                                  << char('A' + fileIdx) << " for flag " << displayFlag << "." << std::endl;
                    else
                        std::cerr << "No gating piece on file "
                                  << char('A' + fileIdx) << " for flag " << displayFlag << "." << std::endl;
                    return NOK;
                }
                if (v->castling && !v->gating && !castlingPieceFlag
                    && (!(v->castlingRookPieces[c] & type_of(boardPiece))
                        || color_of(boardPiece) != c))
                {
                    std::cerr << "Flag " << displayFlag << " refers to file "
                              << char('A' + fileIdx) << ", but that square does not contain a "
                              << color_to_string(c) << " castling rook." << std::endl;
                    return NOK;
                }
            }
        }
    }
    return OK;
}

inline Validation check_standard_castling(std::array<std::string, 2>& castlingInfoSplitted, const CharBoard& board,
                             const std::array<CharSquare, 2>& kingPositions, const std::array<CharSquare, 2>& kingPositionsStart,
                             const std::array<std::vector<CharSquare>, 2>& rookPositionsStart, const Variant* v) {

    for (Color c : {WHITE, BLACK})
    {
        if (castlingInfoSplitted[c].size() == 0)
            continue;
        const bool hasCastlingRight = castlingInfoSplitted[c].find('k') != std::string::npos
                                   || castlingInfoSplitted[c].find('q') != std::string::npos;
        const bool hasKingsideRight = castlingInfoSplitted[c].find('k') != std::string::npos;
        const bool hasQueensideRight = castlingInfoSplitted[c].find('q') != std::string::npos;
        if (hasCastlingRight && kingPositions[c] != kingPositionsStart[c])
        {
            std::cerr << "The " << color_to_string(c) << " KING has moved. Castling is no longer valid for " << color_to_string(c) << "." << std::endl;
            return NOK;
        }
        if (hasKingsideRight && hasQueensideRight && rookPositionsStart[c].size() == 1)
        {
            std::cerr << "The " << color_to_string(c)
                      << " side has only one rook start square, so both standard castling rights cannot be valid."
                      << std::endl;
            return NOK;
        }

        for (CastlingRights castling: {KING_SIDE, QUEEN_SIDE})
        {
            if (rookPositionsStart[c].empty())
                continue;

            size_t rookIndex = castling == QUEEN_SIDE ? 0 : rookPositionsStart[c].size() - 1;
            CharSquare rookStartingSquare = rookPositionsStart[c][rookIndex];
            char targetChar = castling == QUEEN_SIDE ? 'q' : 'k';
            if (castlingInfoSplitted[c].find(targetChar) != std::string::npos)
            {
                Piece rook = board.get_piece(rookStartingSquare.rowIdx, rookStartingSquare.fileIdx);
                if (   rook == NO_PIECE
                    || !(v->castlingRookPieces[c] & type_of(rook))
                    || color_of(rook) != c)
                {
                    std::cerr << "The " << color_to_string(c) << " ROOK on the "<<  castling_rights_to_string(castling) << " has moved. "
                              << castling_rights_to_string(castling) << " castling is no longer valid for " << color_to_string(c) << "." << std::endl;
                    return NOK;
                }
            }

        }
    }
    return OK;
}

inline Validation check_pocket_info(const std::string& fenBoard, int nbRanks, const Variant* v, std::vector<Piece>& pocket) {

    std::string pocketPart;
    if (std::count(fenBoard.begin(), fenBoard.end(), '/') == nbRanks)
    {
        std::size_t pos = fenBoard.find_last_of('/');
        if (pos == std::string::npos)
            return OK;
        pocketPart = fenBoard.substr(pos + 1);
    }
    else if (std::count(fenBoard.begin(), fenBoard.end(), '[') == 1)
    {
        std::size_t open = fenBoard.find('[');
        if (open == std::string::npos || fenBoard.empty() || fenBoard.back() != ']')
        {
            std::cerr << "Pocket specification does not end with ']'." << std::endl;
            return NOK;
        }
        pocketPart = fenBoard.substr(open + 1, fenBoard.size() - open - 2);
    }
    else
        return OK;

    const int maxPocketCount = int(SQUARE_NB) - 1;
    const int maxPocketPieces = maxPocketCount * int(PIECE_NB);
    int handCount = 0;
    bool prisonSeen = false;
    size_t prisonPieceCount = 0;
    for (size_t i = 0; i < pocketPart.size();)
    {
        char c = pocketPart[i];
        if (c == '#')
        {
            if (v->captureType != PRISON || prisonSeen || handCount > 0)
            {
                std::cerr << "Invalid prison separator in pocket." << std::endl;
                return NOK;
            }
            prisonSeen = true;
            prisonPieceCount = pocket.size();
            ++i;
            continue;
        }
        if (c == '-')
        {
            ++i;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)))
        {
            if (!read_fen_number(pocketPart, i, handCount) || handCount > maxPocketCount)
            {
                std::cerr << "Invalid pocket piece count." << std::endl;
                return NOK;
            }
            continue;
        }
        if (Variant::is_piece_id_start(c))
        {
            std::string symbol = read_piece_symbol(pocketPart, i);
            Piece pc = v->piece_from_symbol(symbol);
            if (pc == NO_PIECE)
            {
                std::cerr << "Invalid pocket piece: '" << symbol << "'." << std::endl;
                return NOK;
            }
            int repeats = handCount > 0 ? handCount : 1;
            if (repeats > maxPocketPieces - int(pocket.size()))
            {
                std::cerr << "Pocket contains too many pieces." << std::endl;
                return NOK;
            }
            for (int n = 0; n < repeats; ++n)
                pocket.push_back(pc);
            handCount = 0;
            continue;
        }
        std::cerr << "Invalid pocket piece: '" << c << "'." << std::endl;
        return NOK;
    }
    if (handCount > 0)
    {
        std::cerr << "Pocket piece count is missing a following piece symbol." << std::endl;
        return NOK;
    }
    if (prisonSeen && pocket.size() == prisonPieceCount)
    {
        std::cerr << "Prison separator is not followed by a prisoner." << std::endl;
        return NOK;
    }
    return OK;
}

inline int piece_count(const std::string& fenBoard, Color c, PieceType pt, const Variant* v) {
    int count = 0;
    Piece target = make_piece(c, pt);
    for (size_t i = 0; i < fenBoard.size();)
    {
        char token = fenBoard[i];
        if (token == '~' && i + 1 < fenBoard.size() && fenBoard[i + 1] == ':')
        {
            i += 2;
            read_piece_symbol(fenBoard, i);
        }
        else if (Variant::is_piece_id_start(token))
        {
            std::string symbol = read_piece_symbol(fenBoard, i);
            if (v->piece_from_symbol(symbol) == target)
                ++count;
        }
        else
            ++i;
    }
    return count;
}

inline int piece_count(const std::vector<Piece>& pieces, Color c, PieceType pt) {
    return std::count(pieces.begin(), pieces.end(), make_piece(c, pt));
}

inline Validation check_number_of_kings(const std::string& fenBoard, const std::string& startFenBoard, const Variant* v) {
    int nbWhiteKings = piece_count(fenBoard, WHITE, KING, v);
    int nbBlackKings = piece_count(fenBoard, BLACK, KING, v);
    int nbWhiteKingsStart = piece_count(startFenBoard, WHITE, KING, v);
    int nbBlackKingsStart = piece_count(startFenBoard, BLACK, KING, v);

    if (nbWhiteKings > 1)
    {
        std::cerr << "Invalid number of white kings. Maximum: 1. Given: " << nbWhiteKings << std::endl;
        return NOK;
    }
    if (nbBlackKings > 1)
    {
        std::cerr << "Invalid number of black kings. Maximum: 1. Given: " << nbBlackKings << std::endl;
        return NOK;
    }
    const bool capturableKing = v->allowChecks && ((v->pseudoRoyalTypes & KING) || v->crushTurns > 0);
    if (!capturableKing && nbWhiteKings != nbWhiteKingsStart)
    {
        std::cerr << "Invalid number of white kings. Expected: " << nbWhiteKingsStart << ". Given: " << nbWhiteKings << std::endl;
        return NOK;
    }
    if (!capturableKing && nbBlackKings != nbBlackKingsStart)
    {
        std::cerr << "Invalid number of black kings. Expected: " << nbBlackKingsStart << ". Given: " << nbBlackKings << std::endl;
        return NOK;
    }
    return OK;
}


inline Validation check_en_passant_square(const std::string& enPassantInfo, const Variant* v) {
    if (enPassantInfo.size() != 1 || enPassantInfo[0] != '-')
    {
        if (enPassantInfo.size() < 2)
        {
            std::cerr << "Invalid en-passant square '" << enPassantInfo << "'. Expects at least 2 characters. Actual: " << enPassantInfo.size() << " character(s)." << std::endl;
            return NOK;
        }
        if (enPassantInfo[0] < 'a' || enPassantInfo[0] > 'a' + v->maxFile)
        {
            std::cerr << "Invalid en-passant square '" << enPassantInfo << "'. File is outside the board." << std::endl;
            return NOK;
        }
        int rank = 0;
        for (size_t i = 1; i < enPassantInfo.size(); ++i)
            if (!std::isdigit(static_cast<unsigned char>(enPassantInfo[i])))
            {
                std::cerr << "Invalid en-passant square '" << enPassantInfo << "'. Expects rank digits after file." << std::endl;
                return NOK;
            }
            else
            {
                int digit = enPassantInfo[i] - '0';
                if (rank > (std::numeric_limits<int>::max() - digit) / 10)
                    return NOK;
                rank = 10 * rank + digit;
            }
        if (rank < 1 || rank > int(v->maxRank) + 1)
        {
            std::cerr << "Invalid en-passant square '" << enPassantInfo << "'. Rank is outside the board." << std::endl;
            return NOK;
        }
    }
    return OK;
}


inline Validation check_check_count(const std::string& checkCountInfo) {
    if (checkCountInfo.size() != 3)
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 3 characters. Actual: " << checkCountInfo.size() << " character(s)." << std::endl;
        return NOK;
    }
    if (!std::isdigit(static_cast<unsigned char>(checkCountInfo[0])))
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 1st character to be a digit." << std::endl;
        return NOK;
    }
    if (!std::isdigit(static_cast<unsigned char>(checkCountInfo[2]))) {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 3rd character to be a digit." << std::endl;
        return NOK;
    }
    if (checkCountInfo[1] != '+')
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects '+' separator." << std::endl;
        return NOK;
    }
    return OK;
}

inline Validation check_lichess_check_count(const std::string& checkCountInfo) {
    if (checkCountInfo.size() != 4)
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 4 characters. Actual: " << checkCountInfo.size() << " character(s)." << std::endl;
        return NOK;
    }
    if (!std::isdigit(static_cast<unsigned char>(checkCountInfo[1])) || checkCountInfo[1] - '0' > 3)
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 2nd character to be a digit up to 3." << std::endl;
        return NOK;
    }
    if (!std::isdigit(static_cast<unsigned char>(checkCountInfo[3])) || checkCountInfo[3] - '0' > 3) {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects 4th character to be a digit up to 3." << std::endl;
        return NOK;
    }
    if (checkCountInfo[0] != '+' || checkCountInfo[2] != '+')
    {
        std::cerr << "Invalid check count '" << checkCountInfo << "'. Expects '+' separators." << std::endl;
        return NOK;
    }
    return OK;
}

inline Validation check_digit_field(const std::string& field) {
    if (field.size() == 1 && field[0] == '-')
        return OK;
    for (char c : field)
        if (!std::isdigit(static_cast<unsigned char>(c)))
            return NOK;
    return OK;
}

inline std::string get_valid_special_chars(const Variant* v) {
    std::string validSpecialCharactersFirstField = "/*^_";
    // Whether or not '-', '+', '~', '[', ']' are valid depends on the variant being played.
    if (v->shogiStylePromotions)
        validSpecialCharactersFirstField += '+';
    if (v->promotionPieceTypes[WHITE] || v->promotionPieceTypes[BLACK])
        validSpecialCharactersFirstField += '~';
    if (v->pieceDrops || v->seirawanGating || v->potions || v->promotionRequireInHand || v->promotionConsumeInHand)
        validSpecialCharactersFirstField += "[-]";
    if (v->captureType == PRISON)
        validSpecialCharactersFirstField += '#';
    return validSpecialCharactersFirstField;
}

inline FenValidation validate_fen(const std::string& fen, const Variant* v, bool chess960 = false) {

    const std::string validSpecialCharactersFirstField = get_valid_special_chars(v);
    // 0) Layout
    // check for empty fen
    if (fen.empty())
    {
        std::cerr << "Fen is empty." << std::endl;
        return FEN_EMPTY;
    }

    std::size_t pointsStart = fen.find('{');
    std::size_t pointsEnd = fen.find('}', pointsStart);
    std::string pointsCount = "";
    std::string potionInfo = "";
    std::string potionCooldownInfo = "";
    std::string modifiedFen = fen;

    // Extract points data if exists
    if (pointsStart != std::string::npos && pointsEnd != std::string::npos && pointsEnd > pointsStart) {
        pointsCount = fen.substr(pointsStart, pointsEnd - pointsStart + 1);
        modifiedFen.erase(pointsStart, pointsEnd - pointsStart + 1); // Remove points data from FEN
    }

    // Optional potion extension syntax (spell-chess testing):
    //   ... [points] [f:e4|j:e4|wf:e4,wj:e4,bf:e4,bj:e4|-] <wf wj bf bj>
    // where <w b> is accepted as compact form.
    auto rtrim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
            s.pop_back();
    };
    rtrim(modifiedFen);
    // History follows all other extensions, in D: then T: order.
    char lastHistoryTag = 'Z';
    while (!modifiedFen.empty())
    {
        size_t space = modifiedFen.find_last_of(' ');
        std::string field = modifiedFen.substr(space == std::string::npos ? 0 : space + 1);
        if (field.size() < 2 || field[1] != ':' || (field[0] != 'D' && field[0] != 'T'))
            break;
        if (field[0] >= lastHistoryTag
            || (field[0] == 'D' && !v->promotionDeclineRule)
            || (field[0] == 'T' && !v->lionCapturingRule))
            return FEN_INVALID_CHAR;
        lastHistoryTag = field[0];
        std::string squares = field.substr(2);
        if (squares.empty() || squares.front() == ',' || squares.back() == ','
            || squares.find(",,") != std::string::npos)
            return FEN_INVALID_CHAR;
        for (const auto& square : get_fen_parts(squares, ','))
            if (square.empty() || square == "-" || check_en_passant_square(square, v) == NOK)
                return FEN_INVALID_CHAR;
        modifiedFen.erase(space == std::string::npos ? 0 : space);
        rtrim(modifiedFen);
    }
    if (!modifiedFen.empty() && modifiedFen.back() == '>')
    {
        size_t open = modifiedFen.find_last_of('<');
        if (open != std::string::npos)
        {
            potionCooldownInfo = modifiedFen.substr(open);
            modifiedFen.erase(open);
            rtrim(modifiedFen);
        }
    }
    if (!modifiedFen.empty() && v->potions)
    {
        size_t lastSpace = modifiedFen.find_last_of(' ');
        std::string lastToken = lastSpace == std::string::npos ? modifiedFen : modifiedFen.substr(lastSpace + 1);
        bool legacyPotion = lastToken.size() > 3 && lastToken[1] == ':'
                         && (lastToken[0] == 'f' || lastToken[0] == 'j');
        bool explicitPotion = lastToken.size() > 4 && lastToken[2] == ':'
                           && (lastToken[0] == 'w' || lastToken[0] == 'b')
                           && (lastToken[1] == 'f' || lastToken[1] == 'j');
        if (lastToken == "-" || legacyPotion || explicitPotion)
        {
            potionInfo = lastToken;
            if (lastSpace == std::string::npos)
                modifiedFen.clear();
            else
                modifiedFen.erase(lastSpace);
        }
    }

    std::vector<std::string> fenParts = get_fen_parts(modifiedFen, ' ');
    std::vector<std::string> startFenParts = get_fen_parts(v->startFen, ' ');

    // check for number of parts
    const unsigned int maxNumberFenParts = 6 + v->checkCounting;
    if (fenParts.empty() || fenParts.size() > maxNumberFenParts
        || (lastHistoryTag != 'Z' && fenParts.size() != maxNumberFenParts))
    {
        std::cerr << "Invalid number of fen parts. Expected: >= 1 and <= " << maxNumberFenParts
                  << " Actual: " << fenParts.size() << std::endl;
        return FEN_INVALID_NB_PARTS;
    }

    // 1) Part
    // check for valid characters
    if (check_for_valid_characters(fenParts[0], validSpecialCharactersFirstField, v) == NOK)
        return FEN_INVALID_CHAR;

    // check for valid promoted pieces
    if (check_promoted_pieces(fenParts[0], v) == NOK)
        return FEN_INVALID_PROMOTED_PIECE;

    // check for number of ranks
    const int nbRanks = v->maxRank + 1;
    // check for number of files
    const int nbFiles = v->maxFile + 1;
    CharBoard board(nbRanks, nbFiles, v);  // create a 2D piece board for later geometry checks

    if (fill_char_board(board, fenParts[0], validSpecialCharactersFirstField, v) == NOK)
        return FEN_INVALID_BOARD_GEOMETRY;

    // check for pocket
    std::vector<Piece> pocket;
    if (v->pieceDrops || v->seirawanGating || v->potions || v->promotionRequireInHand || v->promotionConsumeInHand)
    {
        if (check_pocket_info(fenParts[0], nbRanks, v, pocket) == NOK)
            return FEN_INVALID_POCKET_INFO;
    }

    for (Color c : {WHITE, BLACK})
    {
        int autoMovers = 0;
        for (PieceSet ps = v->autoMoveTypes; ps;)
            autoMovers += piece_count(fenParts[0], c, pop_lsb(ps), v);
        if (autoMovers > 1)
        {
            std::cerr << "At most one auto-moving piece per side is supported." << std::endl;
            return FEN_INVALID_AUTOMOVE_COUNT;
        }
    }

    // check for number of kings
    if (v->pieceTypes & KING)
    {
        // we have a royal king in this variant,
        // ensure that each side has exactly as many kings as in the starting position
        // (variants like giveaway use the COMMONER piece type instead)
        if (check_number_of_kings(fenParts[0], startFenParts[0], v) == NOK)
            return FEN_INVALID_NUMBER_OF_KINGS;

        // check for touching kings if there are exactly two royal kings on the board (excluding pocket)
        if (   v->kingType == KING && !v->allowChecks
            && piece_count(fenParts[0], WHITE, KING, v) - piece_count(pocket, WHITE, KING) == 1
            && piece_count(fenParts[0], BLACK, KING, v) - piece_count(pocket, BLACK, KING) == 1)
        {
            std::array<CharSquare, 2> kingPositions;
            kingPositions[WHITE] = board.get_square_for_piece(make_piece(WHITE, KING));
            kingPositions[BLACK] = board.get_square_for_piece(make_piece(BLACK, KING));
            if (check_touching_kings(board, kingPositions) == NOK)
                return FEN_TOUCHING_KINGS;
        }
    }

    // 2) Part
    // check side to move char
    if (fenParts.size() >= 2 && fenParts[1] != "w" && fenParts[1] != "b")
    {
        std::cerr << "Invalid side to move specification: '" << fenParts[1] << "'." << std::endl;
        return FEN_INVALID_SIDE_TO_MOVE;
    }

    // Castling and en passant can be skipped when the next field is a pure
    // digit counter (halfmove) or, in check-counting variants, an inline
    // check-count field like "7+7" (e.g. rookmate). A digit-leading hand
    // like "2P" (USI sfen) must not trigger the skip.
    auto is_all_digits = [](const std::string& s) {
        return !s.empty() && std::all_of(s.begin(), s.end(),
                                         [](unsigned char ch) { return std::isdigit(ch); });
    };
    auto is_inline_check_count = [v](const std::string& s) {
        return v->checkCounting && s.size() == 3
            && std::isdigit(static_cast<unsigned char>(s[0]))
            && s[1] == '+'
            && std::isdigit(static_cast<unsigned char>(s[2]));
    };
    bool skipCastlingAndEp =
        (fenParts.size() >= 4 && fenParts.size() <= 5 && is_all_digits(fenParts[2]))
        || ((fenParts.size() == 3 || fenParts.size() == 5) && is_inline_check_count(fenParts[2]));

    // 3) Part
    // check castling rights
    if (fenParts.size() >= 3 && !skipCastlingAndEp && v->castling)
    {
        std::array<std::string, 2> castlingInfoSplitted;
        if (fill_castling_info_splitted(fenParts[2], castlingInfoSplitted, int(v->maxFile) + 1) == NOK)
            return FEN_INVALID_CASTLING_INFO;

        if (castlingInfoSplitted[WHITE].size() != 0 || castlingInfoSplitted[BLACK].size() != 0)
        {
            std::array<CharSquare, 2> kingPositions;
            kingPositions[WHITE] = board.get_square_for_piece(make_piece(WHITE, v->castlingKingPiece[WHITE]));
            kingPositions[BLACK] = board.get_square_for_piece(make_piece(BLACK, v->castlingKingPiece[BLACK]));

            CharBoard startBoard(board.get_nb_ranks(), board.get_nb_files(), v);
            fill_char_board(startBoard, v->startFen, validSpecialCharactersFirstField, v);

            // Check pieces present on castling rank against castling/gating rights
            if (check_castling_rank(castlingInfoSplitted, board, kingPositions, v) == NOK)
                return FEN_INVALID_CASTLING_INFO;

            // only check exact squares if starting position of castling pieces is known
            if (!v->chess960 && !v->castlingDroppedPiece && !chess960)
            {
                std::array<CharSquare, 2> kingPositionsStart;
                kingPositionsStart[WHITE] = startBoard.get_square_for_piece(make_piece(WHITE, v->castlingKingPiece[WHITE]));
                kingPositionsStart[BLACK] = startBoard.get_square_for_piece(make_piece(BLACK, v->castlingKingPiece[BLACK]));
                std::array<std::vector<CharSquare>, 2> rookPositionsStart;
                rookPositionsStart[WHITE] = startBoard.get_squares_for_pieces(WHITE, v->castlingRookPieces[WHITE]);
                rookPositionsStart[BLACK] = startBoard.get_squares_for_pieces(BLACK, v->castlingRookPieces[BLACK]);

                if (check_standard_castling(castlingInfoSplitted, board, kingPositions, kingPositionsStart, rookPositionsStart, v) == NOK)
                    return FEN_INVALID_CASTLING_INFO;
            }
        }
    }

    // 4) Part
    // check en-passant square
    if (fenParts.size() >= 4 && !skipCastlingAndEp)
    {
        if (v->doubleStep && (v->pieceTypes & PAWN))
        {
            if (check_en_passant_square(fenParts[3], v) == NOK)
                return FEN_INVALID_EN_PASSANT_SQ;
        }
        else if (v->countingRule && check_digit_field(fenParts[3]) == NOK)
            return FEN_INVALID_COUNTING_RULE;
    }

    // 5) Part
    // check check count
    unsigned int optionalInbetweenFields = 2 * !skipCastlingAndEp;
    unsigned int optionalTrailingFields = 0;
    if (fenParts.size() >= 3 + optionalInbetweenFields && v->checkCounting && fenParts.size() % 2)
    {
        if (check_check_count(fenParts[2 + optionalInbetweenFields]) == NOK)
        {
            // allow valid lichess style check as alternative
            if (fenParts.size() < 5 + optionalInbetweenFields || check_lichess_check_count(fenParts[fenParts.size() - 1]) == NOK)
                return FEN_INVALID_CHECK_COUNT;
            else
                optionalTrailingFields++;
        }
        else
            optionalInbetweenFields++;
    }

    // 6) Part
    // check half move counter. Fixed positions: [board, side, (castling, ep)?,
    // (check)?, halfmove?, fullmove?, (lichess-check)?]. The old size-2/size-1
    // math pointed at the EP square for valid 5-field FENs and at the side to
    // move for 3-field FENs.
    const size_t halfMoveIndex = 2 + optionalInbetweenFields;
    const size_t moveIndex = 3 + optionalInbetweenFields;

    if (fenParts.size() > halfMoveIndex && halfMoveIndex < fenParts.size() - optionalTrailingFields
        && check_digit_field(fenParts[halfMoveIndex]) == NOK)
    {
        std::cerr << "Invalid half move counter: '" << fenParts[halfMoveIndex] << "'." << std::endl;
        return FEN_INVALID_HALF_MOVE_COUNTER;
    }

    // 7) Part
    // check move counter
    if (fenParts.size() > moveIndex && moveIndex < fenParts.size() - optionalTrailingFields
        && check_digit_field(fenParts[moveIndex]) == NOK)
    {
        std::cerr << "Invalid move counter: '" << fenParts[moveIndex] << "'." << std::endl;
        return FEN_INVALID_MOVE_COUNTER;
    }

    // 8) Check for pointsCount (for games of points)
    if (!pointsCount.empty()) {
        if (pointsCount.front() != '{' || pointsCount.back() != '}') {
            return FEN_INVALID_POINTS_INFO;
        }
        std::string content = pointsCount.substr(1, pointsCount.size() - 2); // Remove the braces
        std::vector<std::string> points = get_fen_parts(content, ' ');
        if (   points.size() != 2
            || check_digit_field(points[0]) == NOK
            || check_digit_field(points[1]) == NOK)
        {
            return FEN_INVALID_POINTS_INFO;
        }
    }

    // 9) Check optional potion extension fields.
    if (!potionInfo.empty())
    {
        if (potionInfo != "-")
        {
            if (potionInfo.front() == ',' || potionInfo.back() == ',')
                return FEN_INVALID_CHAR;

            bool seenPotionZone[COLOR_NB][Variant::POTION_TYPE_NB] = {};
            const Color implicitZoneColor = fenParts.size() <= 1 || fenParts[1] == "w"
                                          ? BLACK
                                          : WHITE;
            std::istringstream zones(potionInfo);
            std::string zone;
            while (std::getline(zones, zone, ','))
            {
                size_t offset = 0;
                Color zoneColor = implicitZoneColor;
                if (zone.size() > 1 && (zone[0] == 'w' || zone[0] == 'b'))
                {
                    offset = 1;
                    zoneColor = zone[0] == 'w' ? WHITE : BLACK;
                }
                if (!(zone.size() > offset + 3 && zone[offset + 1] == ':'
                      && (zone[offset] == 'f' || zone[offset] == 'j')))
                    return FEN_INVALID_CHAR;
                const Variant::PotionType potion = zone[offset] == 'f'
                                                  ? Variant::POTION_FREEZE
                                                  : Variant::POTION_JUMP;
                if (seenPotionZone[zoneColor][potion])
                    return FEN_INVALID_CHAR;
                seenPotionZone[zoneColor][potion] = true;
                std::string sq = zone.substr(offset + 2);
                if (sq.size() < 2 || sq[0] < 'a' || sq[0] > 'a' + v->maxFile)
                    return FEN_INVALID_CHAR;
                if (!std::all_of(sq.begin() + 1, sq.end(), [](unsigned char ch){ return std::isdigit(ch); }))
                    return FEN_INVALID_CHAR;
                int rank = 0;
                for (size_t i = 1; i < sq.size(); ++i)
                {
                    int digit = sq[i] - '0';
                    if (rank > (std::numeric_limits<int>::max() - digit) / 10)
                        return FEN_INVALID_CHAR;
                    rank = rank * 10 + digit;
                }
                if (rank < 1 || rank > v->maxRank + 1)
                    return FEN_INVALID_CHAR;
            }
        }
    }

    if (!potionCooldownInfo.empty())
    {
        if (potionCooldownInfo.front() != '<' || potionCooldownInfo.back() != '>')
            return FEN_INVALID_CHAR;
        std::string content = potionCooldownInfo.substr(1, potionCooldownInfo.size() - 2);
        std::vector<std::string> vals = get_fen_parts(content, ' ');
        if (!(vals.size() == 2 || vals.size() == 4))
            return FEN_INVALID_CHAR;
        for (const auto& value : vals)
        {
            if (value.empty())
                return FEN_INVALID_CHAR;

            size_t start = value[0] == '-' ? 1 : 0;
            if (start == value.size())
                return FEN_INVALID_CHAR;

            long long parsed = 0;
            for (size_t i = start; i < value.size(); ++i)
            {
                unsigned char ch = static_cast<unsigned char>(value[i]);
                if (!std::isdigit(ch))
                    return FEN_INVALID_CHAR;
                parsed = parsed * 10 + (value[i] - '0');
                if (parsed > std::numeric_limits<int>::max())
                    return FEN_INVALID_CHAR;
            }
        }
    }

    return FEN_OK;
}

inline FenValidation validate_position(const std::string& fen, const Variant* v,
                                      const std::vector<std::string>& moves,
                                      bool chess960 = false) {
    const std::string& validatedFen = fen == "startpos" ? v->startFen : fen;
    FenValidation status = validate_fen(validatedFen, v, chess960);
    if (status != FEN_OK)
        return status;

    StateListPtr states(new std::deque<StateInfo>(1));
    Position pos;
    UCI::init_variant(v);
    pos.set(v, validatedFen, chess960, &states->back(), Threads.empty() ? nullptr : Threads.main());

    for (const std::string& moveToken : moves)
    {
        std::string moveStr = moveToken;
        Move m = UCI::to_move(pos, moveStr);
        if (m == MOVE_NONE)
        {
            std::cerr << "Invalid move '" << moveToken << "'." << std::endl;
            return FEN_INVALID_MOVE;
        }
        states->emplace_back();
        pos.do_move(m, states->back());
    }

    return FEN_OK;
}
} // namespace FEN

} // namespace Stockfish

#endif // #ifndef APIUTIL_H_INCLUDED
