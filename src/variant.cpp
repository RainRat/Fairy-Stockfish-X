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

#include <algorithm>
#include <string>
#include <iostream>
#include <fstream>
#include <sstream>
#include <cctype>

#include "parser.h"
#include "piece.h"
#include "variant.h"
#include "direction_pair.h"

using std::string;

namespace Stockfish {

void DirectionPairSpec::conclude() {
  byColor[WHITE] = relative;
  byColor[BLACK] = reflect_direction_pairs(relative);
}

VariantMap variants; // Global object

namespace {
    std::string trim_ascii_spaces(const std::string& s) {
        const auto first = s.find_first_not_of(" \t");
        if (first == std::string::npos)
            return "";
        const auto last = s.find_last_not_of(" \t");
        return s.substr(first, last - first + 1);
    }

    std::string lower_ascii(std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    struct VariantParseWarnings {
        std::size_t boardSize = 0;
    };

    template <typename CoordToSquare>
    std::vector<std::vector<Square>> generate_nd_ttt_lines(const std::vector<int>& dims, int lineLen, CoordToSquare coord_to_square) {
        std::vector<std::vector<Square>> lines;
        const int n = int(dims.size());
        std::vector<int> dir(n);
        std::vector<int> start(n);

        auto in_bounds = [&](const std::vector<int>& p) {
            for (int i = 0; i < n; ++i)
                if (p[i] < 0 || p[i] >= dims[i])
                    return false;
            return true;
        };

        auto canonical_dir = [&](const std::vector<int>& d) {
            for (int v : d)
                if (v != 0)
                    return v > 0;
            return false;
        };

        std::function<void(int)> walk_dirs = [&](int idx) {
            if (idx == n)
            {
                bool zero = true;
                for (int v : dir)
                    zero &= v == 0;
                if (zero || !canonical_dir(dir))
                    return;

                std::function<void(int)> walk_starts = [&](int sidx) {
                    if (sidx == n)
                    {
                        std::vector<int> prev(n);
                        for (int i = 0; i < n; ++i)
                            prev[i] = start[i] - dir[i];
                        if (in_bounds(prev))
                            return;

                        std::vector<Square> line;
                        line.reserve(lineLen);
                        for (int step = 0; step < lineLen; ++step)
                        {
                            std::vector<int> p(n);
                            for (int i = 0; i < n; ++i)
                                p[i] = start[i] + step * dir[i];
                            if (!in_bounds(p))
                                return;
                            line.push_back(coord_to_square(p));
                        }

                        lines.push_back(std::move(line));
                        return;
                    }

                    for (start[sidx] = 0; start[sidx] < dims[sidx]; ++start[sidx])
                        walk_starts(sidx + 1);
                };

                walk_starts(0);
                return;
            }

            for (dir[idx] = -1; dir[idx] <= 1; ++dir[idx])
                walk_dirs(idx + 1);
        };

        walk_dirs(0);
        return lines;
    }

    // Base variant
    Variant* variant_base() {
        Variant* v = new Variant();
        return v;
    }
    // Base for all fairy variants
    Variant* chess_variant_base() {
        Variant* v = variant_base()->init();
        v->pieceToCharTable = "PNBRQ................Kpnbrq................k";
        return v;
    }
    // Standard chess
    // https://en.wikipedia.org/wiki/Chess
    Variant* chess_variant() {
        Variant* v = chess_variant_base()->init();
        v->nnueAlias = "nn-";
        v->nMoveRuleImmediate = 75;
        v->nFoldRuleImmediate = 5;
        return v;
    }
    // Chess960 aka Fischer random chess
    // https://en.wikipedia.org/wiki/Fischer_random_chess
    Variant* chess960_variant() {
        Variant* v = chess_variant()->init();
        v->chess960 = true;
        v->nnueAlias = "nn-";
        return v;
    }
    // Standard chess without castling
    Variant* nocastle_variant() {
        Variant* v = chess_variant()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w - - 0 1";
        v->castling = false;
        return v;
    }
    // Armageddon Chess
    // https://en.wikipedia.org/wiki/Fast_chess#Armageddon
    Variant* armageddon_variant() {
        Variant* v = chess_variant()->init();
        v->materialCounting = BLACK_DRAW_ODDS;
        return v;
    }
    // Torpedo Chess
    // https://arxiv.org/abs/2009.04374
    Variant* torpedo_variant() {
        Variant* v = chess_variant_base()->init();
        v->doubleStepRegion.set_color(WHITE, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.set_color(BLACK, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.edit_color(WHITE).set('P', AllSquares);
        v->doubleStepRegion.edit_color(BLACK).set('P', AllSquares);
        return v;
    }
    Variant* spell_chess_variant() {
        Variant* v = chess_variant()->init();
        v->variantTemplate = "spell-chess";
        v->potions = true;
        v->potionPiece[Variant::POTION_FREEZE] = CUSTOM_PIECE_1;
        v->potionPiece[Variant::POTION_JUMP] = CUSTOM_PIECE_2;
        v->potionCooldown[Variant::POTION_FREEZE] = 3;
        v->potionCooldown[Variant::POTION_JUMP] = 3;
        v->potionDropOnOccupied = true;
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->pieceToChar[make_piece(WHITE, CUSTOM_PIECE_1)] = 'F';
        v->pieceToChar[make_piece(BLACK, CUSTOM_PIECE_1)] = 'f';
        v->pieceToChar[make_piece(WHITE, CUSTOM_PIECE_2)] = 'J';
        v->pieceToChar[make_piece(BLACK, CUSTOM_PIECE_2)] = 'j';
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->extinctionPieceCount = 0;
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[JJFFFFFjjfffff] w KQkq - 0 1";
        return v;
    }
    // Berolina Chess
    // https://www.chessvariants.com/dpieces.dir/berlin.html
    Variant* berolina_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(PAWN);
        v->add_piece(CUSTOM_PIECE_1, 'p', "mfFcfeWimfnA");
        v->mainPromotionPawnType = CUSTOM_PIECE_1;
        v->promotionPawnTypes = piece_set(CUSTOM_PIECE_1);
        v->enPassantTypes = piece_set(CUSTOM_PIECE_1);
        v->nMoveRuleTypes = piece_set(CUSTOM_PIECE_1);
        return v;
    }
    // Pawnsideways
    // https://arxiv.org/abs/2009.04374
    Variant* pawnsideways_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(PAWN);
        v->add_piece(CUSTOM_PIECE_1, 'p', "fsmWfceFifmnD");
        v->mainPromotionPawnType = CUSTOM_PIECE_1;
        v->promotionPawnTypes = piece_set(CUSTOM_PIECE_1);
        v->enPassantTypes = piece_set(CUSTOM_PIECE_1);
        v->nMoveRuleTypes = piece_set(CUSTOM_PIECE_1);
        v->doubleStepRegion.set_color(WHITE, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.set_color(BLACK, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.edit_color(WHITE).set('P', Rank2BB);
        v->doubleStepRegion.edit_color(BLACK).set('P', Rank7BB);
        return v;
    }
    // Pawnback
    // https://arxiv.org/abs/2009.04374
    Variant* pawnback_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(PAWN);
        v->add_piece(CUSTOM_PIECE_1, 'p', "fbmWfceFifmnD");
        v->mobilityRegion[WHITE][CUSTOM_PIECE_1] = (Rank2BB | Rank3BB | Rank4BB | Rank5BB | Rank6BB | Rank7BB | Rank8BB);
        v->mobilityRegion[BLACK][CUSTOM_PIECE_1] = (Rank7BB | Rank6BB | Rank5BB | Rank4BB | Rank3BB | Rank2BB | Rank1BB);
        v->mainPromotionPawnType = CUSTOM_PIECE_1;
        v->promotionPawnTypes = piece_set(CUSTOM_PIECE_1);
        v->enPassantTypes = piece_set(CUSTOM_PIECE_1);
        v->nMoveRuleTypes = NO_PIECE_SET; // backwards pawn moves are reversible
        v->doubleStepRegion.set_color(WHITE, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.set_color(BLACK, PieceTypeBitboardGroup(Bitboard(0)));
        v->doubleStepRegion.edit_color(WHITE).set('P', Rank2BB);
        v->doubleStepRegion.edit_color(BLACK).set('P', Rank7BB);
        return v;
    }
    // Legan Chess
    // https://en.wikipedia.org/wiki/Legan_chess
    Variant* legan_variant() {
        Variant* v =  chess_variant_base()->init();
        v->remove_piece(PAWN);
        v->add_piece(CUSTOM_PIECE_1, 'p', "mflFcflW");
        v->promotionRegion.set_color(WHITE, make_bitboard(SQ_A8, SQ_B8, SQ_C8, SQ_D8, SQ_A7, SQ_A6, SQ_A5));
        v->promotionRegion.set_color(BLACK, make_bitboard(SQ_E1, SQ_F1, SQ_G1, SQ_H1, SQ_H2, SQ_H3, SQ_H4));
        v->mainPromotionPawnType.set_color(WHITE, CUSTOM_PIECE_1);
        v->mainPromotionPawnType.set_color(BLACK, CUSTOM_PIECE_1);
        v->promotionPawnTypes = piece_set(CUSTOM_PIECE_1);

        v->nMoveRuleTypes = piece_set(CUSTOM_PIECE_1);
        v->startFen = "knbrp3/bqpp4/npp5/rp1p3P/p3P1PR/5PPN/4PPQB/3PRBNK w - - 0 1";
        v->doubleStep = false;
        return v;
    }
    // Balanced alternation
    // https://ieee-cog.org/2021/assets/papers/paper_230.pdf
    Variant* balanced_alternation_variant() {
        Variant* v = chess_variant()->init();
        v->multimoves = {1, 2, 2, 1, 1};
        v->multimoveCheck = false;
        v->multimoveCapture = false;
        v->nnueAlias = "nn-";
        return v;
    }
    // Pseudo-variant only used for endgame initialization
    Variant* fairy_variant() {
        Variant* v = chess_variant_base()->init();
        v->add_piece(SILVER, 's');
        v->add_piece(FERS, 'f');
        v->add_piece(ARCHBISHOP, 'a');
        v->add_piece(CHANCELLOR, 'c');
        v->add_piece(COMMONER, 'm');
        return v;
    }
    // Makruk (Thai Chess)
    // https://en.wikipedia.org/wiki/Makruk
    Variant* makruk_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "makruk";
        v->pieceToCharTable = "PN.R.M....SKpn.r.m....sk";
        v->remove_piece(BISHOP);
        v->remove_piece(QUEEN);
        v->add_piece(KHON, 's');
        v->add_piece(MET, 'm');
        v->startFen = "rnsmksnr/8/pppppppp/8/8/PPPPPPPP/8/RNSKMSNR w - - 0 1";
        v->promotionRegion.set_color(WHITE, Rank6BB | Rank7BB | Rank8BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotionPieceTypes.set_color(WHITE, piece_set(MET));
        v->promotionPieceTypes.set_color(BLACK, piece_set(MET));
        v->doubleStep = false;
        v->castling = false;
        v->nMoveRule = 0;
        v->countingRule = MAKRUK_COUNTING;
        return v;
    }
    // Makpong (Defensive Chess)
    // A Makruk variant used for tie-breaks
    // https://www.mayhematics.com/v/vol8/vc64b.pdf, p. 177
    Variant* makpong_variant() {
        Variant* v = makruk_variant()->init();
        v->makpongRule = true;
        return v;
    }
    // Ouk Chatrang, Cambodian chess
    // https://en.wikipedia.org/wiki/Makruk#Cambodian_chess
    Variant* cambodian_variant() {
        Variant* v = makruk_variant()->init();
        v->startFen = "rnsmksnr/8/pppppppp/8/8/PPPPPPPP/8/RNSKMSNR w DEde - 0 1";
        v->gating = true;
        v->cambodianMoves = true;
        v->countingRule = CAMBODIAN_COUNTING;
        v->nnueAlias = "makruk";
        return v;
    }
    // Kar Ouk
    // A variant of Cambodian chess where the first check wins
    // https://en.wikipedia.org/wiki/Makruk#Ka_Ouk
    Variant* karouk_variant() {
        Variant* v = cambodian_variant()->init();
        v->checkCounting = true;
        return v;
    }
    // ASEAN chess
    // A simplified version of south-east asian variants
    // https://aseanchess.org/laws-of-asean-chess/
    Variant* asean_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(BISHOP);
        v->remove_piece(QUEEN);
        v->add_piece(KHON, 'b');
        v->add_piece(MET, 'q');
        v->startFen = "rnbqkbnr/8/pppppppp/8/8/PPPPPPPP/8/RNBQKBNR w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(ROOK) | KNIGHT | KHON | MET);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ROOK) | KNIGHT | KHON | MET);
        v->doubleStep = false;
        v->castling = false;
        v->countingRule = ASEAN_COUNTING;
        return v;
    }
    // Ai-wok
    // A makruk variant where the met is replaced by a super-piece moving as rook, knight, or met
    Variant* aiwok_variant() {
        Variant* v = makruk_variant()->init();
        v->pieceToCharTable = "PN.R...A..SKpn.r...a..sk";
        v->remove_piece(MET);
        v->add_piece(AIWOK, 'a');
        v->startFen = "rnsaksnr/8/pppppppp/8/8/PPPPPPPP/8/RNSKASNR w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(AIWOK));
        v->promotionPieceTypes.set_color(BLACK, piece_set(AIWOK));
        return v;
    }
    // Shatranj
    // The medieval form of chess, originating from chaturanga
    // https://en.wikipedia.org/wiki/Shatranj
    Variant* shatranj_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "shatranj";
        v->pieceToCharTable = "PN.R.QB....Kpn.r.qb....k";
        v->remove_piece(BISHOP);
        v->remove_piece(QUEEN);
        v->add_piece(ALFIL, 'b');
        v->add_piece(FERS, 'q');
        v->startFen = "rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(FERS));
        v->promotionPieceTypes.set_color(BLACK, piece_set(FERS));
        v->doubleStep = false;
        v->castling = false;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionClaim = true;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->extinctionPieceCount = 1;
        v->extinctionOpponentPieceCount = 2;
        v->stalemateValue = -VALUE_MATE;
        v->nMoveRule = 70;
        return v;
    }
    // Chaturanga
    // The actual rules of the game are not known. This reflects the rules as used on chess.com.
    // https://en.wikipedia.org/wiki/Chaturanga
    Variant* chaturanga_variant() {
        Variant* v = shatranj_variant()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w - - 0 1";
        v->extinctionValue = VALUE_NONE;
        v->nnueAlias = "shatranj";
        return v;
    }
    // Amazon chess
    // The queen has the additional power of moving like a knight.
    // https://www.chessvariants.com/diffmove.dir/amazone.html
    Variant* amazon_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBR..............AKpnbr..............ak";
        v->remove_piece(QUEEN);
        v->add_piece(AMAZON, 'a');
        v->startFen = "rnbakbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBAKBNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(AMAZON) | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(AMAZON) | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Nightrider chess
    // Knights are replaced by nightriders.
    // https://en.wikipedia.org/wiki/Nightrider_(chess)
    Variant* nightrider_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(KNIGHT);
        v->add_piece(CUSTOM_PIECE_1, 'n', "NN");
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOK | BISHOP | CUSTOM_PIECE_1);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISHOP | CUSTOM_PIECE_1);
        return v;
    }
    // Grasshopper chess
    // https://en.wikipedia.org/wiki/Grasshopper_chess
    Variant* grasshopper_variant() {
        Variant* v = chess_variant_base()->init();
        v->add_piece(CUSTOM_PIECE_1, 'g', "gQ");
        v->promotionPieceTypes.edit_color(WHITE) |= CUSTOM_PIECE_1;
        v->promotionPieceTypes.edit_color(BLACK) |= CUSTOM_PIECE_1;
        v->startFen = "rnbqkbnr/gggggggg/pppppppp/8/8/PPPPPPPP/GGGGGGGG/RNBQKBNR w KQkq - 0 1";
        v->doubleStep = false;
        return v;
    }
    // Hoppel-Poppel
    // A variant from Germany where knights capture like bishops and vice versa
    // https://www.chessvariants.com/diffmove.dir/hoppel-poppel.html
    Variant* hoppelpoppel_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(KNIGHT);
        v->remove_piece(BISHOP);
        v->add_piece(KNIBIS, 'n');
        v->add_piece(BISKNI, 'b');
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOK | BISKNI | KNIBIS);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISKNI | KNIBIS);
        return v;
    }
    // New Zealand
    // Knights capture like rooks and vice versa.
    Variant* newzealand_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(ROOK);
        v->remove_piece(KNIGHT);
        v->add_piece(ROOKNI, 'r');
        v->add_piece(KNIROO, 'n');
        v->castlingRookPieces.set_color(WHITE, piece_set(ROOKNI));
        v->castlingRookPieces.set_color(BLACK, piece_set(ROOKNI));
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOKNI | BISHOP | KNIROO);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOKNI | BISHOP | KNIROO);
        return v;
    }
    // King of the Hill
    // https://lichess.org/variant/kingOfTheHill
    Variant* kingofthehill_variant() {
        Variant* v = chess_variant_base()->init();
        v->flagPieceTypes = piece_set(KING);
        v->flagRegion = (Rank4BB | Rank5BB) & (FileDBB | FileEBB);
        v->flagMove = false;
        return v;
    }
    // Racing Kings
    // https://lichess.org/variant/racingKings
    Variant* racingkings_variant() {
        Variant* v = chess_variant_base()->init();
        v->startFen = "8/8/8/8/8/8/krbnNBRK/qrbnNBRQ w - - 0 1";
        v->flagPieceTypes = piece_set(KING);
        v->flagRegion = Rank8BB;
        v->flagMove = true;
        v->castling = false;
        v->checking = CheckingRule::FORBIDDEN;
        v->endgameEval = EG_EVAL_RK;
        return v;
    }
    // Knightmate
    // https://www.chessvariants.com/diffobjective.dir/knightmate.html
    Variant* knightmate_variant() {
        Variant* v = chess_variant_base()->init();
        v->add_piece(COMMONER, 'm');
        v->remove_piece(KNIGHT);
        v->startFen = "rmbqkbmr/pppppppp/8/8/8/8/PPPPPPPP/RMBQKBMR w KQkq - 0 1";
        v->kingType = KNIGHT;
        v->castlingKingPiece.set_color(WHITE, KING);
        v->castlingKingPiece.set_color(BLACK, KING);
        v->promotionPieceTypes.set_color(WHITE, piece_set(COMMONER) | QUEEN | ROOK | BISHOP);
        v->promotionPieceTypes.set_color(BLACK, piece_set(COMMONER) | QUEEN | ROOK | BISHOP);
        return v;
    }
    // Misere chess
    // Get checkmated to win.
    // Variant used to run some selfmate analysis http://www.kotesovec.cz/gustav/gustav_alybadix.htm
    Variant* misere_variant() {
        Variant* v = chess_variant_base()->init();
        v->checkmateValue = VALUE_MATE;
        v->endgameEval = EG_EVAL_MISERE;
        return v;
    }
    // Losers chess
    // https://www.chessclub.com/help/Wild17
    Variant* losers_variant() {
        Variant* v = chess_variant_base()->init();
        v->checkmateValue = VALUE_MATE;
        v->stalemateValue = VALUE_MATE;
        v->extinctionValue = VALUE_MATE;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->extinctionPieceCount = 1;
        v->mustCapture = true;
        return v;
    }
    // Giveaway chess
    // Antichess with castling.
    // https://www.chessvariants.com/diffobjective.dir/giveaway.old.html
    Variant* giveaway_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "giveaway";
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->promotionPieceTypes.set_color(WHITE, piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->stalemateValue = VALUE_MATE;
        v->extinctionValue = VALUE_MATE;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->mustCapture = true;
        v->nnueAlias = "antichess";
        v->endgameEval = EG_EVAL_ANTI;
        return v;
    }
    // Antichess
    // https://lichess.org/variant/antichess
    Variant* antichess_variant() {
        Variant* v = giveaway_variant()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w - - 0 1";
        v->castling = false;
        v->endgameEval = EG_EVAL_ANTI;
        return v;
    }
    // Suicide chess
    // Antichess with modified stalemate adjudication.
    // https://www.freechess.org/Help/HelpFiles/suicide_chess.html
    Variant* suicide_variant() {
        Variant* v = antichess_variant()->init();
        v->stalematePieceCount = true;
        v->nnueAlias = "antichess";
        v->endgameEval = EG_EVAL_ANTI;
        return v;
    }
    // Codrus
    // Lose the king to win. Captures are mandatory.
    // http://www.binnewirtz.com/Schlagschach1.htm
    Variant* codrus_variant() {
        Variant* v = giveaway_variant()->init();
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISHOP | KNIGHT);
        v->extinctionPieceTypes = piece_set(COMMONER);
        return v;
    }
    // Extinction chess
    // https://en.wikipedia.org/wiki/Extinction_chess
    Variant* extinction_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->promotionPieceTypes.set_color(WHITE, piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT | PAWN;
        v->extinctionAllPieceTypes = false;
        return v;
    }
    // Kinglet
    // https://en.wikipedia.org/wiki/V._R._Parton#Kinglet_chess
    Variant* kinglet_variant() {
        Variant* v = extinction_variant()->init();
        v->promotionPieceTypes.set_color(WHITE, piece_set(COMMONER));
        v->promotionPieceTypes.set_color(BLACK, piece_set(COMMONER));
        v->extinctionPieceTypes = piece_set(PAWN);
        return v;
    }
    // Three Kings Chess
    // https://github.com/cutechess/cutechess/blob/master/projects/lib/src/board/threekingsboard.h
    Variant* threekings_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->startFen = "knbqkbnk/pppppppp/8/8/8/8/PPPPPPPP/KNBQKBNK w - - 0 1";
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->extinctionPieceCount = 2;
        return v;
    }
    // Horde chess
    // https://en.wikipedia.org/wiki/Dunsany%27s_chess#Horde_chess
    Variant* horde_variant() {
        Variant* v = chess_variant_base()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/1PP2PP1/PPPPPPPP/PPPPPPPP/PPPPPPPP/PPPPPPPP w kq - 0 1";
        v->doubleStepRegion.edit_color(WHITE) |= Rank1BB;
        v->enPassantRegion.set_color(WHITE, Rank6BB); // exclude en passant on second rank
        v->enPassantRegion.set_color(BLACK, Rank3BB); // exclude en passant on second rank
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        return v;
    }
    // Petrified
    // Sideways pawns + petrification on capture
    // https://www.chess.com/variants/petrified
    Variant* petrified_variant() {
        Variant* v = pawnsideways_variant()->init();
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->extinctionPseudoRoyal = true;
        v->petrifyOnCaptureTypes = piece_set(COMMONER) | QUEEN | ROOK | BISHOP | KNIGHT;
        return v;
    }
    // Atomic chess without checks (ICC rules)
    // https://www.chessclub.com/help/atomic
    Variant* nocheckatomic_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "atomic";
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->blastOnCapture = true;
        v->blastOnCaptureMoverCenter = true;
        v->nnueAlias = "atomic";
        return v;
    }
    // Atomic chess
    // https://en.wikipedia.org/wiki/Atomic_chess
    Variant* atomic_variant() {
        Variant* v = nocheckatomic_variant()->init();
        v->extinctionPseudoRoyal = true;
        v->endgameEval = EG_EVAL_ATOMIC;
        return v;
    }

    // Atomar chess
    // https://web.archive.org/web/20230519082613/https://chronatog.com/wp-content/uploads/2021/09/atomar-chess-rules.pdf
    Variant* atomar_variant() {
        Variant* v = nocheckatomic_variant()->init();
        v->blastImmuneTypes = piece_set(COMMONER);
        v->mutuallyImmuneTypes = piece_set(COMMONER);
        return v;
    }

    // Duck chess
    // https://duckchess.com/
    Variant* duck_variant() {
        Variant* v = chess_variant_base()->init();
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->wallingRule = DUCK;
        v->stalemateValue = VALUE_MATE;
        v->endgameEval = EG_EVAL_DUCK;
        return v;
    }

    Variant* isolation_variant() { //https://boardgamegeek.com/boardgame/1875/isolation
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_8;
        v->maxFile = FILE_F;
        v->reset_pieces();
        v->add_piece(CUSTOM_PIECE_1, 'p', "mK"); //move as a King, but can't capture
        v->startFen = "3p2/6/6/6/6/6/6/2P3 w - - 0 1";
        v->stalemateValue = -VALUE_MATE;
        v->wallingRule = STATIC;
        v->wallingRegion.set_color(WHITE, AllSquares ^ make_bitboard(SQ_C1, SQ_D8));
        v->wallingRegion.set_color(BLACK, AllSquares ^ make_bitboard(SQ_C1, SQ_D8));
        return v;
    }

    Variant* isolation7x7_variant() {
        Variant* v = isolation_variant()->init();
        v->maxRank = RANK_7;
        v->maxFile = FILE_G;
        v->startFen = "3p3/7/7/7/7/7/3P3 w - - 0 1";
        v->wallingRegion.set_color(WHITE, AllSquares ^ make_bitboard(SQ_D1, SQ_D7));
        v->wallingRegion.set_color(BLACK, AllSquares ^ make_bitboard(SQ_D1, SQ_D7));
        return v;
    }

    Variant* snailtrail_variant() { //https://boardgamegeek.com/boardgame/37135/snailtrail
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_7;
        v->maxFile = FILE_G;
        v->reset_pieces();
        v->add_piece(CUSTOM_PIECE_1, 'p', "mK"); //move as a King, but can't capture
        v->startFen = "6p/7/7/7/7/7/P6 w - - 0 1";
        v->stalemateValue = -VALUE_MATE;
        v->wallingRule = PAST;
        return v;
    }

    // Three-check chess
    // Check the king three times to win
    // https://lichess.org/variant/threeCheck
    Variant* threecheck_variant() {
        Variant* v = chess_variant_base()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 3+3 0 1";
        v->checkCounting = true;
        return v;
    }
    // Five-check chess
    // Check the king five times to win
    Variant* fivecheck_variant() {
        Variant* v = threecheck_variant()->init();
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 5+5 0 1";
        v->nnueAlias = "3check";
        return v;
    }
    // Crazyhouse
    // Chess with piece drops
    // https://en.wikipedia.org/wiki/Crazyhouse
    Variant* crazyhouse_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "crazyhouse";
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 0 1";
        v->pieceDrops = true;
        v->captureType = HAND;
        return v;
    }
    // Loop chess
    // Variant of crazyhouse where promoted pawns are not demoted when captured
    // https://en.wikipedia.org/wiki/Crazyhouse#Variations
    Variant* loop_variant() {
        Variant* v = crazyhouse_variant()->init();
        v->dropLoop = true;
        v->nnueAlias = "crazyhouse";
        return v;
    }
    // Chessgi
    // Variant of loop chess where pawns can be dropped to the first rank
    // https://en.wikipedia.org/wiki/Crazyhouse#Variations
    Variant* chessgi_variant() {
        Variant* v = loop_variant()->init();
        v->firstRankPawnDrops = true;
        v->nnueAlias = "crazyhouse";
        return v;
    }
    // Almost hostage chess
    // https://en.wikipedia.org/wiki/Hostage_chess
    Variant* hostage_variant() {
        Variant* v = loop_variant()->init();
        v->nnueAlias = "";
        v->captureType = PRISON;
        v->prisonPawnPromotion = true;
        v->hostageExchange[QUEEN]  = piece_set(QUEEN);
        v->hostageExchange[ROOK]   = piece_set(ROOK) | QUEEN;
        v->hostageExchange[KNIGHT] = piece_set(KNIGHT) | BISHOP | ROOK | QUEEN;
        v->hostageExchange[BISHOP] = piece_set(KNIGHT) | BISHOP | ROOK | QUEEN;
        v->hostageExchange[PAWN]   = piece_set(PAWN) | KNIGHT | BISHOP | ROOK | QUEEN;
        return v;
    }
    // Bughouse
    // A four player variant where captured pieces are introduced on the other board
    // https://en.wikipedia.org/wiki/Bughouse_chess
    Variant* bughouse_variant() {
        Variant* v = crazyhouse_variant()->init();
        v->variantTemplate = "bughouse";
        v->twoBoards = true;
        v->captureType = MOVE_OUT;
        v->stalemateValue = -VALUE_MATE;
        return v;
    }
    // Koedem (Bughouse variant)
    // http://schachclub-oetigheim.de/wp-content/uploads/2016/04/Koedem-rules.pdf
    Variant* koedem_variant() {
        Variant* v = bughouse_variant()->init();
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->castlingKingPiece = COMMONER;
        v->mustDrop = true;
        v->mustDropType = COMMONER;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->extinctionOpponentPieceCount = 2; // own all kings/commoners
        return v;
    }
    // Pocket Knight chess
    // Each player has an additional knight in hand which can be dropped at any move
    // https://www.chessvariants.com/other.dir/pocket.html
    Variant* pocketknight_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "bughouse";
        v->pocketSize = 2;
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[Nn] w KQkq - 0 1";
        v->pieceDrops = true;
        v->captureType = MOVE_OUT;
        return v;
    }
    // Placement/Pre-chess
    // A shuffle variant where the players determine the placing of the back rank pieces
    // https://www.chessvariants.com/link/placement-chess
    Variant* placement_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "bughouse";
        v->startFen = "8/pppppppp/8/8/8/8/PPPPPPPP/8[KQRRBBNNkqrrbbnn] w - - 0 1";
        v->mustDrop = true;
        v->pieceDrops = true;
        v->captureType = MOVE_OUT;
        v->dropRegion.set_color(WHITE, Rank1BB);
        v->dropRegion.set_color(BLACK, Rank8BB);
        v->dropOnOppositeColors = piece_set(BISHOP);
        v->castlingDroppedPiece = true;
        v->nnueAlias = "nn-";
        return v;
    }
    // Sittuyin (Burmese chess)
    // Regional chess variant from Myanmar, similar to Makruk but with a setup phase.
    // https://en.wikipedia.org/wiki/Sittuyin
    Variant* sittuyin_variant() {
        Variant* v = makruk_variant()->init();
        v->variantTemplate = "bughouse";
        v->pieceToCharTable = "PN.R.F....SKpn.r.f....sk";
        v->startFen = "8/8/4pppp/pppp4/4PPPP/PPPP4/8/8[KFRRSSNNkfrrssnn] w - - 0 1";
        v->add_piece(MET, 'f');
        v->mustDrop = true;
        v->pieceDrops = true;
        v->captureType = MOVE_OUT;
        v->dropRegion.set_color(WHITE, Rank1BB | Rank2BB | Rank3BB);
        v->dropRegion.set_color(BLACK, Rank8BB | Rank7BB | Rank6BB);
        v->sittuyinRookDrop = true;
        v->sittuyinPromotion = true;
        v->promotionRegion.set_color(WHITE, make_bitboard(SQ_A8, SQ_B7, SQ_C6, SQ_D5, SQ_E5, SQ_F6, SQ_G7, SQ_H8));
        v->promotionRegion.set_color(BLACK, make_bitboard(SQ_A1, SQ_B2, SQ_C3, SQ_D4, SQ_E4, SQ_F3, SQ_G2, SQ_H1));
        v->promotionLimit[FERS] = 1;
        v->immobilityIllegal = false;
        v->countingRule = ASEAN_COUNTING;
        v->nMoveRule = 50;
        return v;
    }
    // S-Chess (aka Seirawan-, or SHarper chess)
    // 8x8 variant introducing the knighted pieces from capablanca chess
    // via gating when a piece first moves from its initial square.
    Variant* seirawan_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "seirawan";
        v->pieceToCharTable = "PNBRQ.E..........H...Kpnbrq.e..........h...k";
        v->add_piece(ARCHBISHOP, 'h');
        v->add_piece(CHANCELLOR, 'e');
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe] w KQBCDFGkqbcdfg - 0 1";
        v->gating = true;
        v->seirawanGating = true;
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // S-House
    // A hybrid variant of S-Chess and Crazyhouse.
    // Pieces in the pocket can either be gated or dropped.
    Variant* shouse_variant() {
        Variant* v = seirawan_variant()->init();
        v->variantTemplate = "crazyhouse";
        v->pieceDrops = true;
        v->captureType = HAND;
        return v;
    }
    // Dragon Chess
    // 8x8 variant invented by Miguel Illescas:
    // https://www.edami.com/dragonchess/
    // Like regular chess, but with an extra piece, the dragon, which moves like
    // an archbishop (i.e. bishop+knight). The dragon can be dropped at an empty
    // square on the back rank instead of making a normal move.
    Variant* dragon_variant() {
        Variant *v = chess_variant_base()->init();
        v->variantTemplate = "bughouse";
        v->pieceToCharTable = "PNBRQ............D...Kpnbrq............d...k";
        v->add_piece(ARCHBISHOP, 'd');
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[Dd] w KQkq - 0 1";
        v->pieceDrops = true;
        v->captureType = MOVE_OUT;
        v->dropRegion.set_color(WHITE, Rank1BB);
        v->dropRegion.set_color(BLACK, Rank8BB);
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Base used for most shogi variants
    Variant* minishogi_variant_base() {
        Variant* v = variant_base()->init();
        v->variantTemplate = "shogi";
        v->maxRank = RANK_5;
        v->maxFile = FILE_E;
        v->reset_pieces();
        v->add_piece(SHOGI_PAWN, 'p');
        v->add_piece(SILVER, 's');
        v->add_piece(GOLD, 'g');
        v->add_piece(BISHOP, 'b');
        v->add_piece(DRAGON_HORSE, 'h');
        v->add_piece(ROOK, 'r');
        v->add_piece(DRAGON, 'd');
        v->add_piece(KING, 'k');
        v->startFen = "rbsgk/4p/5/P4/KGSBR[-] w 0 1";
        v->pieceDrops = true;
        v->captureType = HAND;
        v->promotionRegion.set_color(WHITE, Rank5BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStep = false;
        v->castling = false;
        v->promotedPieceType[SHOGI_PAWN] = GOLD;
        v->promotedPieceType[SILVER]     = GOLD;
        v->promotedPieceType[BISHOP]     = DRAGON_HORSE;
        v->promotedPieceType[ROOK]       = DRAGON;
        v->dropNoDoubled = piece_set(SHOGI_PAWN);
        v->immobilityIllegal = true;
        v->dropNoCheckmate = piece_set(SHOGI_PAWN);
        v->stalemateValue = -VALUE_MATE;
        v->nFoldRule = 4;
        v->nMoveRule = 0;
        v->perpetualCheckIllegal = true;
        return v;
    }
    // Minishogi
    // 5x5 variant of shogi
    // https://en.wikipedia.org/wiki/Minishogi
    Variant* minishogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->pieceToCharTable = "P.BR.S...G.+.++.+Kp.br.s...g.+.++.+k";
        v->pocketSize = 5;
        v->nFoldValue = -VALUE_MATE;
        v->nFoldValueAbsolute = true;
        v->nnueAlias = "minishogi";
        return v;
    }
    // Kyoto shogi
    // 5x5 variant of shogi with pieces alternating between promotion and demotion
    // https://en.wikipedia.org/wiki/Kyoto_shogi
    Variant* kyotoshogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->add_piece(LANCE, 'l');
        v->add_piece(SHOGI_KNIGHT, 'n');
        v->startFen = "p+nks+l/5/5/5/+LSK+NP[-] w 0 1";
        v->promotionRegion.set_color(WHITE, AllSquares);
        v->promotionRegion.set_color(BLACK, AllSquares);
        v->mandatoryPiecePromotion = true;
        v->pieceDemotion = true;
        v->dropPromoted = true;
        v->promotedPieceType[LANCE]        = GOLD;
        v->promotedPieceType[SILVER]       = BISHOP;
        v->promotedPieceType[SHOGI_KNIGHT] = GOLD;
        v->promotedPieceType[SHOGI_PAWN]   = ROOK;
        v->promotedPieceType[GOLD]         = NO_PIECE_TYPE;
        v->promotedPieceType[BISHOP]       = NO_PIECE_TYPE;
        v->promotedPieceType[ROOK]         = NO_PIECE_TYPE;
        v->immobilityIllegal = false;
        v->dropNoCheckmate = NO_PIECE_SET;
        v->dropNoDoubled = NO_PIECE_SET;
        return v;
    }
    // Micro shogi
    // 4x5 shogi variant where pieces promoted and demote when capturing
    // https://en.wikipedia.org/wiki/Micro_shogi
    Variant* microshogi_variant() {
        Variant* v = kyotoshogi_variant()->init();
        v->maxFile = FILE_D;
        v->startFen = "kb+r+l/p3/4/3P/+L+RBK[-] w 0 1";
        v->promotionRegion.set_color(WHITE, AllSquares);
        v->promotionRegion.set_color(BLACK, AllSquares);
        v->piecePromotionOnCapture = true;
        v->promotedPieceType[LANCE]        = SILVER;
        v->promotedPieceType[BISHOP]       = GOLD;
        v->promotedPieceType[ROOK]         = GOLD;
        v->promotedPieceType[SHOGI_PAWN]   = SHOGI_KNIGHT;
        v->promotedPieceType[SILVER]       = NO_PIECE_TYPE;
        v->promotedPieceType[GOLD]         = NO_PIECE_TYPE;
        v->promotedPieceType[SHOGI_KNIGHT] = NO_PIECE_TYPE;
        return v;
    }
    // Dobutsu
    // Educational shogi variant on a 3x4 board
    // https://en.wikipedia.org/wiki/D%C5%8Dbutsu_sh%C5%8Dgi
    // The LPSA rules say Try wins only if the Lion cannot be immediately captured;
    // an unsafe arrival is not itself a loss, so flag safety is rechecked each turn.
    // https://joshi-shogi.com/5965/
    Variant* dobutsu_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->pieceToCharTable = "C....E...G.+.....Lc....e...g.+.....l";
        v->pocketSize = 3;
        v->maxRank = RANK_4;
        v->maxFile = FILE_C;
        v->reset_pieces();
        v->add_piece(SHOGI_PAWN, 'c');
        v->add_piece(GOLD, 'h');
        v->add_piece(FERS, 'e');
        v->add_piece(WAZIR, 'g');
        v->add_piece(COMMONER, 'l');
        v->startFen = "gle/1c1/1C1/ELG[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank4BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->mandatoryPiecePromotion = true;
        v->immobilityIllegal = false;
        v->dropNoCheckmate = NO_PIECE_SET;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(COMMONER);
        v->flagPieceTypes = piece_set(COMMONER);
        v->flagRegion.set_color(WHITE, Rank4BB);
        v->flagRegion.set_color(BLACK, Rank1BB);
        v->flagPieceSafe = true;
        v->dropNoDoubled = NO_PIECE_SET;
        v->nFoldValue = VALUE_DRAW;
        v->perpetualCheckIllegal = false;
        return v;
    }
    // Goro goro shogi
    // https://en.wikipedia.org/wiki/D%C5%8Dbutsu_sh%C5%8Dgi#Variation
    Variant* gorogoroshogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->pieceToCharTable = "P....S...G.+....+Kp....s...g.+....+k";
        v->pocketSize = 3;
        v->maxRank = RANK_6;
        v->maxFile = FILE_E;
        v->startFen = "sgkgs/5/1ppp1/1PPP1/5/SGKGS[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank5BB | Rank6BB);
        v->promotionRegion.set_color(BLACK, Rank2BB | Rank1BB);
        return v;
    }
    // Judkins shogi
    // https://en.wikipedia.org/wiki/Judkins_shogi
    Variant* judkinsshogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->pieceToCharTable = "PNBR.S...G.++++.+Kpnbr.s...g.++++.+k";
        v->maxRank = RANK_6;
        v->maxFile = FILE_F;
        v->add_piece(SHOGI_KNIGHT, 'n');
        v->startFen = "rbnsgk/5p/6/6/P5/KGSNBR[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank5BB | Rank6BB);
        v->promotionRegion.set_color(BLACK, Rank2BB | Rank1BB);
        v->promotedPieceType[SHOGI_KNIGHT] = GOLD;
        return v;
    }
    // Tori shogi
    // https://en.wikipedia.org/wiki/Tori_shogi
    Variant* torishogi_variant() {
        Variant* v = variant_base()->init();
        v->variantTemplate = "shogi";
        v->pieceToCharTable = "S.....FLR.C+.....+.PKs.....flr.c+.....+.pk";
        v->maxRank = RANK_7;
        v->maxFile = FILE_G;
        v->reset_pieces();
        v->add_piece(SHOGI_PAWN, 's');
        v->add_piece(KING, 'k');
        v->add_piece(CUSTOM_PIECE_1, 'f', "FsfW"); // falcon
        v->add_piece(CUSTOM_PIECE_2, 'c', "FvW"); // crane
        v->add_piece(CUSTOM_PIECE_3, 'l', "fRrbBlbF"); // left quail
        v->add_piece(CUSTOM_PIECE_4, 'r', "fRlbBrbF"); // right quail
        v->add_piece(CUSTOM_PIECE_5, 'p', "bFfD"); // pheasant
        v->add_piece(CUSTOM_PIECE_6, 'g', "fAbD"); // goose
        v->add_piece(CUSTOM_PIECE_7, 'e', "KbRfBbF2"); // eagle
        v->startFen = "rpckcpl/3f3/sssssss/2s1S2/SSSSSSS/3F3/LPCKCPR[-] w 0 1";
        v->pieceDrops = true;
        v->captureType = HAND;
        v->promotionRegion.set_color(WHITE, Rank6BB | Rank7BB);
        v->promotionRegion.set_color(BLACK, Rank2BB | Rank1BB);
        v->doubleStep = false;
        v->castling = false;
        v->promotedPieceType[SHOGI_PAWN]    = CUSTOM_PIECE_6; // swallow promotes to goose
        v->promotedPieceType[CUSTOM_PIECE_1] = CUSTOM_PIECE_7; // falcon promotes to eagle
        v->mandatoryPiecePromotion = true;
        v->dropNoDoubled = piece_set(SHOGI_PAWN);
        v->dropNoDoubledCount = 2;
        v->immobilityIllegal = true;
        v->dropNoCheckmate = piece_set(SHOGI_PAWN);
        v->stalemateValue = -VALUE_MATE;
        v->nFoldValue = VALUE_MATE;
        v->nFoldRule = 4;
        v->nMoveRule = 0;
        v->perpetualCheckIllegal = true;
        return v;
    }
    // EuroShogi
    // https://en.wikipedia.org/wiki/EuroShogi
    Variant* euroshogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->pieceToCharTable = "PNBR.....G.++++Kpnbr.....g.++++k";
        v->maxRank = RANK_8;
        v->maxFile = FILE_H;
        v->add_piece(CUSTOM_PIECE_1, 'n', "fNsW");
        v->startFen = "1nbgkgn1/1r4b1/pppppppp/8/8/PPPPPPPP/1B4R1/1NGKGBN1[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank6BB | Rank7BB | Rank8BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotedPieceType[CUSTOM_PIECE_1] = GOLD;
        v->mandatoryPiecePromotion = true;
        return v;
    }
    // Los Alamos chess
    // https://en.wikipedia.org/wiki/Los_Alamos_chess
    Variant* losalamos_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PN.RQ................Kpn.rq................k";
        v->maxRank = RANK_6;
        v->maxFile = FILE_F;
        v->remove_piece(BISHOP);
        v->startFen = "rnqknr/pppppp/6/6/PPPPPP/RNQKNR w - - 0 1";
        v->promotionRegion.set_color(WHITE, Rank6BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOK | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | KNIGHT);
        v->doubleStep = false;
        v->castling = false;
        return v;
    }
    // Gardner's minichess
    // https://en.wikipedia.org/wiki/Minichess#5%C3%975_chess
    Variant* gardner_variant() {
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_5;
        v->maxFile = FILE_E;
        v->startFen = "rnbqk/ppppp/5/PPPPP/RNBQK w - - 0 1";
        v->promotionRegion.set_color(WHITE, Rank5BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStep = false;
        v->castling = false;
        return v;
    }
    // Almost chess
    // Queens are replaced by chancellors
    // https://en.wikipedia.org/wiki/Almost_chess
    Variant* almost_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBR............CKpnbr............ck";
        v->remove_piece(QUEEN);
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "rnbckbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBCKBNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(CHANCELLOR) | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(CHANCELLOR) | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Sort of almost chess
    // One queen is replaced by a chancellor
    // https://en.wikipedia.org/wiki/Almost_chess#Sort_of_almost_chess
    Variant* sortofalmost_variant() {
        Variant* v = chess_variant()->init();
        v->pieceToCharTable = "PNBRQ...........CKpnbrq...........ck";
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBCKBNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(CHANCELLOR) | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Chigorin chess
    // Asymmetric variant with knight vs. bishop movements
    // https://www.chessvariants.com/diffsetup.dir/chigorin.html
    Variant* chigorin_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBR............CKpnbrq............k";
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "rbbqkbbr/pppppppp/8/8/8/8/PPPPPPPP/RNNCKNNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(CHANCELLOR) | ROOK | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISHOP);
        return v;
    }
    // Perfect chess
    // https://www.chessvariants.com/diffmove.dir/perfectchess.html
    Variant* perfect_variant() {
        Variant* v = chess_variant_base()->init();
        v->add_piece(CHANCELLOR, 'c');
        v->add_piece(ARCHBISHOP, 'm');
        v->add_piece(AMAZON, 'g');
        v->startFen = "cmqgkbnr/pppppppp/8/8/8/8/PPPPPPPP/CMQGKBNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(AMAZON) | CHANCELLOR | ARCHBISHOP | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(AMAZON) | CHANCELLOR | ARCHBISHOP | QUEEN | ROOK | BISHOP | KNIGHT);
        v->castlingRookPieces.edit_color(WHITE) |= piece_set(CHANCELLOR);
        v->castlingRookPieces.edit_color(BLACK) |= piece_set(CHANCELLOR);
        return v;
    }
    // Spartan chess
    // https://www.chessvariants.com/rules/spartan-chess
    Variant* spartan_variant() {
        Variant* v = threekings_variant()->init();
        v->add_piece(DRAGON, 'g');
        v->add_piece(ARCHBISHOP, 'w');
        v->add_piece(CUSTOM_PIECE_1, 'h', "fmFfcWimA");
        v->add_piece(CUSTOM_PIECE_2, 'l', "FAsmW");
        v->add_piece(CUSTOM_PIECE_3, 'c', "WD");
        v->startFen = "lgkcckwl/hhhhhhhh/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1";
        v->mainPromotionPawnType.set_color(BLACK, CUSTOM_PIECE_1);
        v->promotionPawnTypes.set_color(BLACK, piece_set(CUSTOM_PIECE_1));
        v->nMoveRuleTypes.set_color(BLACK, piece_set(CUSTOM_PIECE_1));
        v->promotionPieceTypes.set_color(BLACK, piece_set(COMMONER) | DRAGON | ARCHBISHOP | CUSTOM_PIECE_2 | CUSTOM_PIECE_3);
        v->promotionLimit[COMMONER] = 2;
        v->enPassantRegion.set_color(WHITE, 0);
        v->enPassantRegion.set_color(BLACK, 0);
        v->extinctionPieceCount = 0;
        v->extinctionPseudoRoyal = true;
        v->dupleCheck = true;
        return v;
    }
    // Shatar (Mongolian chess)
    // https://en.wikipedia.org/wiki/Shatar
    Variant* shatar_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBR..........J......Kpnbr..........j......k";
        v->remove_piece(QUEEN);
        v->add_piece(BERS, 'j');
        v->startFen = "rnbjkbnr/ppp1pppp/8/3p4/3P4/8/PPP1PPPP/RNBJKBNR w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(BERS));
        v->promotionPieceTypes.set_color(BLACK, piece_set(BERS));
        v->doubleStep = false;
        v->castling = false;
        v->extinctionValue = VALUE_DRAW; // Robado
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->extinctionPieceCount = 1;
        v->shatarMateRule = true;
        return v;
    }
    // Coregal chess
    // Queens are also subject to check and checkmate
    // https://www.chessvariants.com/winning.dir/coregal.html
    Variant* coregal_variant() {
        Variant* v = chess_variant_base()->init();
        v->extinctionValue = -VALUE_MATE;
        v->extinctionPieceTypes = piece_set(QUEEN);
        v->extinctionPseudoRoyal = true;
        v->extinctionPieceCount = 64; // no matter how many queens, all are royal
        return v;
    }
    // Clobber
    // https://en.wikipedia.org/wiki/Clobber
    Variant* clobber_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "P.................p.................";
        v->maxRank = RANK_6;
        v->maxFile = FILE_E;
        v->reset_pieces();
        v->add_piece(CLOBBER_PIECE, 'p');
        v->startFen = "PpPpP/pPpPp/PpPpP/pPpPp/PpPpP/pPpPp w 0 1";
        v->doubleStep = false;
        v->castling = false;
        v->stalemateValue = -VALUE_MATE;
        v->immobilityIllegal = false;
        return v;
    }
    // Breakthrough
    // https://en.wikipedia.org/wiki/Breakthrough_(board_game)
    Variant* breakthrough_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "P.................p.................";
        v->reset_pieces();
        v->add_piece(BREAKTHROUGH_PIECE, 'p');
        v->startFen = "pppppppp/pppppppp/8/8/8/8/PPPPPPPP/PPPPPPPP w 0 1";
        v->doubleStep = false;
        v->castling = false;
        v->stalemateValue = -VALUE_MATE;
        v->flagPieceTypes = piece_set(BREAKTHROUGH_PIECE);
        v->flagRegion.set_color(WHITE, Rank8BB);
        v->flagRegion.set_color(BLACK, Rank1BB);
        return v;
    }
    // Ataxx
    // https://en.wikipedia.org/wiki/Ataxx
    Variant* ataxx_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "P.................p.................";
        v->maxRank = RANK_7;
        v->maxFile = FILE_G;
        v->reset_pieces();
        v->add_piece(CUSTOM_PIECE_1, 'p', "mDmNmA");
        v->startFen = "P5p/7/7/7/7/7/p5P w 0 1";
        v->pieceDrops = true;
        v->doubleStep = false;
        v->castling = false;
        v->immobilityIllegal = false;
        v->stalemateValue = -VALUE_MATE;
        v->stalematePieceCount = true;
        v->passOnStalemate = true;
        v->enclosingDrop = ATAXX;
        v->flipEnclosedPieces = ATAXX;
        v->materialCounting = UNWEIGHTED_MATERIAL;
        v->adjudicateFullBoard = true;
        v->nMoveRule = 0;
        v->freeDrops = true;
        return v;
    }
    // Flipersi
    // https://en.wikipedia.org/wiki/Reversi
    Variant* flipersi_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "P.................p.................";
        v->maxRank = RANK_8;
        v->maxFile = FILE_H;
        v->reset_pieces();
        v->add_piece(IMMOBILE_PIECE, 'p');
        v->startFen = "8/8/8/8/8/8/8/8[] w 0 1";
        v->pieceDrops = true;
        v->freeDrops = true;
        v->doubleStep = false;
        v->castling = false;
        v->immobilityIllegal = false;
        v->stalemateValue = -VALUE_MATE;
        v->stalematePieceCount = true;
        v->passOnStalemate = false;
        v->enclosingDrop = REVERSI;
        v->enclosingDropStart = make_bitboard(SQ_D4, SQ_E4, SQ_D5, SQ_E5);
        v->flipEnclosedPieces = REVERSI;
        v->materialCounting = UNWEIGHTED_MATERIAL;
        v->adjudicateFullBoard = true;
        return v;
    }
    // Flipello
    // https://en.wikipedia.org/wiki/Reversi#Othello
    Variant* flipello_variant() {
        Variant* v = flipersi_variant()->init();
        v->startFen = "8/8/8/3pP3/3Pp3/8/8/8[] w 0 1";
        v->passOnStalemate = true;
        return v;
    }
    // Minixiangqi
    // http://mlwi.magix.net/bg/minixiangqi.htm
    Variant* minixiangqi_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "xiangqi";
        v->pieceToCharTable = "PN.R.....K.C.pn.r.....k.c.";
        v->maxRank = RANK_7;
        v->maxFile = FILE_G;
        v->reset_pieces();
        v->add_piece(ROOK, 'r');
        v->add_piece(HORSE, 'n', 'h');
        v->add_piece(KING, 'k');
        v->add_piece(CANNON, 'c');
        v->add_piece(SOLDIER, 'p');
        v->startFen = "rcnkncr/p1ppp1p/7/7/7/P1PPP1P/RCNKNCR w - - 0 1";
        v->mobilityRegion[WHITE][KING] = (Rank1BB | Rank2BB | Rank3BB) & (FileCBB | FileDBB | FileEBB);
        v->mobilityRegion[BLACK][KING] = (Rank5BB | Rank6BB | Rank7BB) & (FileCBB | FileDBB | FileEBB);
        v->kingType = WAZIR;
        v->doubleStep = false;
        v->castling = false;
        v->stalemateValue = -VALUE_MATE;
        //v->nFoldValue = VALUE_MATE;
        v->perpetualCheckIllegal = true;
        v->flyingGeneral = true;
        return v;
    }
    // Benedict Morph
    // https://greenchess.net/rules.php?v=benedict-chess
    Variant* benedictmorph_variant() {
        Variant* v = chess_variant_base()->init();
        v->captureMorph = true;
        v->rexExclusiveMorph = true;
        return v;
    }
    // Recycle Chess
    // https://brainking.com/en/GameRules?tp=9
    Variant* recycle_variant() {
        Variant* v = crazyhouse_variant()->init();
        v->selfCapture = true;
        return v;
    }
    // Anti-Andernach Chess
    // https://en.wikipedia.org/wiki/Andernach_chess
    Variant* antiandernach_variant() {
        Variant* v = chess_variant()->init();
        v->changingColorTrigger = ColorChangeTrigger::ON_NON_CAPTURE;
        v->changingColorPieceTypes = ~piece_set(KING);
        return v;
    }
    // Andernach Chess
    Variant* andernach_variant() {
        Variant* v = chess_variant()->init();
        v->changingColorTrigger = ColorChangeTrigger::ON_CAPTURE;
        v->changingColorPieceTypes = ~piece_set(KING);
        return v;
    }
    // Super-Andernach Chess
    Variant* superandernach_variant() {
        Variant* v = chess_variant()->init();
        v->changingColorTrigger = ColorChangeTrigger::ALWAYS;
        v->changingColorPieceTypes = ~piece_set(KING);
        return v;
    }
#ifdef LARGEBOARDS
    // Musketeer Chess
    // https://musketeerchess.net
    // A Seirawan-inspired variant with unique gating mechanics.
    // Pieces are introduced to predefined squares, chosen before game start, this is named Gating Selection = Where the chosen piece is going to be gated
    // Gating of the additional pieces is activated when first-rank pieces move for the first time. Only the additional piece waiting to be gated on that specific square can be introduced.
    // Features a variety of new pieces, thus there is a piece selection step where both players must agree to chose the additional piece combination.
    // In Fairy Stockfish the Piece Selection is determined at the PieceToCharTable, this default combination can be changed in variant.ini
    Variant* musketeer_variant() {
        Variant* v = chess_variant()->init();
        v->variantTemplate = "seirawan";
        v->pieceToCharTable = "PNBRQ.E....C.AF.MH.SU........D............LKpnbrq.e....c.af.mh.su........d............lk";  // The default piece combo in Musketeer Chess is Leopard L and Musketeer Cannon O
        v->add_piece(ARCHBISHOP, 'a');
        v->add_piece(CHANCELLOR, 'm');
        v->add_piece(AMAZON, 'd'); // also called Dragon in Musketeer, but Amazon is the most accurate  
        v->add_piece(CUSTOM_PIECE_1, 'l', "B2N"); // Leopard
        v->add_piece(CUSTOM_PIECE_2, 'h', "ADGH"); // Hawk
        v->add_piece(CUSTOM_PIECE_3, 'u', "NC"); // Unicorn
        v->add_piece(CUSTOM_PIECE_4, 's', "B2ND"); // Spider
        v->add_piece(CUSTOM_PIECE_5, 'f', "B3vND"); // Fortress
        v->add_piece(CUSTOM_PIECE_6, 'e', "FWDA"); // Musketeer Elephant
        v->add_piece(CUSTOM_PIECE_7, 'c', "FWDsN"); // Musketeer Cannon

        //"********/rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR/******** w KQkq - 0 1"
        v->startFen = "lc******/rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR/LC****** w KQkq - 0 1";
        v->gating = true;
        v->commitGates = true;
        v->promotionPieceTypes.set_color(BLACK, piece_set(CUSTOM_PIECE_1) | CUSTOM_PIECE_7 | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(WHITE, piece_set(CUSTOM_PIECE_1) | CUSTOM_PIECE_7 | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Shogi (Japanese chess)
    // https://en.wikipedia.org/wiki/Shogi
    Variant* shogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->maxRank = RANK_9;
        v->maxFile = FILE_I;
        v->add_piece(LANCE, 'l');
        v->add_piece(SHOGI_KNIGHT, 'n');
        v->startFen = "lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank7BB | Rank8BB | Rank9BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotedPieceType[LANCE]        = GOLD;
        v->promotedPieceType[SHOGI_KNIGHT] = GOLD;
        return v;
    }
    // Check-Shogi
    // Shogi variant with check counting enabled
    Variant* checkshogi_variant() {
        Variant* v = shogi_variant()->init();
        v->checkCounting = true;
        return v;
    }
    // Sho-Shogi
    // 16-th century shogi variant with one additional piece and no drops
    // https://en.wikipedia.org/wiki/Sho_shogi
    Variant* shoshogi_variant() {
        Variant* v = shogi_variant()->init();
        v->pieceToCharTable = "PNBRLSE..G.+.++.++Kpnbrlse..g.+.++.++k";
        v->remove_piece(KING);
        v->add_piece(COMMONER, 'k');
        v->add_piece(CUSTOM_PIECE_1, 'e', "FsfW"); // drunk elephant
        v->startFen = "lnsgkgsnl/1r2e2b1/ppppppppp/9/9/9/PPPPPPPPP/1B2E2R1/LNSGKGSNL w 0 1";
        v->captureType = MOVE_OUT;
        v->pieceDrops = false;
        v->promotedPieceType[CUSTOM_PIECE_1] = COMMONER;
        v->castlingKingPiece = COMMONER;
        // Keep king/prince pseudo-royalty independent from bare-material
        // adjudication.  The promoted elephant is another COMMONER, so the
        // last remaining commoner is the sole royal piece.
        v->pseudoRoyalTypes = piece_set(COMMONER);
        v->pseudoRoyalCount = 1;
        v->pseudoRoyalValue = -VALUE_MATE;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionClaim = true;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->extinctionPieceCount = 1;
        v->extinctionOpponentPieceCount = 2;
        return v;
    }
    // Yari shogi
    // https://en.wikipedia.org/wiki/Yari_shogi
    Variant* yarishogi_variant() {
        Variant* v = variant_base()->init();
        v->variantTemplate = "shogi";
        v->pieceToCharTable = "PNBR.......++++Kpnbr.......++++k";
        v->maxRank = RANK_9;
        v->maxFile = FILE_G;
        v->reset_pieces();
        v->add_piece(KING, 'k');
        v->add_piece(SHOGI_PAWN, 'p');
        v->add_piece(ROOK, 'l');
        v->add_piece(CUSTOM_PIECE_1, 'n', "fRffN"); // Yari knight
        v->add_piece(CUSTOM_PIECE_2, 'b', "fFfR"); // Yari bishop
        v->add_piece(CUSTOM_PIECE_3, 'r', "frlR"); // Yari rook
        v->add_piece(CUSTOM_PIECE_4, 'g', "WfFbR"); // Yari gold
        v->add_piece(CUSTOM_PIECE_5, 's', "fKbR"); // Yari silver
        v->startFen = "rnnkbbr/7/ppppppp/7/7/7/PPPPPPP/7/RBBKNNR[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank7BB | Rank8BB | Rank9BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotedPieceType[SHOGI_PAWN] = CUSTOM_PIECE_5;
        v->promotedPieceType[CUSTOM_PIECE_1] = CUSTOM_PIECE_4;
        v->promotedPieceType[CUSTOM_PIECE_2] = CUSTOM_PIECE_4;
        v->promotedPieceType[CUSTOM_PIECE_3] = ROOK;
        v->pieceDrops = true;
        v->captureType = HAND;
        v->doubleStep = false;
        v->castling = false;
        v->dropNoDoubled = piece_set(SHOGI_PAWN);
        v->immobilityIllegal = true;
        v->dropNoCheckmate = NO_PIECE_SET;
        v->stalemateValue = -VALUE_MATE;
        v->nFoldRule = 3;
        v->nMoveRule = 0;
        v->perpetualCheckIllegal = true;
        return v;
    }
    // Okisaki shogi
    // https://en.wikipedia.org/wiki/Okisaki_shogi
    Variant* okisakishogi_variant() {
        Variant* v = minishogi_variant_base()->init();
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->add_piece(CUSTOM_PIECE_1, 'l', "vR"); // Vertical slider
        v->add_piece(KNIGHT, 'n');
        v->add_piece(QUEEN, 'q');
        v->startFen = "lnsgkqgsnl/1r6b1/pppppppppp/10/10/10/10/PPPPPPPPPP/1B6R1/LNSGQKGSNL[-] w 0 1";
        v->promotionRegion.set_color(WHITE, Rank8BB | Rank9BB | Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotedPieceType[CUSTOM_PIECE_1] = GOLD;
        v->promotedPieceType[KNIGHT] = GOLD;
        return v;
    }
    // Capablanca chess
    // https://en.wikipedia.org/wiki/Capablanca_chess
    Variant* capablanca_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ..AC............Kpnbrq..ac............k";
        v->maxRank = RANK_8;
        v->maxFile = FILE_J;
        v->castlingKingsideFile = FILE_I;
        v->castlingQueensideFile = FILE_C;
        v->add_piece(ARCHBISHOP, 'a');
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "rnabqkbcnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNABQKBCNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Capahouse
    // Capablanca chess with crazyhouse-style piece drops
    // https://www.pychess.org/variant/capahouse
    Variant* capahouse_variant() {
        Variant* v = capablanca_variant()->init();
        v->startFen = "rnabqkbcnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNABQKBCNR[] w KQkq - 0 1";
        v->pieceDrops = true;
        v->captureType = HAND;
        return v;
    }
    // Capablanca random chess (CRC)
    // Shuffle variant of capablanca chess
    // https://en.wikipedia.org/wiki/Capablanca_random_chess
    Variant* caparandom_variant() {
        Variant* v = capablanca_variant()->init();
        v->chess960 = true;
        v->nnueAlias = "capablanca";
        return v;
    }
    // Gothic chess
    // Capablanca chess with changed starting position
    // https://www.chessvariants.com/large.dir/gothicchess.html
    Variant* gothic_variant() {
        Variant* v = capablanca_variant()->init();
        v->startFen = "rnbqckabnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNBQCKABNR w KQkq - 0 1";
        v->nnueAlias = "capablanca";
        return v;
    }
    // Janus chess
    // 10x8 variant with two archbishops per side
    // https://en.wikipedia.org/wiki/Janus_Chess
    Variant* janus_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ............J...Kpnbrq............j...k";
        v->maxRank = RANK_8;
        v->maxFile = FILE_J;
        v->castlingKingsideFile = FILE_I;
        v->castlingQueensideFile = FILE_B;
        v->add_piece(ARCHBISHOP, 'j');
        v->startFen = "rjnbkqbnjr/pppppppppp/10/10/10/10/PPPPPPPPPP/RJNBKQBNJR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Modern chess
    // 9x9 variant with archbishops
    // https://en.wikipedia.org/wiki/Modern_chess
    Variant* modern_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ..M.............Kpnbrq..m.............k";
        v->maxRank = RANK_9;
        v->maxFile = FILE_I;
        v->promotionRegion.set_color(WHITE, Rank9BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStepRegion.set_color(WHITE, Rank2BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        v->castlingKingsideFile = FILE_G;
        v->castlingQueensideFile = FILE_C;
        v->add_piece(ARCHBISHOP, 'm');
        v->startFen = "rnbqkmbnr/ppppppppp/9/9/9/9/9/PPPPPPPPP/RNBMKQBNR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Chancellor chess
    // 9x9 variant with chancellors
    // https://en.wikipedia.org/wiki/Chancellor_chess
    Variant* chancellor_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ...........CKpnbrq...........ck";
        v->maxRank = RANK_9;
        v->maxFile = FILE_I;
        v->promotionRegion.set_color(WHITE, Rank9BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStepRegion.set_color(WHITE, Rank2BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        v->castlingKingsideFile = FILE_G;
        v->castlingQueensideFile = FILE_C;
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "rnbqkcnbr/ppppppppp/9/9/9/9/9/PPPPPPPPP/RNBQKCNBR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(CHANCELLOR) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(CHANCELLOR) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Embassy chess
    // Capablanca chess with different starting position
    // https://en.wikipedia.org/wiki/Embassy_chess
    Variant* embassy_variant() {
        Variant* v = capablanca_variant()->init();
        v->castlingKingsideFile = FILE_H;
        v->castlingQueensideFile = FILE_B;
        v->startFen = "rnbqkcabnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNBQKCABNR w KQkq - 0 1";
        v->nnueAlias = "capablanca";
        return v;
    }
    // Centaur chess (aka Royal Court)
    // 10x8 variant with a knight+commoner compound
    // https://www.chessvariants.com/large.dir/contest/royalcourt.html
    Variant* centaur_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ...............CKpnbrq...............ck";
        v->maxRank = RANK_8;
        v->maxFile = FILE_J;
        v->castlingKingsideFile = FILE_I;
        v->castlingQueensideFile = FILE_C;
        v->add_piece(CENTAUR, 'c');
        v->startFen = "rcnbqkbncr/pppppppppp/10/10/10/10/PPPPPPPPPP/RCNBQKBNCR w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(CENTAUR) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(CENTAUR) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Gustav III chess
    // 10x8 variant with an amazon piece and wall squares
    // https://www.chessvariants.com/play/gustav-iiis-chess
    Variant* gustav3_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ.............AKpnbrq.............ak";
        v->maxRank = RANK_8;
        v->maxFile = FILE_J;
        v->castlingKingsideFile = FILE_H;
        v->castlingQueensideFile = FILE_D;
        v->add_piece(AMAZON, 'a');
        v->startFen = "arnbqkbnra/*pppppppp*/*8*/*8*/*8*/*8*/*PPPPPPPP*/ARNBQKBNRA w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(AMAZON) | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(AMAZON) | QUEEN | ROOK | BISHOP | KNIGHT);
        return v;
    }
    // Jeson mor
    // Mongolian chess variant with knights only and a king of the hill like goal
    // https://en.wikipedia.org/wiki/Jeson_Mor
    Variant* jesonmor_variant() {
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_9;
        v->maxFile = FILE_I;
        v->reset_pieces();
        v->add_piece(KNIGHT, 'n');
        v->startFen = "nnnnnnnnn/9/9/9/9/9/9/9/NNNNNNNNN w - - 0 1";
        v->doubleStep = false;
        v->castling = false;
        v->stalemateValue = -VALUE_MATE;
        v->flagPieceTypes = piece_set(KNIGHT);
        v->flagRegion = make_bitboard(SQ_E5);
        v->flagMove = true;
        return v;
    }
    // Courier chess
    // Medieval variant of Shatranj on a 12x8 board
    // https://en.wikipedia.org/wiki/Courier_chess
    Variant* courier_variant() {
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_8;
        v->maxFile = FILE_L;
        v->remove_piece(QUEEN);
        v->add_piece(ALFIL, 'e');
        v->add_piece(FERS, 'f');
        v->add_piece(COMMONER, 'm');
        v->add_piece(WAZIR, 'w');
        v->startFen = "rnebmk1wbenr/1ppppp1pppp1/6f5/p5p4p/P5P4P/6F5/1PPPPP1PPPP1/RNEBMK1WBENR w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(FERS));
        v->promotionPieceTypes.set_color(BLACK, piece_set(FERS));
        v->doubleStep = false;
        v->castling = false;
        v->extinctionValue = -VALUE_MATE;
        v->extinctionClaim = true;
        v->extinctionPieceTypes = piece_set(ALL_PIECES);
        v->extinctionPieceCount = 1;
        v->extinctionOpponentPieceCount = 2;
        v->stalemateValue = -VALUE_MATE;
        return v;
    }
    // Grand chess
    // 10x10 variant with chancellors and archbishops
    // https://en.wikipedia.org/wiki/Grand_chess
    Variant* grand_variant() {
        Variant* v = chess_variant_base()->init();
        v->variantTemplate = "grand";
        v->pieceToCharTable = "PNBRQ..AC............Kpnbrq..ac............k";
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->add_piece(ARCHBISHOP, 'a');
        v->add_piece(CHANCELLOR, 'c');
        v->startFen = "r8r/1nbqkcabn1/pppppppppp/10/10/10/10/PPPPPPPPPP/1NBQKCABN1/R8R w - - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionRegion.set_color(WHITE, Rank8BB | Rank9BB | Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank3BB | Rank2BB | Rank1BB);
        v->promotionLimit[ARCHBISHOP] = 1;
        v->promotionLimit[CHANCELLOR] = 1;
        v->promotionLimit[QUEEN] = 1;
        v->promotionLimit[ROOK] = 2;
        v->promotionLimit[BISHOP] = 2;
        v->promotionLimit[KNIGHT] = 2;
        v->mandatoryPawnPromotion = false;
        v->immobilityIllegal = true;
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        v->castling = false;
        return v;
    }
    // Opulent chess
    // Variant of Grand chess with two extra pieces
    // https://www.chessvariants.com/rules/opulent-chess
    Variant* opulent_variant() {
        Variant* v = grand_variant()->init();
        v->pieceToCharTable = "PNBRQ..AC....W.......LKpnbrq..ac....w.......lk";
        v->remove_piece(KNIGHT);
        v->add_piece(CUSTOM_PIECE_1, 'n', "NW");
        v->add_piece(CUSTOM_PIECE_2, 'w', "CF");
        v->add_piece(CUSTOM_PIECE_3, 'l', "FDH");
        v->startFen = "rw6wr/clbnqknbla/pppppppppp/10/10/10/10/PPPPPPPPPP/CLBNQKNBLA/RW6WR w - - 0 1";
        v->promotionPieceTypes.edit_color(WHITE) &= ~piece_set(KNIGHT);
        v->promotionPieceTypes.edit_color(WHITE) |= CUSTOM_PIECE_1;
        v->promotionPieceTypes.edit_color(WHITE) |= CUSTOM_PIECE_2;
        v->promotionPieceTypes.edit_color(WHITE) |= CUSTOM_PIECE_3;
        v->promotionPieceTypes.set_color(BLACK, v->promotionPieceTypes[WHITE]);
        v->promotionLimit[CUSTOM_PIECE_1] = 2;
        v->promotionLimit[CUSTOM_PIECE_2] = 2;
        v->promotionLimit[CUSTOM_PIECE_3] = 2;
        return v;
    }
    // Tencubed
    // https://www.chessvariants.com/contests/10/tencubedchess.html
    Variant* tencubed_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ.CAM...........WKpnbrq.cam...........wk";
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->startFen = "2cwamwc2/1rnbqkbnr1/pppppppppp/10/10/10/10/PPPPPPPPPP/1RNBQKBNR1/2CWAMWC2 w - - 0 1";
        v->add_piece(ARCHBISHOP, 'a');
        v->add_piece(CHANCELLOR, 'm');
        v->add_piece(CUSTOM_PIECE_1, 'c', "DAW"); // Champion
        v->add_piece(CUSTOM_PIECE_2, 'w', "CF"); // Wizard
        v->promotionPieceTypes.set_color(WHITE, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN);
        v->promotionPieceTypes.set_color(BLACK, piece_set(ARCHBISHOP) | CHANCELLOR | QUEEN);
        v->promotionRegion.set_color(WHITE, Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        v->castling = false;
        return v;
    }
    // Omicron chess
    // Omega chess on a 12x10 board
    // http://www.eglebbk.dds.nl/program/chess-omicron.html
    Variant* omicron_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ..C.W...........Kpnbrq..c.w...........k";
        v->maxRank = RANK_10;
        v->maxFile = FILE_L;
        v->startFen = "w**********w/*crnbqkbnrc*/*pppppppppp*/*10*/*10*/*10*/*10*/*PPPPPPPPPP*/*CRNBQKBNRC*/W**********W w KQkq - 0 1";
        v->add_piece(CUSTOM_PIECE_1, 'c', "DAW"); // Champion
        v->add_piece(CUSTOM_PIECE_2, 'w', "CF"); // Wizard
        v->castlingKingsideFile = FILE_I;
        v->castlingQueensideFile = FILE_E;
        v->castlingRank = RANK_2;
        v->promotionRegion.set_color(WHITE, Rank9BB | Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank2BB | Rank1BB);
        v->promotionPieceTypes.set_color(WHITE, piece_set(CUSTOM_PIECE_2) | CUSTOM_PIECE_1 | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, piece_set(CUSTOM_PIECE_2) | CUSTOM_PIECE_1 | QUEEN | ROOK | BISHOP | KNIGHT);
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        return v;
    }
#ifdef VERY_LARGE_BOARDS
    // Omega chess on a 12x12 board
    Variant* omega_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ..C.W...........Kpnbrq..c.w...........k";
        v->maxRank = RANK_12;
        v->maxFile = FILE_L;
        v->startFen = "w**********w/*crnbqkbnrc*/*pppppppppp*/*10*/*10*/*10*/*10*/*10*/*10*/*PPPPPPPPPP*/*CRNBQKBNRC*/W**********W w KQkq - 0 1";
        v->add_piece(CUSTOM_PIECE_1, 'c', "DAW"); // Champion
        v->add_piece(CUSTOM_PIECE_2, 'w', "CF"); // Wizard
        v->castlingKingsideFile = FILE_I;
        v->castlingQueensideFile = FILE_E;
        v->castlingRank = RANK_2;
        // 12x12 board: White promotes on the top two ranks (11-12) and
        // Black pawns start on rank 10, so their double/triple step region
        // is Rank10 (not the 10-rank Omicron values).
        v->promotionRegion.set_color(WHITE, Rank11BB | Rank12BB);
        v->promotionRegion.set_color(BLACK, Rank2BB | Rank1BB);
        v->promotionPieceTypes.set_color(WHITE, piece_set(CUSTOM_PIECE_2) | CUSTOM_PIECE_1 | QUEEN | ROOK | BISHOP | KNIGHT);
        v->promotionPieceTypes.set_color(BLACK, v->promotionPieceTypes[WHITE]);
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank10BB);
        v->tripleStepRegion.set_color(WHITE, Rank3BB);
        v->tripleStepRegion.set_color(BLACK, Rank10BB);
        return v;
    }
#endif
    // Troitzky Chess
    // https://www.chessvariants.com/play/troitzky-chess
    Variant* troitzky_variant() {
        Variant* v =  chess_variant_base()->init();
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->startFen = "****qk****/**rnbbnr**/*pppppppp*/*8*/10/10/*8*/*PPPPPPPP*/**RNBBNR**/****QK**** w - - 0 1";
        v->promotionRegion.set_color(WHITE, make_bitboard(SQ_A6, SQ_B8, SQ_C9, SQ_D9, SQ_E10, SQ_F10, SQ_G9, SQ_H9, SQ_I8, SQ_J6));
        v->promotionRegion.set_color(BLACK, make_bitboard(SQ_A5, SQ_B3, SQ_C2, SQ_D2, SQ_E1, SQ_F1, SQ_G2, SQ_H2, SQ_I3, SQ_J5));
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        v->castling = false;
        return v;
    }
    // Wolf chess
    // https://en.wikipedia.org/wiki/Wolf_chess
    Variant* wolf_variant() {
        Variant* v = chess_variant_base()->init();
        v->maxRank = RANK_10;
        v->remove_piece(KNIGHT);
        v->add_piece(CHANCELLOR, 'w'); // wolf
        v->add_piece(ARCHBISHOP, 'f'); // fox
        v->add_piece(CUSTOM_PIECE_1, 's', "fKifmnD"); // sergeant
        v->add_piece(CUSTOM_PIECE_2, 'n', "NN"); // nightrider
        v->add_piece(CUSTOM_PIECE_3, 'e', "NNQ"); // elephant
        v->startFen = "qwfrbbnk/pssppssp/1pp2pp1/8/8/8/8/1PP2PP1/PSSPPSSP/KNBBRFWQ w - - 0 1";
        v->mainPromotionPawnType.set_color(WHITE, PAWN);
        v->mainPromotionPawnType.set_color(BLACK, PAWN);
        v->promotionPawnTypes.set_color(WHITE, piece_set(PAWN) | piece_set(CUSTOM_PIECE_1));
        v->promotionPawnTypes.set_color(BLACK, piece_set(PAWN) | piece_set(CUSTOM_PIECE_1));
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | CHANCELLOR | ARCHBISHOP | ROOK | BISHOP);
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | CHANCELLOR | ARCHBISHOP | ROOK | BISHOP);
        v->promotedPieceType[PAWN] = CUSTOM_PIECE_3;
        v->promotionRegion.set_color(WHITE, Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->doubleStepRegion.set_color(WHITE, Rank2BB | make_bitboard(SQ_B3, SQ_C3, SQ_F3, SQ_G3));
        v->doubleStepRegion.set_color(BLACK, Rank9BB | make_bitboard(SQ_B8, SQ_C8, SQ_F8, SQ_G8));
        v->enPassantTypes = piece_set(PAWN);
        v->nMoveRuleTypes = piece_set(PAWN) | piece_set(CUSTOM_PIECE_1);
        v->castling = false;
        return v;
    }
    // Shako
    // 10x10 variant with cannons by Jean-Louis Cazaux
    // https://www.chessvariants.com/large.dir/shako.html
    Variant* shako_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "PNBRQ.E....C.........Kpnbrq.e....c.........k";
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->add_piece(FERS_ALFIL, 'e');
        v->add_piece(CANNON, 'c');
        v->startFen = "c8c/ernbqkbnre/pppppppppp/10/10/10/10/PPPPPPPPPP/ERNBQKBNRE/C8C w KQkq - 0 1";
        v->promotionPieceTypes.set_color(WHITE, piece_set(QUEEN) | ROOK | BISHOP | KNIGHT | CANNON | FERS_ALFIL );
        v->promotionPieceTypes.set_color(BLACK, piece_set(QUEEN) | ROOK | BISHOP | KNIGHT | CANNON | FERS_ALFIL );
        v->promotionRegion.set_color(WHITE, Rank10BB);
        v->promotionRegion.set_color(BLACK, Rank1BB);
        v->castlingKingsideFile = FILE_H;
        v->castlingQueensideFile = FILE_D;
        v->castlingRookKingsideFile = FILE_I;
        v->castlingRookQueensideFile = FILE_B;
        v->castlingRank = RANK_2;
        v->doubleStepRegion.set_color(WHITE, Rank3BB);
        v->doubleStepRegion.set_color(BLACK, Rank8BB);
        return v;
    }
    // Clobber 10x10
    // Clobber on a 10x10 board, mainly played by computers
    // https://en.wikipedia.org/wiki/Clobber
    Variant* clobber10_variant() {
        Variant* v = clobber_variant()->init();
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->startFen = "PpPpPpPpPp/pPpPpPpPpP/PpPpPpPpPp/pPpPpPpPpP/PpPpPpPpPp/"
                      "pPpPpPpPpP/PpPpPpPpPp/pPpPpPpPpP/PpPpPpPpPp/pPpPpPpPpP w 0 1";
        return v;
    }
    // Flipello 10x10
    // Othello on a 10x10 board, mainly played by computers
    // https://en.wikipedia.org/wiki/Reversi
    Variant* flipello10_variant() {
        Variant* v = flipello_variant()->init();
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->startFen = "10/10/10/10/4pP4/4Pp4/10/10/10/10[] w - - 0 1";
        v->enclosingDropStart = make_bitboard(SQ_E5, SQ_F5, SQ_E6, SQ_F6);
        return v;
    }
    // Game of the Amazons
    // https://en.wikipedia.org/wiki/Game_of_the_Amazons
    Variant* amazons_variant() {
        Variant* v = chess_variant_base()->init();
        v->pieceToCharTable = "....Q.....................q.................";
        v->maxRank = RANK_10;
        v->maxFile = FILE_J;
        v->reset_pieces();
        v->add_piece(CUSTOM_PIECE_1, 'q', "mQ");
        v->startFen = "3q2q3/10/10/q8q/10/10/Q8Q/10/10/3Q2Q3 w - - 0 1";
        v->stalemateValue = -VALUE_MATE;
        v->wallingRule = ARROW;
        return v;
    }
    // Xiangqi (Chinese chess)
    // https://en.wikipedia.org/wiki/Xiangqi
    // Xiangqi base variant for inheriting rules without chasing rules
    Variant* xiangqi_variant_base() {
        Variant* v = minixiangqi_variant()->init();
        v->pieceToCharTable = "PN.R.AB..K.C..........pn.r.ab..k.c..........";
        v->maxRank = RANK_10;
        v->maxFile = FILE_I;
        v->add_piece(ELEPHANT, 'b', 'e');
        v->add_piece(FERS, 'a');
        v->startFen = "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w - - 0 1";
        v->mobilityRegion[WHITE][KING] = (Rank1BB | Rank2BB | Rank3BB) & (FileDBB | FileEBB | FileFBB);
        v->mobilityRegion[BLACK][KING] = (Rank8BB | Rank9BB | Rank10BB) & (FileDBB | FileEBB | FileFBB);
        v->mobilityRegion[WHITE][FERS] = v->mobilityRegion[WHITE][KING];
        v->mobilityRegion[BLACK][FERS] = v->mobilityRegion[BLACK][KING];
        v->mobilityRegion[WHITE][ELEPHANT] = Rank1BB | Rank2BB | Rank3BB | Rank4BB | Rank5BB;
        v->mobilityRegion[BLACK][ELEPHANT] = Rank6BB | Rank7BB | Rank8BB | Rank9BB | Rank10BB;
        v->soldierPromotionRank = RANK_6;
        return v;
    }
    Variant* xiangqi_variant() {
        Variant* v = xiangqi_variant_base()->init();
        v->chasingRule = AXF_CHASING;
        return v;
    }
    // Manchu/Yitong chess
    // Asymmetric Xiangqi variant with a super-piece
    // https://en.wikipedia.org/wiki/Manchu_chess
    Variant* manchu_variant() {
        Variant* v = xiangqi_variant_base()->init();
        v->pieceToCharTable = "PN.R.AB..K.C....M.....pn.r.ab..k.c..........";
        v->add_piece(BANNER, 'm');
        v->startFen = "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/9/9/M1BAKAB2 w - - 0 1";
        return v;
    }
    // Supply chess
    // https://en.wikipedia.org/wiki/Xiangqi#Variations
    Variant* supply_variant() {
        Variant* v = xiangqi_variant_base()->init();
        v->variantTemplate = "bughouse";
        v->startFen = "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR[] w - - 0 1";
        v->twoBoards = true;
        v->pieceDrops = true;
        v->dropChecks = false;
        v->dropRegion.set_color(WHITE, v->mobilityRegion[WHITE][ELEPHANT]);
        v->dropRegion.set_color(BLACK, v->mobilityRegion[BLACK][ELEPHANT]);
        v->mobilityRegion[WHITE][FERS] = make_bitboard(SQ_D1, SQ_F1, SQ_E2, SQ_D3, SQ_F3);
        v->mobilityRegion[BLACK][FERS] = make_bitboard(SQ_D8, SQ_F8, SQ_E9, SQ_D10, SQ_F10);
        v->mobilityRegion[WHITE][ELEPHANT] = make_bitboard(SQ_C1, SQ_G1, SQ_A3, SQ_E3, SQ_I3, SQ_C5, SQ_G5);
        v->mobilityRegion[BLACK][ELEPHANT] = make_bitboard(SQ_C6, SQ_G6, SQ_A8, SQ_E8, SQ_I8, SQ_C10, SQ_G10);
        v->mobilityRegion[WHITE][SOLDIER] = Rank6BB | Rank7BB | Rank8BB | Rank9BB | Rank10BB |
            make_bitboard(SQ_A4, SQ_A5, SQ_C4, SQ_C5, SQ_E4, SQ_E5, SQ_G4, SQ_G5, SQ_I4, SQ_I5);
        v->mobilityRegion[BLACK][SOLDIER] = Rank1BB | Rank2BB | Rank3BB | Rank4BB | Rank5BB |
            make_bitboard(SQ_A6, SQ_A7, SQ_C6, SQ_C7, SQ_E6, SQ_E7, SQ_G6, SQ_G7, SQ_I6, SQ_I7);
        return v;
    }
    // Janggi (Korean chess)
    // https://en.wikipedia.org/wiki/Janggi
    // Official tournament rules with bikjang and material counting.
    Variant* janggi_variant() {
        Variant* v = xiangqi_variant_base()->init();
        v->variantTemplate = "janggi";
        v->pieceToCharTable = ".N.R.AB.P..C.........K.n.r.ab.p..c.........k";
        v->remove_piece(FERS);
        v->remove_piece(CANNON);
        v->remove_piece(ELEPHANT);
        v->add_piece(WAZIR, 'a');
        v->add_piece(JANGGI_CANNON, 'c');
        v->add_piece(JANGGI_ELEPHANT, 'b', 'e');
        v->mutuallyHopIllegalTypes = piece_set(JANGGI_CANNON);
        v->startFen = "rnba1abnr/4k4/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/4K4/RNBA1ABNR w - - 0 1";
        v->mobilityRegion[WHITE][WAZIR] = v->mobilityRegion[WHITE][KING];
        v->mobilityRegion[BLACK][WAZIR] = v->mobilityRegion[BLACK][KING];
        v->soldierPromotionRank = RANK_1;
        v->flyingGeneral = false;
        v->bikjangRule = true;
        v->materialCounting = JANGGI_MATERIAL;
        v->diagonalLines = make_bitboard(SQ_D1, SQ_F1, SQ_E2, SQ_D3, SQ_F3,
                                         SQ_D8, SQ_F8, SQ_E9, SQ_D10, SQ_F10);
        v->pass = true;
        v->nFoldValue = VALUE_DRAW;
        v->perpetualCheckIllegal = true;
        return v;
    }
    // Traditional rules of Janggi, where bikjang is a draw
    Variant* janggi_traditional_variant() {
        Variant* v = janggi_variant()->init();
        v->bikjangRule = true;
        v->materialCounting = NO_MATERIAL_COUNTING;
        v->nnueAlias = "janggi";
        return v;
    }
    // Modern rules of Janggi, where bikjang is not considered, but material counting is.
    // The repetition rules are also adjusted for better compatibility with Kakao Janggi.
    Variant* janggi_modern_variant() {
        Variant* v = janggi_variant()->init();
        v->bikjangRule = false;
        v->materialCounting = JANGGI_MATERIAL;
        v->moveRepetitionIllegal = true;
        v->nFoldRule = 4; // avoid nFold being triggered before move repetition
        v->nMoveRule = 100; // avoid adjudication before reaching 200 half-moves
        v->nnueAlias = "janggi";
        return v;
    }
    // Casual rules of Janggi, where bikjang and material counting are not considered
    Variant* janggi_casual_variant() {
        Variant* v = janggi_variant()->init();
        v->bikjangRule = false;
        v->materialCounting = NO_MATERIAL_COUNTING;
        v->nnueAlias = "janggi";
        return v;
    }
#endif

} // namespace


/// VariantMap::init() is called at startup to initialize all predefined variants

void VariantMap::init() {
    // Add to UCI_Variant option
    add("chess", chess_variant());
    add("normal", chess_variant());
    add("fischerandom", chess960_variant());
    add("nocastle", nocastle_variant());
    add("armageddon", armageddon_variant());
    add("torpedo", torpedo_variant());
    add("spell-chess", spell_chess_variant());
    add("berolina", berolina_variant());
    add("pawnsideways", pawnsideways_variant());
    add("pawnback", pawnback_variant());
    add("legan", legan_variant());
    add("balancedalternation", balanced_alternation_variant());
    add("fairy", fairy_variant()); // fairy variant used for endgame code initialization
    add("makruk", makruk_variant());
    add("makpong", makpong_variant());
    add("cambodian", cambodian_variant());
    add("karouk", karouk_variant());
    add("asean", asean_variant());
    add("ai-wok", aiwok_variant());
    add("shatranj", shatranj_variant());
    add("chaturanga", chaturanga_variant());
    add("amazon", amazon_variant());
    add("nightrider", nightrider_variant());
    add("grasshopper", grasshopper_variant());
    add("hoppelpoppel", hoppelpoppel_variant());
    add("newzealand", newzealand_variant());
    add("kingofthehill", kingofthehill_variant());
    add("racingkings", racingkings_variant());
    add("knightmate", knightmate_variant());
    add("misere", misere_variant());
    add("losers", losers_variant());
    add("giveaway", giveaway_variant());
    add("antichess", antichess_variant());
    add("suicide", suicide_variant());
    add("codrus", codrus_variant());
    add("extinction", extinction_variant());
    add("kinglet", kinglet_variant());
    add("threekings", threekings_variant());
    add("horde", horde_variant());
    add("petrified", petrified_variant());
    add("nocheckatomic", nocheckatomic_variant());
    add("atomic", atomic_variant());
    add("atomar", atomar_variant());
    add("isolation", isolation_variant());
    add("isolation7x7", isolation7x7_variant());
    add("snailtrail", snailtrail_variant());
    add("benedictmorph", benedictmorph_variant());
    add("recycle", recycle_variant());
    add("antiandernach", antiandernach_variant());
    add("andernach", andernach_variant());
    add("superandernach", superandernach_variant());
    add("duck", duck_variant());
    add("3check", threecheck_variant());
    add("5check", fivecheck_variant());
    add("crazyhouse", crazyhouse_variant());
    add("loop", loop_variant());
    add("chessgi", chessgi_variant());
    add("hostage", hostage_variant());
    add("bughouse", bughouse_variant());
    add("koedem", koedem_variant());
    add("pocketknight", pocketknight_variant());
    add("placement", placement_variant());
    add("sittuyin", sittuyin_variant());
    add("seirawan", seirawan_variant());
    add("shouse", shouse_variant());
    add("dragon", dragon_variant());
    add("minishogi", minishogi_variant());
    add("mini", minishogi_variant());
    add("kyotoshogi", kyotoshogi_variant());
    add("micro", microshogi_variant());
    add("dobutsu", dobutsu_variant());
    add("gorogoro", gorogoroshogi_variant());
    add("judkins", judkinsshogi_variant());
    add("torishogi", torishogi_variant());
    add("euroshogi", euroshogi_variant());
    add("losalamos", losalamos_variant());
    add("gardner", gardner_variant());
    add("almost", almost_variant());
    add("sortofalmost", sortofalmost_variant());
    add("chigorin", chigorin_variant());
    add("perfect", perfect_variant());
    add("spartan", spartan_variant());
    add("shatar", shatar_variant());
    add("coregal", coregal_variant());
    add("clobber", clobber_variant());
    add("breakthrough", breakthrough_variant());
    add("ataxx", ataxx_variant());
    add("flipersi", flipersi_variant());
    add("flipello", flipello_variant());
    add("minixiangqi", minixiangqi_variant());
#ifdef LARGEBOARDS
    add("musketeer", musketeer_variant());
    add("shogi", shogi_variant());
    add("checkshogi", checkshogi_variant());
    add("shoshogi", shoshogi_variant());
    add("yarishogi", yarishogi_variant());
    add("okisakishogi", okisakishogi_variant());
    add("capablanca", capablanca_variant());
    add("capahouse", capahouse_variant());
    add("caparandom", caparandom_variant());
    add("gothic", gothic_variant());
    add("janus", janus_variant());
    add("modern", modern_variant());
    add("chancellor", chancellor_variant());
    add("embassy", embassy_variant());
    add("centaur", centaur_variant());
    add("gustav3", gustav3_variant());
    add("jesonmor", jesonmor_variant());
    add("courier", courier_variant());
    add("grand", grand_variant());
    add("opulent", opulent_variant());
    add("tencubed", tencubed_variant());
    add("omicron", omicron_variant());
#ifdef VERY_LARGE_BOARDS
    add("omega", omega_variant());
#endif
    add("troitzky", troitzky_variant());
    add("wolf", wolf_variant());
    add("shako", shako_variant());
    add("clobber10", clobber10_variant());
    add("flipello10", flipello10_variant());
    add("amazons", amazons_variant());
    add("xiangqi", xiangqi_variant());
    add("manchu", manchu_variant());
    add("supply", supply_variant());
    add("janggi", janggi_variant());
    add("janggitraditional", janggi_traditional_variant());
    add("janggimodern", janggi_modern_variant());
    add("janggicasual", janggi_casual_variant());
#endif
}


// Pre-calculate derived properties
Variant* Variant::conclude() {
    concluded = true;

    rebuild_piece_symbol_maps();

    std::vector<std::pair<int, int>> blastOffsets;
    if (blastPattern.empty())
    {
        if (blastOrthogonals)
            for (const auto& offset : {std::pair<int, int>{1, 0}, {0, 1}, {-1, 0}, {0, -1}})
                blastOffsets.push_back(offset);
        if (blastDiagonals)
            for (const auto& offset : {std::pair<int, int>{1, 1}, {1, -1}, {-1, 1}, {-1, -1}})
                blastOffsets.push_back(offset);
        blastPatternCenter = blastCenter;
    }
    else
    {
        bool valid = parse_blast_pattern(blastPattern, blastOffsets, blastPatternCenter);
        assert(valid);
        (void)valid;
    }
    blastPatternHasNonCenter = !blastOffsets.empty();
    std::fill(std::begin(blastPatternMask), std::end(blastPatternMask), Bitboard(0));
    for (Square s = SQ_A1; s < SQUARE_NB; ++s)
        for (const auto& [dr, df] : blastOffsets)
        {
            int r = int(rank_of(s)) + dr;
            int f = int(file_of(s)) + df;
            if (r < 0 || r > int(maxRank) || f < 0 || f > int(maxFile))
                continue;
            blastPatternMask[s] |= Bitboard(1) << make_square(File(f), Rank(r));
        }

    // Backward compatibility: legacy extinctionPseudoRoyal used extinction
    // piece fields to define pseudo-royal behavior.
    if (extinctionPseudoRoyal && !pseudoRoyalTypes)
    {
        pseudoRoyalTypes = extinctionPieceTypes.global_value();
        pseudoRoyalCount = extinctionPieceCount.global_value() + 1;
    }

    twoStepPieceTypes = NO_PIECE_SET;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
    {
        uint64_t mask = twoStepMoves[pt].relative;
        twoStepMoves[pt].conclude();
        if (mask)
        {
            twoStepPieceTypes |= piece_set(pt);
        }
    }

    // Hook direction pairs are White-relative like two-step pairs; Black
    // gets the 180-degree point reflection. Ranges are
    // direction-independent and shared by both colors.
    hookPieceTypes = NO_PIECE_SET;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
    {
        uint64_t mask = hookMoves[pt].directions.relative;
        if (mask)
        {
            hookPieceTypes |= piece_set(pt);
        }
        hookMoves[pt].directions.conclude();
    }

    // Compatibility shim: legacy mutuallyImmuneTypes means same-type captures are forbidden.
    for (PieceSet ps = mutuallyImmuneTypes; ps; )
    {
        PieceType pt = pop_lsb(ps);
        captureForbidden[pt] |= pt;
        for (Color c : { WHITE, BLACK })
            captureForbiddenByColor[c][pt] |= pt;
    }
    captureForbiddenToKing = NO_PIECE_SET;
    for (Color c : { WHITE, BLACK })
        captureForbiddenToKingByColor[c] = NO_PIECE_SET;
    for (PieceSet ps = pieceTypes; ps; )
    {
        PieceType pt = pop_lsb(ps);
        if (captureForbidden[pt] & KING)
            captureForbiddenToKing |= pt;
        for (Color c : { WHITE, BLACK })
            if (captureForbiddenByColor[c][pt] & KING)
                captureForbiddenToKingByColor[c] |= pt;
    }
    hasCaptureRestrictions = false;
    for (PieceSet ps = pieceTypes; ps && !hasCaptureRestrictions; )
    {
        PieceType pt = pop_lsb(ps);
        hasCaptureRestrictions = captureForbidden[pt]
                              || captureForbiddenByColor[WHITE][pt]
                              || captureForbiddenByColor[BLACK][pt];
    }

    // Enforce consistency to allow runtime optimizations
    if (!doubleStep)
    {
        doubleStepRegion.set_color(WHITE, PieceTypeBitboardGroup(Bitboard(0)));
        doubleStepRegion.set_color(BLACK, PieceTypeBitboardGroup(Bitboard(0)));
    }
    if (!doubleStepRegion[WHITE] && !doubleStepRegion[BLACK])
        doubleStep = false;

    // Determine optimizations
    bool restrictedMobility = false;
    for (PieceSet ps = pieceTypes; !restrictedMobility && ps;)
    {
        PieceType pt = pop_lsb(ps);
        if (mobilityRegion[WHITE][pt] || mobilityRegion[BLACK][pt])
          restrictedMobility = true;
    }
    fastAttacks =  !(pieceTypes & ~(CHESS_PIECES | COMMON_FAIRY_PIECES))
                  && kingType == KING
                  && !restrictedMobility
                  && !cambodianMoves
                  && !diagonalLines;
    fastAttacks2 =  !(pieceTypes & ~(SHOGI_PIECES | COMMON_STEP_PIECES))
                  && kingType == KING
                  && !restrictedMobility
                  && !cambodianMoves
                  && !diagonalLines;

    hasMoveMorph = false;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB && !hasMoveMorph; ++pt)
        hasMoveMorph = moveMorphPieceType[pt] != NO_PIECE_TYPE;

    bool hasPulling = false;
    for (PieceSet ps = pieceTypes; ps && !hasPulling; )
        hasPulling = pullingStrength[pop_lsb(ps)] > 0;

    hasPushing = false;
    for (PieceSet ps = pieceTypes; ps && !hasPushing; )
        hasPushing = pushingStrength[pop_lsb(ps)] > 0;

    auto hasSelfCapture = [this](Color c) {
        if (selfCaptureTypes.has_override(c))
            return selfCaptureTypes.get(c) != NO_PIECE_SET;
        if (selfCapture.has_override(c))
            return selfCapture.get(c);
        if (selfCaptureTypes.global_value() != NO_PIECE_SET)
            return selfCaptureTypes.get(c) != NO_PIECE_SET;
        return selfCapture.get(c);
    };

    simpleSimulationBase = !trapRegion
                         && pieceToCharTable == "-"
                         && pieceTypes == CHESS_PIECES
                         && !blastPassiveTypes
                         && !blastPromotion
                         && !surroundCaptureOpposite
                         && !surroundCaptureIntervene
                         && !surroundCaptureEdge
                         && !removeConnectN
                         && !crushTurns
                         && !petrifyOnCaptureTypes
                         && !(surroundClaimPiece != NO_PIECE_TYPE && surroundClaimRegion)
                         && libertyCapture == LibertyAction::NONE
                         && libertySelfCapture == LibertyAction::NONE
                         && !potions
                         && !gating
                         && !commitGates
                         && wallingRule == NO_WALLING
                         && !hasPushing
                         && !adjacentSwapMoveTypes
                         && !blastOnMove
                         && !blastOnSelfDestruct
                         && !captureMorph
                         && !hasMoveMorph
                         && !deathOnCaptureTypes
                         && !changingColorPieceTypes
                         && !freezePieceTypes
                         && !freezeImmunePieceTypes
                         && !flipEnclosedPieces
                         && gravity == NO_GRAVITY
                         && !blastImmuneTypes;

    simpleLegality = checking == CheckingRule::ALLOWED
                   && fastAttacks
                  && pieceTypes == CHESS_PIECES
                  && pseudoRoyalTypes == NO_PIECE_SET
                  && antiRoyalTypes == NO_PIECE_SET
                  && !flyingGeneral
                  && !diagonalGeneral
                  && !makpongRule
                  && !royalPieceNoThroughCheck
                  && !trapRegion
                  && !blastOnCapture
                  && !blastOnMove
                  && !blastOnSelfDestruct
                  && !blastOnSameTypeCapture
                  && !blastPassiveTypes
                  && !blastPromotion
                  && !surroundCaptureOpposite
                  && !surroundCaptureIntervene
                  && !surroundCaptureEdge
                  && !removeConnectN
                  && !crushTurns
                  && !petrifyOnCaptureTypes
                  && !hasCaptureRestrictions
                  && !piecePromotionOnCapture
                  && !changingColorPieceTypes
                  && changingColorTrigger == ColorChangeTrigger::NEVER
                  && !deathOnCaptureTypes
                  && !selfDestructTypes
                  && gravity == NO_GRAVITY
                  && !edgeInsertTypes
                  && !cloneMoveTypes
                  && !rifleCapture
                  && !selfCapture.get(WHITE)
                  && !selfCapture.get(BLACK)
                  && selfCaptureTypes.get(WHITE) == NO_PIECE_SET
                  && selfCaptureTypes.get(BLACK) == NO_PIECE_SET
                  && captureType == MOVE_OUT
                  && !immobilityIllegal
                  && !forcedJumpContinuation
                  && !multimoveOffset
                  && multimoves.empty()
                  && !progressiveMultimove
                  && !autoMoveTypes
                  && libertyCapture == LibertyAction::NONE
                  && libertySelfCapture == LibertyAction::NONE
                  && !potions
                  && wallingRule == NO_WALLING
                  && !hasPushing
                  && !hasPulling
                  && !adjacentSwapMoveTypes
                  && !laserGame
                  && !captureMorph
                  && !hasMoveMorph
                  && !prisonPawnPromotion
                  && !freezePieceTypes
                  && !flipEnclosedPieces
                  && !surroundClaimRegion
                  && !commitGates
                  && !flagMove
                  && !flagRegion[WHITE]
                  && !flagRegion[BLACK]
                   && !mandatoryPromotionRegion[WHITE]
                   && !mandatoryPromotionRegion[BLACK]
                   && !pieceDrops;

    // Forced-jump continuations: the do_move cache is pseudo-legal. It is
    // exact unless a legality filter can discriminate same-origin jumps
    // (royal safety/evasion/pins, pseudo-/anti-royals, hop/capture bans,
    // repetitions, immobility). Without royals there are no check squares,
    // so checking=false alone cannot discriminate. When extending move
    // legality with a per-destination filter, extend this gate or
    // continuations lock up.
    {
        bool royalPossible = bool(pieceTypes & piece_set(KING))
                          || (kingType != NO_PIECE_TYPE && bool(pieceTypes & piece_set(kingType)))
                          || bool(pseudoRoyalTypes) || bool(antiRoyalTypes) || flagPieceSafe;
        bool anyCaptureForbidden = false;
        for (PieceType pt = PAWN; pt < PIECE_TYPE_NB && !anyCaptureForbidden; ++pt)
            anyCaptureForbidden = bool(captureForbidden[pt]
                                    || captureForbiddenByColor[WHITE][pt]
                                    || captureForbiddenByColor[BLACK][pt]);
        jumpContinuationsNeedLegality = forcedJumpContinuation && !allowChecks
                                     && (royalPossible || bool(mutuallyHopIllegalTypes)
                                         || samePlayerBoardRepetitionIllegalAtN > 0
                                         || anyCaptureForbidden
                                         || immobilityIllegal);
    }

    // Initialize calculated NNUE properties
    nnueKing =  pieceTypes & KING ? KING
              : extinctionPieceCount.global_value() == 0 && (extinctionPieceTypes.global_value() & COMMONER) ? COMMONER
              : NO_PIECE_TYPE;
    // The nnueKing has to present exactly once and must not change in count
    if (nnueKing != NO_PIECE_TYPE)
    {
        // If the nnueKing is involved in promotion, count might change
        if (   ((promotionPawnTypes[WHITE] | promotionPawnTypes[BLACK]) & nnueKing)
            || ((promotionPieceTypes[WHITE] | promotionPieceTypes[BLACK]) & nnueKing)
            || std::find(std::begin(promotedPieceType), std::end(promotedPieceType), nnueKing) != std::end(promotedPieceType))
            nnueKing = NO_PIECE_TYPE;
    }
    if (nnueKing != NO_PIECE_TYPE)
    {
        std::string fenBoard = startFen.substr(0, startFen.find(' '));
        // Switch NNUE from KA to A if there is no unique piece
        if (   std::count(fenBoard.begin(), fenBoard.end(), pieceToChar[make_piece(WHITE, nnueKing)]) != 1
            || std::count(fenBoard.begin(), fenBoard.end(), pieceToChar[make_piece(BLACK, nnueKing)]) != 1)
            nnueKing = NO_PIECE_TYPE;
    }
    int nnueSquares = (maxRank + 1) * (maxFile + 1);
    nnueUsePockets = (pieceDrops && (captureType == HAND || (!(mustDrop[WHITE] || mustDrop[BLACK]) && pieceTypes.count() != 1))) || seirawanGating;
    int nnuePockets = nnueUsePockets ? 2 * int(maxFile + 1) : 0;
    int nnueNonDropPieceIndices = (2 * pieceTypes.count() - (nnueKing != NO_PIECE_TYPE)) * nnueSquares;
    int nnuePieceIndices = nnueNonDropPieceIndices + 2 * (pieceTypes.count() - (nnueKing != NO_PIECE_TYPE)) * nnuePockets;
    bool nnueHasWalls = wallingRule != NO_WALLING
                     || petrifyOnCaptureTypes != NO_PIECE_SET
                     || crushTurns > 0
                     || holeRule != NO_HOLE
                     || startFen.find('*') != std::string::npos
                     || startFen.find('_') != std::string::npos;
    nnueWallIndexBase = nnueHasWalls ? nnuePieceIndices : -1;
    if (nnueHasWalls)
        nnuePieceIndices += nnueSquares;
    nnuePointsScorePlanes = pointsCounting ? 2 * POINTS_SCORE_BITS : 0;
    nnuePointsCheckPlanes = checkCounting ? 2 * CHECKS_BITS : 0;
    nnuePointsIndexBase = (nnuePointsScorePlanes || nnuePointsCheckPlanes) ? nnuePieceIndices : -1;
    nnuePieceIndices += nnuePointsScorePlanes + nnuePointsCheckPlanes;
    nnuePotionZoneIndexBase = potions ? nnuePieceIndices : -1;
    if (potions)
        nnuePieceIndices += COLOR_NB * POTION_TYPE_NB * nnueSquares;
    nnuePotionCooldownIndexBase = potions ? nnuePieceIndices : -1;
    if (potions)
        nnuePieceIndices += COLOR_NB * POTION_TYPE_NB * POTION_COOLDOWN_BITS;
    int i = 0;
    for (PieceSet ps = pieceTypes; ps;)
    {
        // Make sure that the nnueKing type gets the last index, since the NNUE architecture relies on that
        PieceType pt = lsb(ps != piece_set(nnueKing) ? ps & ~piece_set(nnueKing) : ps);
        ps ^= pt;
        assert(pt != nnueKing || !ps);

        for (Color c : { WHITE, BLACK})
        {
            pieceSquareIndex[c][make_piece(c, pt)] = 2 * i * nnueSquares;
            pieceSquareIndex[c][make_piece(~c, pt)] = (2 * i + (pt != nnueKing)) * nnueSquares;
            pieceHandIndex[c][make_piece(c, pt)] = 2 * i * nnuePockets + nnueNonDropPieceIndices;
            pieceHandIndex[c][make_piece(~c, pt)] = (2 * i + 1) * nnuePockets + nnueNonDropPieceIndices;
        }
        i++;
    }

    // Map king squares to enumeration of actually available squares.
    // E.g., for xiangqi map from 0-89 to 0-8.
    // Variants might be initialized before bitboards, so do not rely on precomputed bitboards (like SquareBB).
    // Furthermore conclude() might be called on invalid configuration during validation,
    // therefore skip proper initialization in case of invalid board size.
    int nnueKingSquare = 0;
    if (nnueKing && nnueSquares <= SQUARE_NB)
        for (Square s = SQ_A1; s < nnueSquares; ++s)
        {
            Square bitboardSquare = Square(s + s / (maxFile + 1) * (FILE_MAX - maxFile));
            if (   !mobilityRegion[WHITE][nnueKing] || !mobilityRegion[BLACK][nnueKing]
                || (mobilityRegion[WHITE][nnueKing] & make_bitboard(bitboardSquare))
                || (mobilityRegion[BLACK][nnueKing] & make_bitboard(relative_square(BLACK, bitboardSquare, maxRank))))
            {
                kingSquareIndex[s] = nnueKingSquare++ * nnuePieceIndices;
            }
        }
    else
        kingSquareIndex[SQ_A1] = nnueKingSquare++ * nnuePieceIndices;
    nnueDimensions = nnueKingSquare * nnuePieceIndices;

    // Determine maximum piece count
    std::istringstream ss(startFen);
    ss >> std::noskipws;
    unsigned char token;
    nnueMaxPieces = 0;
    while ((ss >> token) && !isspace(token))
    {
        if (pieceToChar.find(token) != std::string::npos || pieceToCharSynonyms.find(token) != std::string::npos)
            nnueMaxPieces++;
    }
    if (twoBoards)
        nnueMaxPieces *= 2;

    // For endgame evaluation to be applicable, no special win rules must apply.
    // Furthermore, rules significantly changing game mechanics also invalidate it.
    const auto standardChessEndgameRules = [&]() {
        const auto allNoPiece = [](const auto& values) {
            return std::all_of(std::begin(values), std::end(values),
                               [](auto value) { return value == NO_PIECE_TYPE; });
        };
        return maxFile == FILE_H
            && maxRank == RANK_8
            && !hexBoard
            && !cylindrical
            && !toroidal
            && !twoBoards
            && !pieceDrops
            && !freeDrops
            && !mustDrop.get(WHITE)
            && !mustDrop.get(BLACK)
            && captureType == MOVE_OUT
            && !restrictedMobility
            && !stackingPieceTypes
            && !stackedPieceTypes
            && checking == CheckingRule::ALLOWED
            && wallingRule == NO_WALLING
            && !potions
            && !rifleCapture
            && !hasPushing
            && !hasPulling
            && !adjacentSwapMoveTypes
            && !freezePieceTypes
            && !freezeImmunePieceTypes
            && !pointsCounting
            && twoStepPieceTypes == NO_PIECE_SET
            && hookPieceTypes == NO_PIECE_SET
            && !connectGroup
            && kingType == KING
            && extinctionValue.get(WHITE) == VALUE_NONE
            && extinctionValue.get(BLACK) == VALUE_NONE
            && checkmateValue.get(WHITE) == -VALUE_MATE
            && checkmateValue.get(BLACK) == -VALUE_MATE
            && stalemateValue.get(WHITE) == VALUE_DRAW
            && stalemateValue.get(BLACK) == VALUE_DRAW
            && !materialCounting
            && !flagRegion.get(WHITE)
            && !flagRegion.get(BLACK)
            && !flagMove
            && !flagPieceBlockedWin
            && !flagPieceSafe
            && !mustCapture.get(WHITE)
            && !mustCapture.get(BLACK)
            && !mustCaptureEnPassant.get(WHITE)
            && !mustCaptureEnPassant.get(BLACK)
            && !checkCounting
            && !makpongRule
            && !connectN
            && !connectNForfeit
            && !connectNxN
            && !collinearN
            && !blastOnCapture
            && !blastOnMove
            && !blastOnSelfDestruct
            && !blastPassiveTypes
            && !blastPromotion
            && !blastImmuneTypes
            && !mutuallyImmuneTypes
            && !petrifyOnCaptureTypes
            && !crushTurns
            && !deathOnCaptureTypes
            && !captureMorph
            && !hasMoveMorph
            && !changingColorPieceTypes
            && changingColorTrigger == ColorChangeTrigger::NEVER
            && !selfDestructTypes
            && !cloneMoveTypes
            && !surroundCaptureOpposite
            && !surroundCaptureIntervene
            && !surroundCaptureEdge
            && !trapRegion
            && trapProtection == TrapProtection::NONE
            && !surroundClaimRegion
            && surroundClaimPiece == NO_PIECE_TYPE
            && !surroundClaimExtraTurn
            && !gating
            && !seirawanGating
            && !commitGates
            && holeRule == NO_HOLE
            && gravity == NO_GRAVITY
            && !flipEnclosedPieces
            && !flyingGeneral
            && !diagonalGeneral
            && !cambodianMoves
            && !immobilityIllegal
            && !forcedJumpContinuation
            && !laserGame
            && !orientedPieceTypes
            && !rotateAfterMove
            && !multimoveOffset
            && multimoves.empty()
            && !progressiveMultimove
            && !autoMoveTypes
            && !edgeInsertTypes
            && !pass.get(WHITE)
            && !pass.get(BLACK)
            && !passOnStalemate.get(WHITE)
            && !passOnStalemate.get(BLACK)
            && castlingWins == NO_CASTLING
            && !hasSelfCapture(WHITE)
            && !hasSelfCapture(BLACK)
            && !hasCaptureRestrictions
            && mutuallyHopIllegalTypes == NO_PIECE_SET
            && !sittuyinPromotion
            && !promotionSteal
            && !promotionDeclineRule
            && !piecePromotionOnCapture
            && !pieceDemotion
            && !captureDemotion
            && !promotionRequireInHand
            && !promotionConsumeInHand
            && allNoPiece(promotedPieceType)
            && allNoPiece(firstMovePieceType)
            && !firstMoveLoseOnCheck
            && !bareKingRule
            && nFoldValue.get(WHITE) == VALUE_DRAW
            && nFoldValue.get(BLACK) == VALUE_DRAW
            && !nFoldValueAbsolute
            && !nMoveHardLimitRule
            && !perpetualCheckIllegal
            && !moveRepetitionIllegal
            && !samePlayerBoardRepetitionIllegalAtN
            && chasingRule == NO_CHASING
            && !stalematePieceCount
            && !shatarMateRule
            && !bikjangRule
            && !dupleCheck
            && nonRoyalDrawThreshold == 0
            && pseudoRoyalTypes == NO_PIECE_SET
            && antiRoyalTypes == NO_PIECE_SET;
    };
    endgameEval =  endgameEval != EG_EVAL_CHESS
                 || (endgameEval == EG_EVAL_CHESS && standardChessEndgameRules())
                 ? endgameEval : NO_EG_EVAL;

    for (Color c : {WHITE, BLACK})
        standardLazyEvaluation[c] = maxFile == FILE_H
                                 && maxRank == RANK_8
                                 && pieceTypes == CHESS_PIECES
                                 && endgameEval == EG_EVAL_CHESS
                                 && extinctionValue[c] == VALUE_NONE
                                 && extinctionValue[~c] == VALUE_NONE
                                 && pseudoRoyalTypes == NO_PIECE_SET
                                 && antiRoyalTypes == NO_PIECE_SET
                                 && !twoBoards
                                 && !pieceDrops
                                 && captureType == MOVE_OUT
                                 && !gating
                                 && !potions
                                 && !mustCapture[c]
                                 && !checkCounting
                                 && !pointsCounting
                                 && !connectN
                                 && !connectNxN
                                 && !collinearN
                                 && !connectGroup
                                 && !flagMove
                                 && !blastOnCapture
                                 && !blastOnMove
                                 && !blastOnSelfDestruct
                                 && !hasSelfCapture(c)
                                 && !rifleCapture
                                 && !hasPushing
                                 && !hasPulling
                                 && !adjacentSwapMoveTypes
                                 && !captureMorph
                                 && !piecePromotionOnCapture
                                 && !pieceDemotion
                                 && !(wallingRule != NO_WALLING && (wallingSide[WHITE] || wallingSide[BLACK]))
                                 && !crushTurns
                                 && !cylindrical
                                 && !toroidal
                                 && !hexBoard
                                 && !immobilityIllegal
                                 && !freezePieceTypes
                                 && !trapRegion
                                 && !flipEnclosedPieces
                                 && !makpongRule
                                 && twoStepPieceTypes == NO_PIECE_SET
                                 && hookPieceTypes == NO_PIECE_SET;

    shogiStylePromotions = false;
    for (PieceType current: promotedPieceType)
        if (current != NO_PIECE_TYPE)
        {
            shogiStylePromotions = true;
            break;
        }

    connectDirections.clear();
    if (connectHorizontal)
    {
        connectDirections.push_back(EAST);
    }
    if (connectVertical)
    {
        connectDirections.push_back(NORTH);
    }
    if (connectDiagonal)
    {
        if (connectNorthEast)
            connectDirections.push_back(NORTH_EAST);
        if (connectSouthEast)
            connectDirections.push_back(SOUTH_EAST);
    }

    connectLines.clear();
    if (connect3D && connectN == 3 && (int(maxFile) + 1) == 3 && (int(maxRank) + 1) == 9)
    {
        connectLines = generate_nd_ttt_lines({3, 3, 3}, 3, [&](const std::vector<int>& p) {
            return make_square(File(p[0]), Rank(p[1] + 3 * p[2]));
        });
    }
    else if (connect3D && connectN == 4 && (int(maxFile) + 1) == 8 && (int(maxRank) + 1) == 8)
    {
        connectLines = generate_nd_ttt_lines({4, 4, 4}, 4, [&](const std::vector<int>& p) {
            return make_square(File(p[0] + 4 * (p[2] % 2)), Rank(p[1] + 4 * (p[2] / 2)));
        });
    }
    else if (connect4D && connectN >= 3 && (int(maxFile) + 1) == connectN * connectN && (int(maxRank) + 1) == connectN * connectN)
    {
        connectLines = generate_nd_ttt_lines({connectN, connectN, connectN, connectN}, connectN, [&](const std::vector<int>& p) {
            return make_square(File(p[0] + connectN * p[1]), Rank(p[2] + connectN * p[3]));
        });
    }

    // If not a connect variant, set connectPieceTypesTrimmed to no pieces.
    // connectPieceTypesTrimmed is separated so that connectPieceTypes is left unchanged for inheritance.
    if ( !(connectRegion1[WHITE] || connectRegion1[BLACK] || connectRegion2[WHITE] || connectRegion2[BLACK]
        || connectRegion3[WHITE] || connectRegion3[BLACK]
        || connectN || connectNForfeit || connectNxN || collinearN || connectGroup) )
    {
          connectPieceTypesTrimmed = NO_PIECE_SET;
    }
    //Otherwise optimize to pieces actually in the game.
    else
    {
        connectPieceTypesTrimmed = connectPieceTypes & pieceTypes;
    };

    for (Color c : {WHITE, BLACK})
    {
        connectPieceGoalTypes[c].clear();
        std::stringstream goalStream(connectPieceGoal[c]);
        std::string goalToken;
        while (goalStream >> goalToken)
        {
            PieceType pt = piece_type_from_symbol(goalToken);
            if (pt == NO_PIECE_TYPE)
            {
                connectPieceGoalTypes[c].clear();
                break;
            }
            connectPieceGoalTypes[c].push_back(pt);
        }
    }

    hasConnectionAdjudication = connectN != 0
                              || connectNForfeit != 0
                              || connectNxN != 0
                              || collinearN != 0
                              || connectGroup != 0
                              || connectRegion1[WHITE] || connectRegion2[WHITE] || connectRegion3[WHITE]
                              || connectRegion1[BLACK] || connectRegion2[BLACK] || connectRegion3[BLACK]
                              || !connectPieceGoalTypes[WHITE].empty()
                              || !connectPieceGoalTypes[BLACK].empty();

    // The opponent's connection can only change on our move by adding, moving,
    // or converting opponent pieces (push/pull/swap/gravity, borrowed drops,
    // blast promotion, type-shared goals, color changes), or via
    // count-derived goals, where even removals complete. Otherwise only the
    // mover's side is adjudicated.
    // Deliberately excluded, verified safe for fixed goals: flipping converts
    // opponent pieces to our color only (never the reverse); clone and
    // stack/unstack place own-colored pieces; potions affect zones, cooldowns,
    // and own-colored gating pieces; gating, inserts, and paired drops use the
    // mover's drop color; castling moves own pieces; captures, blasts, traps,
    // and walling only remove or neutralize pieces, which cannot complete a
    // fixed-size line.
    bool opponentConnectionMovable = hasPushing;
    for (PieceSet ps = pieceTypes; ps && !opponentConnectionMovable; )
        opponentConnectionMovable = pullingStrength[pop_lsb(ps)] > 0;
    connectionMoverOnly = connectN != -1 && connectNForfeit != -1 && connectNxN != -1
                       && collinearN != -1 && connectGroup != -1
                       && !opponentConnectionMovable
                       && adjacentSwapMoveTypes == NO_PIECE_SET
                       && gravity == NO_GRAVITY
                       && !borrowOpponentDropsWhenEmpty
                       && !blastPromotion
                       && !connectGoalByType
                       && changingColorTrigger == ColorChangeTrigger::NEVER;

    // Absolute n-fold values interpret nFoldValue from White's point of view
    // rather than from the side to move (mirroring Black as -WHITE).
    // conclude() runs for built-in variants too, so e.g. minishogi folds
    // the same way as INI variants.
    if (nFoldValueAbsolute)
    {
        if (!nFoldValue.byColorSet[WHITE])
        {
            nFoldValue.byColor[WHITE] = nFoldValue.byColorSet[BLACK]
                                      ? -nFoldValue.byColor[BLACK]
                                      : nFoldValue.global;
            nFoldValue.byColorSet[WHITE] = true;
        }
        if (!nFoldValue.byColorSet[BLACK])
        {
            nFoldValue.byColor[BLACK] = -nFoldValue.byColor[WHITE];
            nFoldValue.byColorSet[BLACK] = true;
        }
    }

    const bool alwaysUnreliableSee = pointsCounting
                                  || pointsGoal > 0
                                  || captureDemotion
                                  || crushTurns > 0
                                  || extinctionSimulValue != VALUE_NONE
                                  || connectN != 0
                                  || connectNForfeit != 0
                                  || connectNxN != 0
                                  || collinearN != 0
                                  || connectGroup != 0
                                  || connectRegion1[WHITE] || connectRegion2[WHITE] || connectRegion3[WHITE]
                                  || connectRegion1[BLACK] || connectRegion2[BLACK] || connectRegion3[BLACK]
                                  || !connectPieceGoalTypes[WHITE].empty()
                                  || !connectPieceGoalTypes[BLACK].empty();
    const bool moveSensitiveSee = freezePieceTypes
                               || trapRegion
                               || twoStepPieceTypes
                               || hookPieceTypes
                               || extinctionValue[WHITE] != VALUE_NONE
                               || extinctionValue[BLACK] != VALUE_NONE
                               || flagRegion[WHITE] || flagRegion[BLACK]
                               || castlingWins;
    // Two-leg captures (twoStepMoves/hookMoves) defeat single-victim SEE:
    // they force move-sensitive pruning so search consults the per-move check.
    seePruningPolicy = alwaysUnreliableSee ? SeePruningPolicy::ALWAYS_UNRELIABLE
                     : moveSensitiveSee    ? SeePruningPolicy::MOVE_SENSITIVE
                                           : SeePruningPolicy::RELIABLE;

    auto count_pieces = [](PieceSet ps) {
        size_t n = 0;
        while (ps)
        {
            pop_lsb(ps);
            ++n;
        }
        return n;
    };
    auto count_squares = [](Bitboard b) {
        size_t n = 0;
        while (b)
        {
            pop_lsb(b);
            ++n;
        }
        return n;
    };

    Bitboard filesBb = 0;
    for (File f = FILE_A; f <= maxFile; ++f)
        filesBb |= file_bb(f);
    Bitboard ranksBb = 0;
    for (Rank r = RANK_1; r <= maxRank; ++r)
        ranksBb |= rank_bb(r);
    const Bitboard boardBb = filesBb & ranksBb;

    bool hasHostageExchange = false;
    size_t totalDropForms = 0;
    for (PieceSet ps = pieceTypes; ps; )
    {
        PieceType pt = pop_lsb(ps);
        if (captureType == PRISON && hostageExchange[pt] != NO_PIECE_SET)
            hasHostageExchange = true;
        if (pieceDrops)
        {
            PieceSet forms = dropPieceTypes[pt];
            if (!forms)
            {
                forms = piece_set(pt);
                if (dropPromoted && promotedPieceType[pt] != NO_PIECE_TYPE)
                    forms |= piece_set(promotedPieceType[pt]);
            }
            totalDropForms += count_pieces(forms);
        }
    }
    const size_t boardArea = size_t(maxFile + 1) * size_t(maxRank + 1);
    const bool multiplicativeWalling = (wallingRule == DUCK || wallingRule == ARROW
                                        || wallingRule == EDGE || wallingRule == STATIC)
                                    && !wallOrMove;
    const bool multiEmitterLaser = laserGame && !laserAutoFire
                                && emitterPieceType != NO_PIECE_TYPE
                                && laserFireAnyRotation && laserFireSelectedEmitter;

    auto promotion_result_zone_for = [&](Color c, PieceType pt) -> Bitboard {
        const auto& region = promotionRegion.get(c);
        const char pieceChar = pieceToChar[pt];
        return region.hasExplicitPiece(pieceChar) ? region.explicitBoardOfPiece(pieceChar)
                                                  : region.hasFallback() ? region.fallback : Bitboard(0);
    };
    auto promotion_zone_for = [&](Color c) -> Bitboard {
        const auto& region = promotionRegion.get(c);
        if (!region.anySet())
            return region.fallback & boardBb;
        Bitboard zone = 0;
        for (PieceSet ps = promotionPieceTypes.get(c) & pieceTypes; ps; )
            zone |= promotion_result_zone_for(c, pop_lsb(ps));
        for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
            if (PieceType promoted = promotedPieceType[pt]; promoted != NO_PIECE_TYPE)
                zone |= promotion_result_zone_for(c, promoted);
        return zone & boardBb;
    };

    size_t maxTotalMoves = 0;
    if (boardArea <= 120)
    {
        for (Color c : {WHITE, BLACK})
        {
            const bool colorSelfCapture = selfCapture.get(c) || selfCaptureTypes.get(c) != NO_PIECE_SET;
            const PieceSet promoPawns = promotionPawnTypes.get(c) & pieceTypes;
            const size_t promoChoices = count_pieces(promotionPieceTypes.get(c) & pieceTypes);
            const size_t emitPromoCount = promoChoices + (shogiStylePromotions ? 1 : 0);
            const size_t promoZoneArea = count_squares(promotion_zone_for(c));
            const bool standardPawnOnlyPromo = (promoPawns == piece_set(PAWN))
                                            && !cylindrical && !toroidal && !sittuyinPromotion;
            const size_t baseMult = (shogiStylePromotions || pieceDemotion) ? 2 : 1;
            // Laser extras can combine per piece: stacking 8A + unstacking 8A
            // + in-place rotations 4A + emitter fire/rotations 5A.
            const size_t fixedExtra = (adjacentSwapMoveTypes != NO_PIECE_SET ? 8 * boardArea : 0)
                                    + (laserGame ? 25 * boardArea : 0)
                                    + (selfDestructTypes != NO_PIECE_SET ? boardArea : 0)
                                    + (cambodianMoves ? boardArea + 2 : 0)
                                    + (wallingRule != NO_WALLING && wallOrMove ? boardArea : 0)
                                    + ((doubleStep || enPassantTypes.get(c) != NO_PIECE_SET) ? 2 * boardArea : 0)
                                    + (openingSwapDrop ? boardArea : 0)
                                    + 16;

            for (size_t k = 0; k <= boardArea; ++k)
            {
                // Ordinary targets are bitboards, including tuple leapers and
                // hoppers. Each origin has one mover type. Count type choices
                // separately where they create distinct drops or promotions.
                const size_t basePairs = colorSelfCapture
                                       ? k * (boardArea > 0 ? boardArea - 1 : 0)
                                       : k * (boardArea - k);
                const size_t dropMoves = pieceDrops
                                       ? (colorSelfCapture ? boardArea : (boardArea - k)) * totalDropForms
                                       : 0;
                size_t promoExtra = 0;
                if (promoPawns && emitPromoCount && promoZoneArea)
                {
                    if (sittuyinPromotion)
                        promoExtra = k * boardArea * emitPromoCount;
                    else if (standardPawnOnlyPromo)
                        promoExtra = 5 * promoZoneArea * emitPromoCount;
                    else
                        promoExtra = k * (colorSelfCapture ? promoZoneArea : std::min(boardArea - k, promoZoneArea)) * emitPromoCount;
                }
                maxTotalMoves = std::max(maxTotalMoves, baseMult * basePairs + dropMoves + promoExtra + fixedExtra);
            }
        }
    }

    checkedMoveBuffer = multiplicativeWalling
                     || potions
                     || rotateAfterMove
                     || hasHostageExchange
                     || multiEmitterLaser
                     || seirawanGating
                     || hasPushing
                     || boardArea > 120
                     || hookPieceTypes != NO_PIECE_SET
                     || twoStepPieceTypes != NO_PIECE_SET
                     || cloneMoveTypes != NO_PIECE_SET
                     || edgeInsertTypes != NO_PIECE_SET
                     || hasPulling
                     || maxTotalMoves > size_t(DEFAULT_MOVE_BUFFER_CAPACITY);

    connectLineMasks.clear();
    for (const auto& line : connectLines)
    {
        Bitboard mask = 0;
        for (Square s : line)
            mask |= square_bb(s);
        connectLineMasks.push_back(mask);
    }
      // Initialize multimove passing parameters
      multimoveOffset = 0;
      for (int j : multimoves)
      {
          int64_t segment = 2 * int64_t(j) - 1;
          if (multimoveOffset + segment > START_MULTIMOVES)
              break;
          // Initialize alternating non-passing/passing moves
          for (int k = 0; k < segment; k++)
              multimovePass.set(multimoveOffset + k, k % 2);
          multimoveOffset += int(segment);
      }
      int firstMultimove =  multimoves.size() >= 2 ? multimoves[multimoves.size() - 2]
                          : multimoves.size() == 1 ? multimoves[multimoves.size() - 1]
                          : 1;
      int secondMultimove =  multimoves.size() >= 1 ? multimoves[multimoves.size() - 1]
                           : 1;
      multimoveCycle = 2 * firstMultimove - 1 + 2 * secondMultimove - 1;
      multimoveCycleShift = 2 * firstMultimove - 1;

    return this;
}


/// VariantMap::parse_istream reads variants from an INI-style configuration input stream.

template <bool DoCheck>
void VariantMap::parse_istream(std::istream& file) {
    VariantParseWarnings warnings;
    std::string variant, variant_template, key, value, input;
    while (file.peek() != '[' && std::getline(file, input)) {}

    std::vector<std::string> varsToErase = {};
    std::set<std::string> skippedVariants = {};
    std::set<std::string> missingTemplates = {};
    std::set<std::string> duplicateVariants = {};
    while (file.get() && std::getline(std::getline(file, variant, ']'), input))
    {
        bool invalidSyntax = false;

        if (variant.find('\n') != std::string::npos)
        {
            if (DoCheck)
                std::cerr << "Malformed section header: missing closing bracket ']'." << std::endl;
            invalidSyntax = true;
        }

        std::string trimmed_input = trim_ascii_spaces(input);
        if (!trimmed_input.empty() && trimmed_input[0] != ';' && trimmed_input[0] != '#')
        {
            if (DoCheck)
                std::cerr << "Invalid syntax after closing bracket: '" << trimmed_input << "'." << std::endl;
            invalidSyntax = true;
        }

        // Extract variant template, if specified
        if (!std::getline(std::getline(std::stringstream(variant), variant, ':'), variant_template))
            variant_template = "";
        variant = trim_ascii_spaces(variant);
        variant_template = trim_ascii_spaces(variant_template);

        if (variant.empty())
        {
            if (DoCheck)
                std::cerr << "Malformed section header: empty variant name." << std::endl;
            invalidSyntax = true;
        }

        // Read variant rules
        Config attribs = {};
        std::set<std::string> keys = {};
        while (file.peek() != '[' && std::getline(file, input))
        {
            if (!input.empty() && input.back() == '\r')
                input.pop_back();
            const size_t firstCharPos = input.find_first_not_of(" \t");
            if (firstCharPos == std::string::npos)
                continue;
            std::stringstream ss(input);
            // Comment detection must ignore leading whitespace: an indented
            // comment line is not a configuration line.
            if (input[firstCharPos] != ';' && input[firstCharPos] != '#')
            {
                if (input.find('=') == std::string::npos)
                {
                    if (DoCheck)
                        std::cerr << "Invalid syntax: '" << input << "'." << std::endl;
                    invalidSyntax = true;
                    continue;
                }
                if (std::getline(ss, key, '='))
                {
                    ss >> std::ws;
                    value.clear();
                    std::getline(ss, value);
                    const auto first = key.find_first_not_of(" \t");
                    if (first == std::string::npos)
                    {
                        if (DoCheck)
                            std::cerr << "Invalid syntax: '" << input << "'." << std::endl;
                        invalidSyntax = true;
                        continue;
                    }
                    const auto last = key.find_last_not_of(" \t");
                    const std::string normalizedKey = key.substr(first, last - first + 1);
                    if (!keys.insert(normalizedKey).second)
                    {
                        if (DoCheck)
                            std::cerr << "Duplicate option '" << normalizedKey << "' in variant '" << variant << "'." << std::endl;
                        invalidSyntax = true;
                    }
                    // An unquoted # preceded by whitespace starts an inline comment.
                    // Keep # inside Betza parameters and other configuration syntax.
                    bool quoted = false;
                    int nesting = 0;
                    for (size_t i = 0; i < value.size(); ++i)
                    {
                        // A " directly after a piece symbol is a piece ID
                        // suffix (see Variant::is_piece_id_suffix), not a
                        // quote delimiter. Treat only standalone quotes as
                        // delimiters so a suffix cannot hide a later '#'.
                        if (value[i] == '"' && (i == 0 || !std::isalpha(static_cast<unsigned char>(value[i - 1]))))
                            quoted = !quoted;
                        else if (!quoted && (value[i] == '{' || value[i] == '[' || value[i] == '(')) ++nesting;
                        else if (!quoted && (value[i] == '}' || value[i] == ']' || value[i] == ')')) --nesting;
                        else if (!quoted && nesting == 0 && value[i] == '#' && i > 0
                                 && std::isspace(static_cast<unsigned char>(value[i - 1])))
                        {
                            value.erase(i);
                            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
                                value.pop_back();
                            break;
                        }
                    }
                    if (value.find_first_not_of(" \t") == std::string::npos)
                        value.clear();
                    else
                    {
                        const auto value_first = value.find_first_not_of(" \t");
                        value.erase(0, value_first);
                        const auto value_last = value.find_last_not_of(" \t");
                        value.erase(value_last + 1);
                    }
                    attribs[normalizedKey] = value;
                }
            }
        }

        // Create variant
        const std::string variantKey = lower_ascii(variant);
        const std::string templateKey = lower_ascii(variant_template);
        if (variants.has(variant))
        {
            if (!DoCheck && !verboseLoadWarnings)
                duplicateVariants.insert(variant);
            else
                std::cerr << "Variant '" << variant << "' already exists." << std::endl;
        }
        else if (!variant_template.empty() && (skippedVariants.count(templateKey) || !variants.has(variant_template)))
        {
            const bool templateSkipped = skippedVariants.count(templateKey) > 0;
            skippedVariants.insert(variantKey);
            if (!variants.has(variant_template))
            {
                if constexpr (DoCheck)
                {
                    // A missing template is a hard config error even when the
                    // variant is otherwise unusable; check mode must report it.
                    // Templates merely skipped for this build's board limits stay
                    // silent, matching the size-skip handling of plain variants.
                    if (!templateSkipped)
                        std::cerr << "Variant template '" << variant_template << "' does not exist." << std::endl;
                }
                else if (verboseLoadWarnings)
                    std::cerr << "Variant template '" << variant_template << "' does not exist." << std::endl;
                else
                    missingTemplates.insert(variant_template);
            }
            else
            {
                if constexpr (!DoCheck)
                {
                    if (verboseLoadWarnings)
                        std::cerr << "Variant '" << variant << "' inherits from skipped template '" << variant_template << "'. Skipping." << std::endl;
                    else
                        ++warnings.boardSize;
                }
            }
            continue;
        }
        else
        {
            int cfgMaxRank = -1;
            int cfgMaxFile = -1;
            if (attribs.count("maxRank"))
            {
                int parsedRank = 0;
                if (parse_positive_int(attribs["maxRank"], parsedRank))
                    cfgMaxRank = parsedRank - 1;
            }
            if (attribs.count("maxFile"))
                parse_file_index(attribs["maxFile"], cfgMaxFile);
            if ((cfgMaxRank > 0 && cfgMaxRank > RANK_MAX) || (cfgMaxFile >= 0 && cfgMaxFile > FILE_MAX))
            {
                skippedVariants.insert(variantKey);
                if constexpr (!DoCheck)
                {
                    if (verboseLoadWarnings)
                        std::cerr << "Variant '" << variant << "' exceeds build board limits (maxFile=" << int(FILE_MAX) + 1
                                  << ", maxRank=" << int(RANK_MAX) + 1 << "). Skipping." << std::endl;
                    else
                        ++warnings.boardSize;
                }
                continue;
            }

            if (invalidSyntax)
            {
                if (DoCheck)
                    std::cerr << "Variant '" << variant << "' has invalid configuration. Skipping." << std::endl;
                continue;
            }

            if (DoCheck)
                std::cerr << "Parsing variant: " << variant << std::endl;
            Variant* v = nullptr;
            if (!variant_template.empty())
            {
                Variant* inherited = (new Variant(*variants.get(variant_template)))->conclude();
                v = VariantParser<DoCheck>(attribs).parse(inherited);
                if (!v)
                    delete inherited;
            }
            else
                v = VariantParser<DoCheck>(attribs).parse();
            if (!v)
            {
                if (DoCheck)
                    std::cerr << "Variant '" << variant << "' has invalid configuration. Skipping." << std::endl;
                continue;
            }
            if (v->maxFile <= FILE_MAX && v->maxRank <= RANK_MAX)
            {
                add(variant, v);
                // In order to allow inheritance, we need to temporarily add configured variants
                // even when only checking them, but we remove them later after parsing is finished.
                if (DoCheck)
                    varsToErase.push_back(variant);
            }
            else
            {
                skippedVariants.insert(variantKey);
                if constexpr (!DoCheck)
                {
                    if (verboseLoadWarnings)
                        std::cerr << "Variant '" << variant << "' exceeds build board limits (maxFile=" << int(FILE_MAX) + 1
                                  << ", maxRank=" << int(RANK_MAX) + 1 << "). Skipping." << std::endl;
                    else
                        ++warnings.boardSize;
                }
                delete v;
            }
        }
    }
    if constexpr (!DoCheck)
    {
        if (!verboseLoadWarnings && warnings.boardSize)
        {
            std::cerr << "[" << warnings.boardSize
                      << "] variants skipped because of board size limits."
                      << " Set option VerboseVariantLoadWarnings to true to see full details."
                      << std::endl;
        }
        if (!verboseLoadWarnings && !missingTemplates.empty())
        {
            std::cerr << "[" << missingTemplates.size()
                      << "] variant templates not found or skipped because of board size limits (";
            bool first = true;
            for (const auto& t : missingTemplates)
            {
                if (!first) std::cerr << ", ";
                std::cerr << t;
                first = false;
            }
            std::cerr << ")." << std::endl;
        }
        if (!verboseLoadWarnings && !duplicateVariants.empty())
        {
            std::cerr << "[" << duplicateVariants.size()
                      << "] variants already existed."
                      << " Set option VerboseVariantLoadWarnings to true to see full details."
                      << std::endl;
        }
    }
    // Clean up temporary variants
    for (std::string tempVar : varsToErase)
    {
        delete variants[tempVar];
        variants.erase(tempVar);
    }
}

/// VariantMap::parse reads variants from an INI-style configuration file.

template <bool DoCheck>
void VariantMap::parse(std::string path) {
    if (path.empty() || path == "<empty>")
        return;
    std::ifstream file(path);
    if (!file.is_open())
    {
        std::cerr << "Unable to open file " << path << std::endl;
        return;
    }
    parse_istream<DoCheck>(file);
}

template void VariantMap::parse<true>(std::string path);
template void VariantMap::parse<false>(std::string path);

void VariantMap::set_verbose_load_warnings(bool verbose) {
    verboseLoadWarnings = verbose;
}

void VariantMap::add(std::string s, Variant* v) {
  v->name = s;
  const Variant* concluded = v->conclude();
  auto it = find(s);
  if (it != end() && it->second != concluded) {
      // Unreachable through parse_istream (existing names are skipped before
      // add, so config reload is add-only and never redefines live boards).
      // Keep the delete: enabling redefinition later must first solve the
      // board-lifetime contract for the raw Variant* held by live boards.
      delete it->second;
  }
  (*this)[s] = concluded;
}

void VariantMap::clear_all() {
  for (auto const& element : *this)
      delete element.second;
  clear();
}

std::vector<std::string> VariantMap::get_keys() {
  std::vector<std::string> keys;
  for (auto const& element : *this)
      keys.push_back(element.first);
  return keys;
}

const Variant* VariantMap::get(const std::string& name) const {
  auto it = find(name);
  if (it != end())
      return it->second;

  std::string folded = lower_ascii(name);
  if (folded != name)
  {
      // Optimization: Try a fast O(log N) lookup using the folded key
      // before falling back to a full linear scan over all keys.
      it = find(folded);
      if (it != end())
          return it->second;
  }

  for (auto const& element : *this)
      if (lower_ascii(element.first) == folded)
          return element.second;

  return nullptr;
}

bool VariantMap::has(const std::string& name) const {
  return get(name) != nullptr;
}

} // namespace Stockfish
