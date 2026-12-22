/*
  Based on Jean-Francois Romang work
  https://github.com/jromang/Stockfish/blob/pyfish/src/pyfish.cpp
*/

#include <Python.h>
#include <exception>
#include <new>
#include <sstream>

#include "misc.h"
#include "types.h"
#include "bitboard.h"
#include "endgame.h"
#include "evaluate.h"
#include "position.h"
#include "psqt.h"
#include "search.h"
#include "syzygy/tbprobe.h"
#include "thread.h"
#include "tt.h"
#include "uci.h"
#include "piece.h"
#include "variant.h"
#include "apiutil.h"

using namespace Stockfish;

// No C++ exception may cross the CPython C-function boundary. Allocation
// failures become MemoryError; unexpected engine exceptions become
// RuntimeError. Entry points must also clean up partial Python objects before
// returning NULL.
#define PYFFISH_GUARD_BEGIN try {
#define PYFFISH_GUARD_END \
    } catch (const std::bad_alloc&) { \
        return PyErr_NoMemory(); \
    } catch (const std::exception& error) { \
        PyErr_SetString(PyExc_RuntimeError, error.what()); \
        return nullptr; \
    } catch (...) { \
        PyErr_SetString(PyExc_RuntimeError, "Unknown error in pyffish"); \
        return nullptr; \
    }

static PyObject* PyFFishError;

struct OwnedPyObject {
    explicit OwnedPyObject(PyObject* value = nullptr) : p(value) {}
    ~OwnedPyObject() { Py_XDECREF(p); }
    OwnedPyObject(const OwnedPyObject&) = delete;
    OwnedPyObject& operator=(const OwnedPyObject&) = delete;
    PyObject* get() const { return p; }
    PyObject* release() {
        PyObject* result = p;
        p = nullptr;
        return result;
    }
private:
    PyObject* p;
};

static bool add_module_object(PyObject* module, const char* name, PyObject* value) {
    if (!value)
        return false;
    if (PyModule_AddObject(module, name, value) < 0) {
        Py_DECREF(value); // PyModule_AddObject steals the reference only on success.
        return false;
    }
    return true;
}

static bool add_module_int(PyObject* module, const char* name, long value) {
    return add_module_object(module, name, PyLong_FromLong(value));
}

inline Value normalize_public_mate_score(const Position& pos, Value result) {
    Value internalMate = pos.checkmate_value();
    if (std::abs(result) == 30000)
        return result > VALUE_ZERO ? VALUE_MATE : -VALUE_MATE;
    // When checkmate itself is a draw there is no mate score to normalize;
    // without the guard every draw would degenerate to a loss here.
    return internalMate != VALUE_DRAW && std::abs(result) == std::abs(internalMate)
           ? (result > VALUE_ZERO ? VALUE_MATE : -VALUE_MATE)
           : result;
}

const Variant* require_variant(const char* variant) {
    const bool standard = !variant || !*variant || !strcmp(variant, "Standard")
                          || !strcmp(variant, "standard");
    const Variant* v = variants.get(standard ? "chess" : variant);
    if (!v)
    {
        PyErr_SetString(PyExc_ValueError, (std::string("No such variant '") + variant + "'").c_str());
        return nullptr;
    }
    return v;
}

bool buildPosition(Position& pos, StateListPtr& states, const Variant* v, const char *fen, PyObject *moveList, const bool chess960) {
    states = StateListPtr(new std::deque<StateInfo>(1)); // Drop old and create a new one

    UCI::init_variant(v);
    // Evaluation tables (PSQT, NNUE) are global and per-variant. Refresh them
    // against the real table-owner pointers rather than a local cache, because
    // set_option("UCI_Variant", ...) / on_variant_set() also rewrites them.
    if (PSQT::current_variant() != v)
        PSQT::init(v);
    if (Eval::NNUE::initialized_variant() != v)
        Eval::NNUE::init(v);
    if (strcmp(fen, "startpos") == 0)
        fen = v->startFen.c_str();
    const FEN::FenValidation validation = FEN::validate_fen(fen, v, chess960);
    if (validation != FEN::FEN_OK)
    {
        PyErr_Format(PyExc_ValueError, "Invalid FEN (validation error %d)", validation);
        return false;
    }
    pos.set(v, std::string(fen), chess960, &states->back(), Threads.empty() ? nullptr : Threads.main());

    // parse move list
    if (moveList)
    {
        int numMoves = PyList_Size(moveList);
        for (int i = 0; i < numMoves ; i++)
        {
            PyObject *item = PyList_GetItem(moveList, i);
            if (!PyUnicode_Check(item))
            {
                PyErr_SetString(PyExc_TypeError, "Move list must contain strings");
                return false;
            }
            OwnedPyObject MoveStr(PyUnicode_AsEncodedString(item, "UTF-8", "strict"));
            if (!MoveStr.get())
                return false;
            std::string moveStr(PyBytes_AS_STRING(MoveStr.get()));
            Move m;
            if ((m = UCI::to_move(pos, moveStr)) != MOVE_NONE)
            {
                // do the move
                states->emplace_back();
                pos.do_move(m, states->back());
            }
            else
            {
                PyErr_SetString(PyExc_ValueError, (std::string("Invalid move '") + moveStr + "'").c_str());
                return false;
            }
        }
    }
    return true;
}

bool py_move_list_to_vector(PyObject* moveList, std::vector<std::string>& moves) {
    int numMoves = PyList_Size(moveList);
    for (int i = 0; i < numMoves; i++)
    {
        PyObject *item = PyList_GetItem(moveList, i);
        if (!PyUnicode_Check(item))
        {
            PyErr_SetString(PyExc_TypeError, "Move list must contain strings");
            return false;
        }
        OwnedPyObject moveStr(PyUnicode_AsEncodedString(item, "UTF-8", "strict"));
        if (!moveStr.get()) {
            PyErr_SetString(PyExc_ValueError, "Failed to encode move string");
            return false;
        }
        moves.emplace_back(PyBytes_AS_STRING(moveStr.get()));
    }
    return true;
}

extern "C" PyObject* pyffish_version(PyObject* self) {
    PYFFISH_GUARD_BEGIN
    return Py_BuildValue("(iii)", 0, 0, 88);

    PYFFISH_GUARD_END
}

extern "C" PyObject* pyffish_info(PyObject* self) {
    PYFFISH_GUARD_BEGIN
    return Py_BuildValue("s", engine_info().c_str());

    PYFFISH_GUARD_END
}

extern "C" PyObject* pyffish_variants(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    OwnedPyObject varList(PyList_New(0));
    if (!varList.get())
        return NULL;

    for (std::string v : variants.get_keys())
    {
        OwnedPyObject variant(Py_BuildValue("s", v.c_str()));
        if (!variant.get())
            return NULL;
        if (PyList_Append(varList.get(), variant.get()) < 0)
            return NULL;
    }

    return varList.release();

    PYFFISH_GUARD_END
}

// INPUT option name, option value
extern "C" PyObject* pyffish_setOption(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *name;
    PyObject *valueObj;
    if (!PyArg_ParseTuple(args, "sO", &name, &valueObj)) return NULL;

    if (Options.count(name))
    {
        // Python bools str() as "True"/"False", which check options reject;
        // convert them to their UCI spelling instead of silently dropping the call.
        OwnedPyObject valueStr(PyBool_Check(valueObj) ? PyUnicode_FromString(valueObj == Py_True ? "true" : "false")
                                                      : PyObject_Str(valueObj));
        if (!valueStr.get())
            return NULL;
        OwnedPyObject Value(PyUnicode_AsEncodedString(valueStr.get(), "UTF-8", "strict"));
        if (!Value.get())
            return NULL;
        Options[name] = std::string(PyBytes_AS_STRING(Value.get()));
    }
    else
    {
        PyErr_SetString(PyExc_ValueError, (std::string("No such option '") + name + "'").c_str());
        return NULL;
    }
    Py_RETURN_NONE;

    PYFFISH_GUARD_END
}

// INPUT variant config
extern "C" PyObject* pyffish_loadVariantConfig(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *config;
    if (!PyArg_ParseTuple(args, "s", &config))
        return NULL;
    std::stringstream ss(config);
    const size_t before = variants.size();
    variants.parse_istream<false>(ss);
    Options["UCI_Variant"].set_combo(variants.get_keys());
    // Existing variant names are skipped, never replaced.
    return PyLong_FromLong((long)(variants.size() - before));

    PYFFISH_GUARD_END
}

// INPUT variant
extern "C" PyObject* pyffish_variantInfo(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *variant;
    if (!PyArg_ParseTuple(args, "s", &variant))
        return NULL;

    const std::string json = variant_info_json(variant);
    if (json.empty()) {
        PyErr_Format(PyExc_ValueError, "Unknown variant: %s", variant);
        return NULL;
    }
    if (json.size() > static_cast<size_t>(PY_SSIZE_T_MAX)) {
        PyErr_SetString(PyExc_OverflowError, "Variant information is too large for a Python string");
        return NULL;
    }
    return PyUnicode_FromStringAndSize(json.data(), static_cast<Py_ssize_t>(json.size()));

    PYFFISH_GUARD_END
}

// INPUT variant
extern "C" PyObject* pyffish_startFen(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *variant;

    if (!PyArg_ParseTuple(args, "s", &variant)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;
    return Py_BuildValue("s", v->startFen.c_str());

    PYFFISH_GUARD_END
}

// INPUT variant
extern "C" PyObject* pyffish_twoBoards(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *variant;

    if (!PyArg_ParseTuple(args, "s", &variant)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;
    return Py_BuildValue("O", v->twoBoards ? Py_True : Py_False);

    PYFFISH_GUARD_END
}

// INPUT variant
extern "C" PyObject* pyffish_capturesToHand(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *variant;

    if (!PyArg_ParseTuple(args, "s", &variant)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;
    return Py_BuildValue("O", v->captureType != MOVE_OUT ? Py_True : Py_False);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move
extern "C" PyObject* pyffish_getSAN(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    Position pos;
    const char *fen, *variant, *move;

    int chess960 = false;
    Notation notation = NOTATION_DEFAULT;
    if (!PyArg_ParseTuple(args, "sss|pi", &variant, &fen,  &move, &chess960, &notation)) {
        return NULL;
    }
    const Variant* v = require_variant(variant);
    if (!v) {
        return NULL;
    }
    if (notation == NOTATION_DEFAULT)
        notation = default_notation(v);
    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, NULL, chess960)) {
        return NULL;
    }
    std::string moveStr = move;

    Move m = UCI::to_move(pos, moveStr);
    if (m == MOVE_NONE)
    {
        PyErr_SetString(PyExc_ValueError, (std::string("Invalid move '") + moveStr + "'").c_str());
        return NULL;
    }

    return Py_BuildValue("s", SAN::move_to_san(pos, m, notation).c_str());

    PYFFISH_GUARD_END
}

// INPUT variant, fen, movelist
extern "C" PyObject* pyffish_getSANmoves(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject* moveList = nullptr;
    OwnedPyObject sanMoves(PyList_New(0));
    if (!sanMoves.get())
        return NULL;
    Position pos;
    const char *fen, *variant;

    int chess960 = false;
    Notation notation = NOTATION_DEFAULT;
    if (!PyArg_ParseTuple(args, "ssO!|pi", &variant, &fen, &PyList_Type, &moveList, &chess960, &notation))
        return NULL;
    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;
    if (notation == NOTATION_DEFAULT)
        notation = default_notation(v);
    StateListPtr states(new std::deque<StateInfo>(1));
    // Initialize from the base FEN only; moves are applied one by one below
    // while SAN strings are generated from each intermediate position.
    if (!buildPosition(pos, states, v, fen, NULL, chess960))
        return NULL;

    int numMoves = PyList_Size(moveList);
    for (int i=0; i<numMoves ; i++) {
        PyObject *item = PyList_GetItem(moveList, i);
        if (!PyUnicode_Check(item))
        {
            PyErr_SetString(PyExc_TypeError, "Move list must contain strings");
            return NULL;
        }
        OwnedPyObject MoveStr(PyUnicode_AsEncodedString(item, "UTF-8", "strict"));
        if (!MoveStr.get())
            return NULL;
        std::string moveStr(PyBytes_AS_STRING(MoveStr.get()));
        Move m;
        if ((m = UCI::to_move(pos, moveStr)) != MOVE_NONE)
        {
            //add to the san move list
            OwnedPyObject move(Py_BuildValue("s", SAN::move_to_san(pos, m, notation).c_str()));
            if (!move.get())
                return NULL;
            if (PyList_Append(sanMoves.get(), move.get()) < 0)
                return NULL;

            //do the move
            states->emplace_back();
            pos.do_move(m, states->back());
        }
        else
        {
            PyErr_SetString(PyExc_ValueError, (std::string("Invalid move '") + moveStr + "'").c_str());
            return NULL;
        }
    }
    return sanMoves.release();

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_legalMoves(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject* moveList = nullptr;
    OwnedPyObject legalMoves(PyList_New(0));
    if (!legalMoves.get())
        return NULL;
    Position pos;
    const char *fen, *variant;

    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960))
        return NULL;

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    for (const auto& m : MoveList<LEGAL>(pos))
    {
        OwnedPyObject moveStr(Py_BuildValue("s", UCI::move(pos, m).c_str()));
        if (!moveStr.get())
            return NULL;
        if (PyList_Append(legalMoves.get(), moveStr.get()) < 0)
            return NULL;
    }

    return legalMoves.release();

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_getFEN(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;

    int chess960 = false, sfen = false, showPromoted = false, countStarted = 0;
    if (!PyArg_ParseTuple(args, "ssO!|pppi", &variant, &fen, &PyList_Type, &moveList, &chess960, &sfen, &showPromoted, &countStarted)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    return Py_BuildValue("s", pos.fen(sfen, showPromoted, countStarted).c_str());

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_evaluate(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;

    Value result;
    if (pos.is_immediate_game_end(result))
        return Py_BuildValue("i", normalize_public_mate_score(pos, result));

    return Py_BuildValue("i", Eval::evaluate(pos));

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_givesCheck(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen,  &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    return Py_BuildValue("O", Stockfish::checked(pos) ? Py_True : Py_False);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list, move
extern "C" PyObject* pyffish_isCapture(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    Position pos;
    PyObject *moveList;
    const char *variant, *fen, *move;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!s|p", &variant, &fen, &PyList_Type, &moveList, &move, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    std::string moveStr = move;

    Move m = UCI::to_move(pos, moveStr);
    if (m == MOVE_NONE)
    {
        PyErr_SetString(PyExc_ValueError, (std::string("Invalid move '") + moveStr + "'").c_str());
        return NULL;
    }

    return Py_BuildValue("O", pos.capture(m) ? Py_True : Py_False);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_pieceToPartner(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen,  &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    return Py_BuildValue("s", pos.piece_to_partner().c_str());

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_gameResult(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    bool gameEnd;
    Value result;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;

    gameEnd = pos.is_immediate_game_end(result);
    bool noRoyalDraw = pos.count<KING>() == 0 && pos.king_type() == NO_PIECE_TYPE
                       && !pos.pseudo_royal_types() && !pos.anti_royal_types();
    if (!gameEnd && !noRoyalDraw && (has_insufficient_material(WHITE, pos) && has_insufficient_material(BLACK, pos)))
    {
        gameEnd = true;
        result = VALUE_DRAW;
    }
    if (!gameEnd && MoveList<LEGAL>(pos).size() == 0)
    {
        gameEnd = true;
        result = pos.evasion_checkers() ? pos.checkmate_value() : pos.stalemate_value();
    }
    if (!gameEnd && pos.is_optional_game_end(result))
        gameEnd = true;
    // Match the ffish.js/DLL result(): a drawn terminal with material
    // counting resolves via counting rules.
    if (gameEnd && result == VALUE_DRAW && pos.material_counting())
        result = pos.material_counting_result();

    if (gameEnd)
        result = normalize_public_mate_score(pos, result);
    else
        result = VALUE_NONE;

    return Py_BuildValue("i", result);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_isImmediateGameEnd(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    bool gameEnd;
    Value result = VALUE_NONE;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    gameEnd = pos.is_immediate_game_end(result);
    if (gameEnd)
        result = normalize_public_mate_score(pos, result);
    return Py_BuildValue("(Oi)", gameEnd ? Py_True : Py_False, result);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_isOptionalGameEnd(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    bool gameEnd;
    Value result = VALUE_NONE;
    int chess960 = false, countStarted = 0;
    if (!PyArg_ParseTuple(args, "ssO!|pi", &variant, &fen, &PyList_Type, &moveList, &chess960, &countStarted)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;
    gameEnd = pos.is_optional_game_end(result, 0, countStarted);
    if (gameEnd)
        result = normalize_public_mate_score(pos, result);
    return Py_BuildValue("(Oi)", gameEnd ? Py_True : Py_False, result);

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_hasInsufficientMaterial(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    Position pos;
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, moveList, chess960))
        return NULL;

    bool wInsufficient = has_insufficient_material(WHITE, pos);
    bool bInsufficient = has_insufficient_material(BLACK, pos);

    return Py_BuildValue("(OO)", wInsufficient ? Py_True : Py_False, bInsufficient ? Py_True : Py_False);

    PYFFISH_GUARD_END
}

// INPUT fen, variant
extern "C" PyObject* pyffish_validateFen(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ss|p", &fen, &variant, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;
    return Py_BuildValue("i", FEN::validate_fen(std::string(fen), v, chess960));

    PYFFISH_GUARD_END
}

// INPUT variant, fen, move list
extern "C" PyObject* pyffish_validatePosition(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    PyObject *moveList;
    const char *fen, *variant;
    int chess960 = false;
    if (!PyArg_ParseTuple(args, "ssO!|p", &variant, &fen, &PyList_Type, &moveList, &chess960)) {
        return NULL;
    }

    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    std::vector<std::string> moves;
    if (!py_move_list_to_vector(moveList, moves))
        return NULL;

    return Py_BuildValue("i", FEN::validate_position(std::string(fen), v, moves, chess960));

    PYFFISH_GUARD_END
}

// INPUT fen, variant
extern "C" PyObject* pyffish_getFogFEN(PyObject* self, PyObject *args) {
    PYFFISH_GUARD_BEGIN
    Position pos;
    const char *fen, *variant;

    int chess960 = false, sfen = false, showPromoted = false, countStarted = 0;
    if (!PyArg_ParseTuple(args, "ss|p", &fen, &variant, &chess960)) {
        return NULL;
    }
    const Variant* v = require_variant(variant);
    if (!v)
        return NULL;

    StateListPtr states(new std::deque<StateInfo>(1));
    if (!buildPosition(pos, states, v, fen, NULL, chess960))
    {
        return NULL;
    }

    return Py_BuildValue("s", pos.fen(sfen, showPromoted, countStarted, "-", pos.fog_area()).c_str());

    PYFFISH_GUARD_END
}

static PyMethodDef PyFFishMethods[] = {
    {"version", (PyCFunction)pyffish_version, METH_NOARGS, "Get package version."},
    {"info", (PyCFunction)pyffish_info, METH_NOARGS, "Get Stockfish version info."},
    {"variants", (PyCFunction)pyffish_variants, METH_NOARGS, "Get supported variants."},
    {"set_option", (PyCFunction)pyffish_setOption, METH_VARARGS, "Set UCI option."},
    {"load_variant_config", (PyCFunction)pyffish_loadVariantConfig, METH_VARARGS, "Load variant configuration. Returns the number of newly added variants (existing names are skipped, never replaced)."},
    {"variant_info", (PyCFunction)pyffish_variantInfo, METH_VARARGS, "Get resolved variant information as JSON."},
    {"start_fen", (PyCFunction)pyffish_startFen, METH_VARARGS, "Get starting position FEN."},
    {"two_boards", (PyCFunction)pyffish_twoBoards, METH_VARARGS, "Check if the variant is played on two boards."},
    {"captures_to_hand", (PyCFunction)pyffish_capturesToHand, METH_VARARGS, "Check if captured pieces go to hand."},
    {"get_san", (PyCFunction)pyffish_getSAN, METH_VARARGS, "Get SAN move from given FEN and UCI move."},
    {"get_san_moves", (PyCFunction)pyffish_getSANmoves, METH_VARARGS, "Get SAN movelist from given FEN and UCI movelist."},
    {"legal_moves", (PyCFunction)pyffish_legalMoves, METH_VARARGS, "Get legal moves from given FEN and movelist."},
    {"get_fen", (PyCFunction)pyffish_getFEN, METH_VARARGS, "Get resulting FEN from given FEN and movelist."},
    {"evaluate", (PyCFunction)pyffish_evaluate, METH_VARARGS, "Get static evaluation from given FEN and movelist."},
    {"gives_check", (PyCFunction)pyffish_givesCheck, METH_VARARGS, "Get check status from given FEN and movelist."},
    {"is_capture", (PyCFunction)pyffish_isCapture, METH_VARARGS, "Check if a move is a capture in the given position."},
    {"piece_to_partner", (PyCFunction)pyffish_pieceToPartner, METH_VARARGS, "Get unpromoted captured piece transferred to partner."},
    {"game_result", (PyCFunction)pyffish_gameResult, METH_VARARGS, "Get result from given FEN, considering variant end, checkmate, and stalemate."},
    {"is_immediate_game_end", (PyCFunction)pyffish_isImmediateGameEnd, METH_VARARGS, "Check if position ends the game immediately under variant rules."},
    {"is_optional_game_end", (PyCFunction)pyffish_isOptionalGameEnd, METH_VARARGS, "Check if position allows an optional game end claim."},
    {"has_insufficient_material", (PyCFunction)pyffish_hasInsufficientMaterial, METH_VARARGS, "Check for insufficient material."},
    {"validate_fen", (PyCFunction)pyffish_validateFen, METH_VARARGS, "Validate an input FEN."},
    {"validate_position", (PyCFunction)pyffish_validatePosition, METH_VARARGS, "Validate an input FEN together with a move list."},
    {"get_fog_fen", (PyCFunction)pyffish_getFogFEN, METH_VARARGS, "Get Fog of War FEN from given FEN."},
    {NULL, NULL, 0, NULL},  // sentinel
};

static void pyffish_module_free(void*) {
    if (!Threads.empty())
        Threads.set(0);
    Py_CLEAR(PyFFishError);
}

static PyModuleDef pyffishmodule = {
    PyModuleDef_HEAD_INIT,
    "pyffish",
    "Fairy-Stockfish extension module.",
    -1,
    PyFFishMethods,
    nullptr,
    nullptr,
    nullptr,
    pyffish_module_free,
};

PyMODINIT_FUNC PyInit_pyffish() {
    PyObject* module = nullptr;
    try {
    module = PyModule_Create(&pyffishmodule);
    if (!module)
        return NULL;
    auto fail = [&]() {
        Py_CLEAR(PyFFishError);
        Py_DECREF(module);
        module = nullptr;
        return static_cast<PyObject*>(NULL);
    };

    PyObject* error = PyErr_NewException("pyffish.error", NULL, NULL);
    if (!add_module_object(module, "error", error))
        return fail();
    Py_INCREF(error);
    PyFFishError = error;

    static const struct {
        const char* name;
        long value;
    } constants[] = {
        {"VALUE_MATE", VALUE_MATE},
        {"VALUE_DRAW", VALUE_DRAW},
        {"VALUE_NONE", VALUE_NONE},
        {"VALUE_INFINITE", VALUE_INFINITE},
        {"VALUE_KNOWN_WIN", VALUE_KNOWN_WIN},
        {"VALUE_MATE_IN_MAX_PLY", VALUE_MATE_IN_MAX_PLY},
        {"VALUE_MATED_IN_MAX_PLY", VALUE_MATED_IN_MAX_PLY},
        {"VALUE_TB_WIN_IN_MAX_PLY", VALUE_TB_WIN_IN_MAX_PLY},
        {"VALUE_TB_LOSS_IN_MAX_PLY", VALUE_TB_LOSS_IN_MAX_PLY},
        {"NOTATION_DEFAULT", NOTATION_DEFAULT},
        {"NOTATION_SAN", NOTATION_SAN},
        {"NOTATION_LAN", NOTATION_LAN},
        {"NOTATION_SHOGI_HOSKING", NOTATION_SHOGI_HOSKING},
        {"NOTATION_SHOGI_HODGES", NOTATION_SHOGI_HODGES},
        {"NOTATION_SHOGI_HODGES_NUMBER", NOTATION_SHOGI_HODGES_NUMBER},
        {"NOTATION_JANGGI", NOTATION_JANGGI},
        {"NOTATION_XIANGQI_WXF", NOTATION_XIANGQI_WXF},
        {"NOTATION_THAI_SAN", NOTATION_THAI_SAN},
        {"NOTATION_THAI_LAN", NOTATION_THAI_LAN},
        {"FEN_INVALID_AUTOMOVE_COUNT", FEN::FEN_INVALID_AUTOMOVE_COUNT},
        {"FEN_INVALID_VARIANT", FEN::FEN_INVALID_VARIANT},
        {"FEN_INVALID_MOVE", FEN::FEN_INVALID_MOVE},
        {"FEN_INVALID_POINTS_INFO", FEN::FEN_INVALID_POINTS_INFO},
        {"FEN_INVALID_COUNTING_RULE", FEN::FEN_INVALID_COUNTING_RULE},
        {"FEN_INVALID_CHECK_COUNT", FEN::FEN_INVALID_CHECK_COUNT},
        {"FEN_INVALID_PROMOTED_PIECE", FEN::FEN_INVALID_PROMOTED_PIECE},
        {"FEN_INVALID_NB_PARTS", FEN::FEN_INVALID_NB_PARTS},
        {"FEN_INVALID_CHAR", FEN::FEN_INVALID_CHAR},
        {"FEN_TOUCHING_KINGS", FEN::FEN_TOUCHING_KINGS},
        {"FEN_INVALID_BOARD_GEOMETRY", FEN::FEN_INVALID_BOARD_GEOMETRY},
        {"FEN_INVALID_POCKET_INFO", FEN::FEN_INVALID_POCKET_INFO},
        {"FEN_INVALID_SIDE_TO_MOVE", FEN::FEN_INVALID_SIDE_TO_MOVE},
        {"FEN_INVALID_CASTLING_INFO", FEN::FEN_INVALID_CASTLING_INFO},
        {"FEN_INVALID_EN_PASSANT_SQ", FEN::FEN_INVALID_EN_PASSANT_SQ},
        {"FEN_INVALID_NUMBER_OF_KINGS", FEN::FEN_INVALID_NUMBER_OF_KINGS},
        {"FEN_INVALID_HALF_MOVE_COUNTER", FEN::FEN_INVALID_HALF_MOVE_COUNTER},
        {"FEN_INVALID_MOVE_COUNTER", FEN::FEN_INVALID_MOVE_COUNTER},
        {"FEN_EMPTY", FEN::FEN_EMPTY},
        {"FEN_OK", FEN::FEN_OK},
    };
    for (const auto& constant : constants)
        if (!add_module_int(module, constant.name, constant.value))
            return fail();

    // initialize stockfish
    pieceMap.init();
    variants.init();
    UCI::init(Options);
    PSQT::init(variants.get(Options["UCI_Variant"]));
    Bitboards::init();
    UCI::init_variant(variants.get(Options["UCI_Variant"]));
    Position::init();
    Bitbases::init();
    Endgames::init();
    Search::init();
    Threads.set(Options["Threads"]);
    Search::clear(); // After threads are up
    Eval::NNUE::init();

    return module;
    } catch (const std::bad_alloc&) {
        if (!Threads.empty())
            Threads.set(0);
        Py_XDECREF(module);
        Py_CLEAR(PyFFishError);
        return PyErr_NoMemory();
    } catch (const std::exception& initError) {
        if (!Threads.empty())
            Threads.set(0);
        Py_XDECREF(module);
        Py_CLEAR(PyFFishError);
        PyErr_SetString(PyExc_RuntimeError, initError.what());
        return nullptr;
    } catch (...) {
        if (!Threads.empty())
            Threads.set(0);
        Py_XDECREF(module);
        Py_CLEAR(PyFFishError);
        PyErr_SetString(PyExc_RuntimeError, "Unknown error while initializing pyffish");
        return nullptr;
    }
};
