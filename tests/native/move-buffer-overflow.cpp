// This harness verifies by assertion; keep asserts live even when the
// caller passes -DNDEBUG through CXXFLAGS (see tests/lib/harness-build.sh).
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "movegen.h"
#include "movepick.h"
#include "position.h"
#include "search.h"
#include "thread.h"
#include "uci.h"
#include "variant.h"
#include "test-support.hpp"

using namespace Stockfish;

static std::set<Move> legal_set(const Position& pos) {
    std::set<Move> s;
    for (const auto& m : MoveList<LEGAL>(pos))
        s.insert(m.move);
    return s;
}

static std::set<Move> picker_legal_set(const Position& pos, Depth depth, Value probcutThreshold = VALUE_NONE) {
    auto mainH = std::make_unique<ButterflyHistory>();
    auto gateH = std::make_unique<GateHistory>();
    auto lowH = std::make_unique<LowPlyHistory>();
    auto capH = std::make_unique<CapturePieceToHistory>();
    auto contH = std::make_unique<PieceToHistory>();
    mainH->fill(0);
    gateH->fill(0);
    lowH->fill(0);
    capH->fill(0);
    contH->fill(0);
    const PieceToHistory* contPtrs[6] = {contH.get(), contH.get(), contH.get(),
                                         contH.get(), contH.get(), contH.get()};
    Move killers[2] = {MOVE_NONE, MOVE_NONE};

    std::unique_ptr<MovePicker> mp;
    if (probcutThreshold != VALUE_NONE)
        mp = std::make_unique<MovePicker>(pos, MOVE_NONE, probcutThreshold, gateH.get(), capH.get());
    else if (depth > 0)
        mp = std::make_unique<MovePicker>(pos, MOVE_NONE, depth, mainH.get(), gateH.get(),
                                          lowH.get(), capH.get(), contPtrs, MOVE_NONE, killers, 0);
    else
        mp = std::make_unique<MovePicker>(pos, MOVE_NONE, depth, mainH.get(), gateH.get(),
                                          capH.get(), contPtrs, SQ_NONE);

    std::set<Move> picked;
    for (Move m; (m = mp->next_move(false)) != MOVE_NONE; )
        if (pos.legal(m) && !pos.virtual_drop(m))
            assert(picked.insert(m).second);
    return picked;
}

static void verify_move_parity(const std::string& variantName, const std::string& fen,
                               size_t minExpectedMoves, bool checked = true) {
    const Variant* v = variants.get(variantName);
    assert(v != nullptr);
    assert(v->checkedMoveBuffer == checked);

    UCI::init_variant(v);
    StateInfo st{};
    Position pos;
    pos.set(v, fen.empty() ? v->startFen : fen, false, &st, nullptr);

    std::set<Move> expected = legal_set(pos);
    if (expected.size() < minExpectedMoves)
    {
        std::cerr << variantName << " generated " << expected.size()
                  << " moves, expected >= " << minExpectedMoves << std::endl;
        assert(expected.size() >= minExpectedMoves);
    }

    std::set<Move> pickedMain = picker_legal_set(pos, Depth(1));
    assert(pickedMain == expected);
}

static void test_checked_move_buffer_classification() {
    for (const char* name : {"chess", "checkers", "crazyhouse"
#ifdef LARGEBOARDS
                             , "shogi", "xiangqi", "janggi", "capablanca", "grand"
#endif
                            })
    {
        const Variant* v = variants.get(name);
        assert(v != nullptr);
        assert(!v->checkedMoveBuffer);
    }
    for (const char* name : {"duck", "spell-chess", "hostage", "atomicduck", "shouse", "seirawan"
#ifdef LARGEBOARDS
                             , "amazons", "dos-laser-chess", "okisakishogi"
#endif
                            })
    {
        const Variant* v = variants.get(name);
        assert(v != nullptr);
        assert(v->checkedMoveBuffer);
    }
}

static void test_fast_path_dense_positions() {
    struct Case { const char* variant; const char* fen; };
    const Case cases[] = {
        {"chess", "r1bq1rk1/pppp1ppp/2n2n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 w - - 0 1"},
        {"crazyhouse", "r1bq1rk1/pppp1ppp/2n2n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1[QRBNPqrbnp] w - - 0 1"},
        {"checkers", "1p1p1p1p/p1p1p1p1/1p1p1p1p/8/8/P1P1P1P1/1P1P1P1P/P1P1P1P1 w - - 0 1"},
#ifdef LARGEBOARDS
        {"shogi", "lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL[RBGSNLP] b - 1"},
        {"xiangqi", "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w - - 0 1"},
        {"janggi", "rnba1abnr/4k4/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/4K4/RNBA1ABNR w - - 0 1"},
        {"capablanca", "rnabqkbcnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNABQKBCNR w KQkq - 0 1"},
        {"grand", "r8r/1nbqkcabn1/pppppppppp/10/10/10/10/PPPPPPPPPP/1NBQKCABN1/R8R w - - 0 1"},
#endif
    };
    for (const auto& c : cases)
    {
        const Variant* v = variants.get(c.variant);
        assert(v && !v->checkedMoveBuffer);
        UCI::init_variant(v);
        StateInfo st{};
        Position pos;
        pos.set(v, c.fen, false, &st, nullptr);
        MoveList<NON_EVASIONS> ml(pos);
        assert(ml.size() <= size_t(DEFAULT_MOVE_BUFFER_CAPACITY));
    }
}

static void test_custom_config_overflow_regressions() {
    std::string cfg = R"INI(
[bounded-hopper:chess]
customPiece1 = d:c{hurdles: 2,2; pre: 1,*; post: 1,1; capture: locust_all; hurdle_types: enemy}R
startFen = 7k/8/8/3p4/3p4/3D4/8/K7 w - - 0 1

[overflow-dropforms:chess]
fers = f
alfil = a
archbishop = c
chancellor = e
pieceDrops = true
captureType = hand
castling = false
startFen = 4k3/8/8/8/8/8/8/4K3[PNBRQFACE] w - - 0 1
dropPieceTypes = p:pnbrqface; n:pnbrqface; b:pnbrqface; r:pnbrqface; q:pnbrqface; f:pnbrqface; a:pnbrqface; c:pnbrqface; e:pnbrqface
pieceToCharTable = PNBRQFACEKpnbrqfacek

[overflow-universal-8x8:chess]
customPiece1 = u:U
selfCapture = true
allowChecks = true
castling = false
pieceToCharTable = PNBRQUKpnbrquk
startFen = UUUUUUUk/UUUUUUUU/UUUUUUUU/UUUUUUUU/UUUUUUUU/UUUUUUUU/UUUUUUUU/KUUUUUUU w - - 0 1

[bounded-universal:overflow-universal-8x8]
doubleStep = false
enPassantTypes = -
promotionPieceTypes = -

[many-types:chess]
pieceToCharTable = -
)INI";
    int index = 0;
    for (char symbol : std::string("acdefghijlmostu"))
        cfg += "customPiece" + std::to_string(++index) + " = " + symbol + ":W\n";

#ifdef LARGEBOARDS
    cfg += R"INI(
[overflow-universal-10x10:chess]
maxFile = 10
maxRank = 10
customPiece1 = u:U
selfCapture = true
allowChecks = true
castling = false
pieceToCharTable = PNBRQUKpnbrquk
startFen = UUUUUUUUUk/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/UUUUUUUUUU/KUUUUUUUUU w - - 0 1

[overflow-promotions-10x10:chess]
maxFile = 10
maxRank = 10
fers = f
alfil = a
archbishop = c
chancellor = e
allowChecks = true
castling = false
promotionPawnTypes = q
promotionPieceTypes = pnbrqface
promotionRegion = **
mandatoryPawnPromotion = false
pieceToCharTable = PNBRQFACEKpnbrqfacek
selfCapture = true
startFen = QQQQQQQQQk/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/QQQQQQQQQQ/KQQQQQQQQQ w - - 0 1

[overflow-promotions-noself-10x10:chess]
maxFile = 10
maxRank = 10
fers = f
alfil = a
archbishop = c
chancellor = e
gold = g
silver = s
lance = l
wazir = w
commoner = m
centaur = t
allowChecks = true
castling = false
promotionPawnTypes = q
promotionPieceTypes = pnbrqfacelgswmt
promotionRegion = **
mandatoryPawnPromotion = false
pieceToCharTable = -
selfCapture = false
startFen = 9k/QQQQQQQQQQ/10/10/10/10/10/10/QQQQQQQQQQ/KQQQQQQQQQ w - - 0 1
)INI";
#endif

    std::istringstream iss(cfg);
    variants.parse_istream<false>(iss);

    // Ensure checkedMoveBuffer is classified at parse time before UCI::init_variant().
    const Variant* many = variants.get("many-types");
    assert(many && popcount(many->pieceTypes) == 21);
    verify_move_parity("many-types", {}, 20, false);
    verify_move_parity("bounded-hopper", {}, 4, false);
    verify_move_parity("bounded-universal", {}, 3500, false);

    verify_move_parity("overflow-dropforms", {}, 4901);
    verify_move_parity("overflow-universal-8x8", {}, 3500);
#ifdef LARGEBOARDS
    verify_move_parity("overflow-universal-10x10", {}, 9607);
    verify_move_parity("overflow-promotions-10x10", {}, 6753);
    verify_move_parity("overflow-promotions-noself-10x10", {}, 4097);
#endif
}

static void test_append_at_capacity() {
    const Variant* v = variants.get("chess");
    UCI::init_variant(v);
    StateInfo st{};
    Position pos;
    pos.set(v, v->startFen, false, &st, nullptr);

    MoveBuffer buffer(0);
    assert(buffer.acquired());
    const size_t offset = buffer.capacity() - 1;
    std::fill_n(buffer.data(), buffer.capacity(), ExtMove{MOVE_NULL, 42});
    const size_t end = generate<LEGAL>(pos, buffer, offset);
    assert(end == offset + 20 && end <= buffer.capacity());
    for (size_t i = 0; i < offset; ++i)
        assert(buffer.data()[i].move == MOVE_NULL && buffer.data()[i].value == 42);
    for (size_t i = offset; i < end; ++i)
        assert(buffer.data()[i].value == 0);
}

static void test_deferred_capture_bases() {
    const Variant* v = variants.get("spell-chess");
    UCI::init_variant(v);
    StateInfo st{};
    Position pos;
    // Rxb7 wins a queen, Qxd5 loses to Rxd5. Saving the latter must not
    // overwrite the base for the former before Freeze moves are expanded.
    pos.set(v, "3r3k/pqp5/8/3p4/8/8/8/1R1Q3K[F] w - - 0 1", false, &st, nullptr);
    const auto picked = picker_legal_set(pos, Depth(1));
    std::string text = "f@g7,b1b7";
    Move freeze = UCI::to_move(pos, text);
    assert(freeze != MOVE_NONE && picked.count(freeze));
}

static void test_spell_chess_overflow_stages() {
    const Variant* v = variants.get("spell-chess");
    assert(v && v->checkedMoveBuffer);
    UCI::init_variant(v);

    // Dense multi-queen position with both potions in hand (> 10,000 moves),
    // plus an undefended pawn capture and a losing QxR capture for endBadCaptures.
    StateInfo st{};
    Position pos;
    pos.set(v, "4k2r/7p/8/8/8/Q2Q3Q/4Q3/Q3K2Q[JJFFFFFjjfffff] w - - 0 1", false, &st, nullptr);

    MoveList<NON_EVASIONS> all(pos);
    assert(all.size() > size_t(DEFAULT_MOVE_BUFFER_CAPACITY));

    std::set<Move> legal = legal_set(pos);
    std::set<Move> pickedMain = picker_legal_set(pos, Depth(1));
    assert(!pickedMain.empty());
    for (Move m : pickedMain)
        assert(legal.count(m));

    // Also exercise QCAPTURE_INIT / QCHECK_INIT (DEPTH_QS_CHECKS) and PROBCUT_INIT.
    std::set<Move> pickedQs = picker_legal_set(pos, DEPTH_QS_CHECKS);
    for (Move m : pickedQs)
        assert(legal.count(m));

    std::set<Move> pickedProb = picker_legal_set(pos, Depth(1), Value(-VALUE_INFINITE + 1));
    for (Move m : pickedProb)
        assert(legal.count(m));

    // Additional dense spell-chess position (> 4096 moves).
    StateInfo evSt{};
    Position evPos;
    evPos.set(v, "4r2k/8/8/8/8/Q2Q3Q/4Q3/Q3K2Q[JJFFFFFjjfffff] w - - 0 1", false, &evSt, nullptr);
    std::set<Move> evLegal = legal_set(evPos);
    std::set<Move> evPicked = picker_legal_set(evPos, Depth(1));
    assert(!evPicked.empty());
    for (Move m : evPicked)
        assert(evLegal.count(m));
}

static void test_nested_pool_lifo_and_threads() {
    const Variant* duck = variants.get("duck");
    const Variant* chess = variants.get("chess");
    assert(duck && chess);

    UCI::init_variant(duck);
    StateInfo s1{}, s2{};
    Position p1, p2;
    p1.set(duck, "4Q2Q/Q6Q/8/4k3/8/8/Q6Q/4K2Q w - - 0 1", false, &s1, nullptr);
    p2.set(chess, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false, &s2, nullptr);

    {
        MoveList<LEGAL> outer(p1);
        assert(outer.size() > size_t(DEFAULT_MOVE_BUFFER_CAPACITY));
        {
            MoveList<LEGAL> inner(p2);
            assert(inner.size() == 20);
            std::set<Move> picked = picker_legal_set(p1, Depth(1));
            assert(picked.size() == outer.size());
        }
    }

    // Multi-threaded search on an overflow-triggering variant.
    Options["Threads"] = 2;
    StateListPtr states(new std::deque<StateInfo>(1));
    Position searchPos;
    searchPos.set(duck, "4Q2Q/Q6Q/8/4k3/8/8/Q6Q/4K2Q w - - 0 1", false, &states->back(), Threads.main());
    Search::LimitsType limits;
    limits.depth = 2;
    Threads.start_thinking(searchPos, states, limits, false);
    Threads.main()->wait_for_search_finished();
    Options["Threads"] = 1;
}

int main(int argc, char** argv) {
    init_test_engine();
    if (argc > 1)
    {
        std::ifstream file(argv[1]);
        assert(file.is_open());
        variants.parse_istream<false>(file);
    }

    if (argc > 2 && std::string(argv[2]) == "--invalid-start-offset")
    {
        const Variant* v = variants.get("chess");
        assert(v != nullptr);
        UCI::init_variant(v);
        StateInfo st{};
        Position pos;
        pos.set(v, v->startFen, false, &st, nullptr);
        MoveBuffer buffer(0);
        generate<LEGAL>(pos, buffer, buffer.capacity() + 1);
        return 0;
    }

    test_append_at_capacity();
    test_deferred_capture_bases();
    test_checked_move_buffer_classification();
    test_fast_path_dense_positions();

    // Duck (> 5,000 moves, exceeding DEFAULT_MOVE_BUFFER_CAPACITY = 4096)
    verify_move_parity("duck", "4Q2Q/Q6Q/8/4k3/8/8/Q6Q/4K2Q w - - 0 1", 5000);

#ifdef LARGEBOARDS
    // Amazons (> 8,000 moves, exceeding DEFAULT_MOVE_BUFFER_CAPACITY = 4096)
    verify_move_parity("amazons", "QQQQQQQQQQ/10/10/10/10/10/10/10/10/QQQQQQQQQq w - - 0 1", 8000);
#endif

    // Hostage chess with multiple prison pieces
    verify_move_parity("hostage", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[QRBNPqrbnp] w KQkq - 0 1", 20);

#ifdef LARGEBOARDS
    // DOS Laser Chess (rotateAfterMove)
    if (variants.get("dos-laser-chess"))
        verify_move_parity("dos-laser-chess", {}, 50);
#endif

    test_spell_chess_overflow_stages();
    test_nested_pool_lifo_and_threads();
    test_custom_config_overflow_regressions();

#ifndef LARGEBOARDS
    std::cout << "FSX_TEST_PARTIAL_SKIP: large-board overflow cases skipped on normal-board build\n";
#endif

    std::cout << "move-buffer-overflow checks passed\n";
    return 0;
}
