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

#include <string>
#include <sstream>
#include <limits>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <memory>

#include "apiutil.h"
#include "direction_pair.h"
#include "parser.h"
#include "piece.h"
#include "types.h"

namespace Stockfish {

namespace {
    template <typename T, size_t N>
    bool parse_named_value(const std::string& value, T& target, const std::array<std::pair<const char*, T>, N>& values) {
        const auto first = value.find_first_not_of(" \t\r\n\f\v");
        if (first == std::string::npos)
            return false;
        const auto last = value.find_last_not_of(" \t\r\n\f\v");
        const std::string trimmed = value.substr(first, last - first + 1);
        for (const auto& [name, parsed] : values)
            if (trimmed == name)
            {
                target = parsed;
                return true;
            }
        return false;
    }

    bool only_trailing_space(std::stringstream& ss) {
        ss >> std::ws;
        return ss.eof();
    }

    std::string trim(const std::string& s) {
        const auto first = s.find_first_not_of(" \t");
        if (first == std::string::npos)
            return "";
        const auto last = s.find_last_not_of(" \t");
        return s.substr(first, last - first + 1);
    }

    std::string read_piece_token(const std::string& s) {
        if (s.empty() || !Variant::is_piece_id_start(s[0]))
            return "";
        std::string token(1, s[0]);
        if (s.size() >= 2 && Variant::is_piece_id_suffix(s[1]))
            token.push_back(s[1]);
        return token;
    }

    std::pair<std::string, std::string> split_piece_entry(const std::string& value) {
        std::string s = trim(value);
        std::string token = read_piece_token(s);
        if (token.empty())
            return {"", ""};
        if (s.size() == token.size())
            return {token, ""};
        if (s[token.size()] != ':')
            return {"", ""};
        return {token, s.substr(token.size() + 1)};
    }

    bool parse_bounded_decimal(const std::string& value, int maximum, int& result) {
        if (value.empty())
            return false;
        int parsed = 0;
        for (unsigned char c : value)
        {
            int digit = c - '0';
            if (!std::isdigit(c) || parsed > maximum / 10
                || (parsed == maximum / 10 && digit > maximum % 10))
                return false;
            parsed = parsed * 10 + digit;
        }
        result = parsed;
        return true;
    }

    template <typename Apply>
    void parse_color_triplet(const Config& config, const std::string& key, Apply&& apply) {
        if (config.find(key) != config.end())
            apply(key, COLOR_NB);
        const std::string whiteKey = key + "White";
        if (config.find(whiteKey) != config.end())
            apply(whiteKey, WHITE);
        const std::string blackKey = key + "Black";
        if (config.find(blackKey) != config.end())
            apply(blackKey, BLACK);
    }

    bool parse_laser_outcome(const std::string& outcome_str, Variant::LaserOutcome& outcome, bool DoCheck, const std::string& key) {
        if (outcome_str == "D") outcome = Variant::OUTCOME_DESTROY;
        else if (outcome_str == "C") outcome = Variant::OUTCOME_DESTROY_CONTINUE;
        else if (outcome_str == "S") outcome = Variant::OUTCOME_ABSORB;
        else if (outcome_str == "T") outcome = Variant::OUTCOME_TRANSMIT;
        else if (outcome_str == "R") outcome = Variant::OUTCOME_REFLECT_RIGHT;
        else if (outcome_str == "L") outcome = Variant::OUTCOME_REFLECT_LEFT;
        else if (outcome_str == "B") outcome = Variant::OUTCOME_REFLECT_BACK;
        else if (outcome_str == "X") outcome = Variant::OUTCOME_SPLIT;
        else if (outcome_str == "F") outcome = Variant::OUTCOME_EXIT_FACE;
        else if (outcome_str == "Y") outcome = Variant::OUTCOME_SPLIT_FORWARD_RIGHT;
        else if (outcome_str == "Z") outcome = Variant::OUTCOME_SPLIT_FORWARD_LEFT;
        else if (outcome_str == "G") outcome = Variant::OUTCOME_EXIT_BACK_FACE;
        else if (outcome_str == "I" || outcome_str == "In") outcome = Variant::OUTCOME_PORTAL_IN;
        else if (outcome_str == "O" || outcome_str == "Out") outcome = Variant::OUTCOME_PORTAL_OUT;
        else if (outcome_str == "P" || outcome_str == "Bidirectional") outcome = Variant::OUTCOME_PORTAL_BIDIRECTIONAL;
        else
        {
            if (DoCheck)
                std::cerr << key << " - Invalid laser outcome: " << outcome_str << std::endl;
            return false;
        }
        return true;
    }

    // The piece type that carries royal status: the configured royal when the
    // piece set contains it, otherwise a physical KING. Mirrors the runtime
    // preference in Position::royal_piece_type() for variants such as xiangqi
    // (kingType = WAZIR) and knightmate (kingType = KNIGHT, no knights).
    PieceType royal_piece_slot(const Variant* v) {
        if (v->kingType != NO_PIECE_TYPE && (v->pieceTypes & piece_set(v->kingType)))
            return v->kingType;
        if (v->pieceTypes & piece_set(KING))
            return KING;
        return NO_PIECE_TYPE;
    }

    PieceType parse_piece_type_token(const Variant* v, const std::string& token) {
        if (token.empty())
            return NO_PIECE_TYPE;
        std::string normalized = token;
        normalized[0] = char(std::toupper(static_cast<unsigned char>(normalized[0])));
        for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
        {
            Piece white = make_piece(WHITE, pt);
            if (v->pieceToSymbol[white] == normalized || v->pieceToSymbolSynonyms[white] == normalized)
                return pt;
        }
        return NO_PIECE_TYPE;
    }

    template <bool DoCheck, typename OnParsed>
    bool parse_piece_int_map_option(const std::string& optionName,
                                    const std::string& value,
                                    const Variant* v,
                                    int target[PIECE_TYPE_NB],
                                    OnParsed&& onParsed) {
        std::string entry;
        int parsedValue = 0;
        std::stringstream ss(value);
        int parsed[PIECE_TYPE_NB];
        std::copy(target, target + PIECE_TYPE_NB, std::begin(parsed));
        bool sawEntry = false;
        while (ss >> entry)
        {
            sawEntry = true;
            auto [token, rawValue] = split_piece_entry(entry);
            PieceType pt = parse_piece_type_token(v, token);
            if (pt == NO_PIECE_TYPE || rawValue.empty())
            {
                if (DoCheck)
                    std::cerr << optionName << " - Invalid syntax." << std::endl;
                return false;
            }
            if (!parse_int_strict(rawValue, parsedValue))
            {
                if (DoCheck)
                    std::cerr << optionName << " - Invalid syntax." << std::endl;
                return false;
            }
            parsed[pt] = parsedValue;
        }
        if (!sawEntry || !only_trailing_space(ss))
        {
            if (DoCheck)
                std::cerr << optionName << " - Invalid syntax." << std::endl;
            return false;
        }
        if (!onParsed(parsed))
            return false;
        std::copy(std::begin(parsed), std::end(parsed), target);
        return true;
    }

    template <bool DoCheck>
    bool parse_non_negative_piece_int_map(const std::string& optionName,
                                          const std::string& value,
                                          const Variant* v,
                                          int target[PIECE_TYPE_NB]) {
        return parse_piece_int_map_option<DoCheck>(optionName, value, v, target, [&](int (&parsed)[PIECE_TYPE_NB]) {
            for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
            {
                if (parsed[pt] < 0)
                {
                    if (DoCheck)
                        std::cerr << optionName << " - Invalid negative value." << std::endl;
                    return false;
                }
            }
            return true;
        });
    }

    bool parse_piece_type_map(const std::string& value, const Variant* v, PieceType target[PIECE_TYPE_NB]) {
        std::string entry;
        std::stringstream ss(value);
        PieceType parsed[PIECE_TYPE_NB];
        std::copy(target, target + PIECE_TYPE_NB, std::begin(parsed));
        bool sawEntry = false;
        while (ss >> entry)
        {
            sawEntry = true;
            auto [fromToken, rawTo] = split_piece_entry(entry);
            PieceType from = parse_piece_type_token(v, fromToken);
            if (from == NO_PIECE_TYPE || rawTo.empty())
                return false;
            PieceType to = rawTo == "-" ? NO_PIECE_TYPE : parse_piece_type_token(v, rawTo);
            if (to == NO_PIECE_TYPE && rawTo != "-")
                return false;
            parsed[from] = to;
        }
        if (!sawEntry || !only_trailing_space(ss))
            return false;
        std::copy(std::begin(parsed), std::end(parsed), target);
        return true;
    }

    int parse_king_step_direction(const std::string& token) {
        // Index order matches KingDirections; see king_step_name in direction_pair.h.
        for (int i = 0; i < 8; ++i)
        {
            const char* name = king_step_name(i);
            if (token.size() != std::strlen(name))
                continue;
            bool match = true;
            for (size_t j = 0; j < token.size() && match; ++j)
                match = std::tolower(static_cast<unsigned char>(token[j]))
                     == std::tolower(static_cast<unsigned char>(name[j]));
            if (match)
                return i;
        }
        return -1;
    }

    template <bool DoCheck>
    bool parse_two_step_moves(const std::string& optionName,
                              const std::string& value,
                              const Variant* v,
                              DirectionPairSpec target[PIECE_TYPE_NB]) {
        std::string entry;
        std::stringstream ss(value);
        DirectionPairSpec parsed[PIECE_TYPE_NB];
        std::copy(target, target + PIECE_TYPE_NB, std::begin(parsed));
        bool sawEntry = false;
        while (ss >> entry)
        {
            sawEntry = true;
            auto [pieceToken, rawPairs] = split_piece_entry(entry);
            PieceType pt = parse_piece_type_token(v, pieceToken);
            if (pt == NO_PIECE_TYPE || rawPairs.empty())
            {
                if (DoCheck)
                    std::cerr << optionName << " - Invalid piece token: " << pieceToken << std::endl;
                return false;
            }

            if (rawPairs == "-")
            {
                parsed[pt] = {};
            }
            else if (rawPairs == "*")
            {
                parsed[pt].relative = ~0ULL;
            }
            else
            {
                if (rawPairs.front() == ',' || rawPairs.back() == ',')
                {
                    if (DoCheck)
                        std::cerr << optionName << " - Empty direction pair in list" << std::endl;
                    return false;
                }
                uint64_t mask = 0;
                std::stringstream pss(rawPairs);
                std::string pairToken;
                while (std::getline(pss, pairToken, ','))
                {
                    pairToken = trim(pairToken);
                    if (pairToken.empty())
                    {
                        if (DoCheck)
                            std::cerr << optionName << " - Empty direction pair in list" << std::endl;
                        return false;
                    }
                    size_t sep = pairToken.find('>');
                    if (sep == std::string::npos)
                    {
                        if (DoCheck)
                            std::cerr << optionName << " - Malformed direction pair: " << pairToken << std::endl;
                        return false;
                    }
                    std::string s1 = pairToken.substr(0, sep);
                    std::string s2 = pairToken.substr(sep + 1);
                    int d1_start = 0, d1_end = 7;
                    if (s1 != "*")
                    {
                        int d1 = parse_king_step_direction(s1);
                        if (d1 < 0)
                        {
                            if (DoCheck)
                                std::cerr << optionName << " - Invalid direction in pair: " << pairToken << std::endl;
                            return false;
                        }
                        d1_start = d1_end = d1;
                    }
                    int d2_start = 0, d2_end = 7;
                    if (s2 != "*")
                    {
                        int d2 = parse_king_step_direction(s2);
                        if (d2 < 0)
                        {
                            if (DoCheck)
                                std::cerr << optionName << " - Invalid direction in pair: " << pairToken << std::endl;
                            return false;
                        }
                        d2_start = d2_end = d2;
                    }
                    for (int d1 = d1_start; d1 <= d1_end; ++d1)
                        for (int d2 = d2_start; d2 <= d2_end; ++d2)
                            mask |= two_leg_direction_pair_bit(d1, d2);
                }
                parsed[pt].relative = mask;
            }
        }
        if (!sawEntry || !only_trailing_space(ss))
            return false;
        std::copy(std::begin(parsed), std::end(parsed), target);
        return true;
    }

    // Hook leg: [f|b|s](R|B)[range], White-relative absolute directions.
    // f = forward (N,NE,NW), b = backward (S,SE,SW), s = sideways (E,W);
    // bare R/B allows all 8. Range is a trailing max leg length (absent =
    // unlimited). The leg type restricts geometry (R orthogonal, B diagonal).
    bool parse_hook_leg(const std::string& token, int& dirBits, int& range) {
        std::string s;
        for (char c : token)
            s += char(std::tolower(static_cast<unsigned char>(c)));
        size_t i = 0;
        int filter = 0xFF;
        if (i < s.size() && (s[i] == 'f' || s[i] == 's'
            || (s[i] == 'b' && i + 1 < s.size() && (s[i + 1] == 'r' || s[i + 1] == 'b'))))
        {
            filter = s[i] == 'f' ? KingForwardDirections
                   : s[i] == 'b' ? KingBackwardDirections
                                 : KingSidewaysDirections;
            ++i;
        }
        if (i >= s.size() || (s[i] != 'r' && s[i] != 'b'))
            return false;
        int geom = s[i] == 'r' ? KingOrthogonalDirections : KingDiagonalDirections;
        ++i;
        int parsedRange = 0;
        size_t digits = 0;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])))
        {
            const int digit = s[i] - '0';
            if (parsedRange > (255 - digit) / 10)
                return false;
            parsedRange = parsedRange * 10 + digit;
            ++i;
            ++digits;
        }
        if (i != s.size())
            return false;
        dirBits = filter & geom;
        if (dirBits == 0)
            return false;
        if (digits > 0 && parsedRange <= 0)
            return false;
        range = parsedRange;
        return true;
    }

    template <bool DoCheck>
    bool parse_hook_moves(const std::string& optionName,
                          const std::string& value,
                          const Variant* v,
                          HookMoveSpec target[PIECE_TYPE_NB]) {
        std::string entry;
        std::stringstream ss(value);
        HookMoveSpec parsed[PIECE_TYPE_NB];
        std::copy(target, target + PIECE_TYPE_NB, std::begin(parsed));
        auto fail = [&](const std::string& msg, const std::string& detail) {
            if (DoCheck)
                std::cerr << optionName << " - " << msg << ": " << detail << std::endl;
            return false;
        };
        bool sawEntry = false;
        while (ss >> entry)
        {
            sawEntry = true;
            auto [pieceToken, rawSpec] = split_piece_entry(entry);
            PieceType pt = parse_piece_type_token(v, pieceToken);
            if (pt == NO_PIECE_TYPE || rawSpec.empty())
                return fail("Invalid piece token", pieceToken);

            if (rawSpec == "-")
            {
                parsed[pt] = {};
                continue;
            }

            // Hooks are single-capture bent paths; no :1|:2 suffix.
            std::string legsPart = rawSpec;
            size_t colon = rawSpec.rfind(':');
            if (colon != std::string::npos)
                return fail("Invalid hook capture limit (hook moves stop on capture; no :1|:2 suffix)", rawSpec);
            size_t dash = legsPart.find('-');
            if (dash == std::string::npos || legsPart.find('-', dash + 1) != std::string::npos)
                return fail("Malformed hook legs (expected <leg1>-<leg2>)", rawSpec);
            int bits1 = 0, range1 = 0, bits2 = 0, range2 = 0;
            if (!parse_hook_leg(trim(legsPart.substr(0, dash)), bits1, range1)
                || !parse_hook_leg(trim(legsPart.substr(dash + 1)), bits2, range2))
                return fail("Invalid hook leg (expected [f|b|s](R|B)[range])", rawSpec);
            const bool sameGeometry = bool(bits1 & KingOrthogonalDirections)
                                   == bool(bits2 & KingOrthogonalDirections);
            uint64_t mask = 0;
            for (int d1 = 0; d1 < 8; ++d1)
                if (bits1 & (1 << d1))
                    for (int d2 = 0; d2 < 8; ++d2)
                        if ((bits2 & (1 << d2))
                            && (!sameGeometry || (d2 - d1 + 8) % 8 == 2 || (d2 - d1 + 8) % 8 == 6))
                            mask |= two_leg_direction_pair_bit(d1, d2);
            if (!mask)
                return fail("Hook legs have no valid direction pairs", rawSpec);
            parsed[pt].directions.relative = mask;
            parsed[pt].firstRange = range1;
            parsed[pt].secondRange = range2;
        }
        if (!sawEntry || !only_trailing_space(ss))
            return false;
        std::copy(std::begin(parsed), std::end(parsed), target);
        return true;
    }

    bool parse_piece_set_token_string(const std::string& text, const Variant* v, PieceSet& target, bool allowAll = true, bool allowNone = true);

    bool parse_drop_piece_type_map(const std::string& value, const Variant* v, PieceSet target[PIECE_TYPE_NB]) {
        std::stringstream groups(value);
        std::string group;
        PieceSet parsed[PIECE_TYPE_NB];
        std::copy(target, target + PIECE_TYPE_NB, std::begin(parsed));
        bool sawGroup = false;
        while (std::getline(groups, group, ';'))
        {
            group = trim(group);
            if (group.empty())
                continue;
            sawGroup = true;

            std::stringstream ss(group);
            std::string head;
            if (!(ss >> head))
                return false;
            // Preserve the historical identity shorthand (for example `q`),
            // but reject colonless entries that try to map one type to others.
            const bool identityShorthand = head.find(':') == std::string::npos;
            std::string trailingToken;
            if (identityShorthand && (ss >> trailingToken))
                return false;

            auto [fromToken, rest] = split_piece_entry(head);
            PieceType from = parse_piece_type_token(v, fromToken);
            if (from == NO_PIECE_TYPE)
                return false;

            PieceSet mask = NO_PIECE_SET;
            std::string rhs = trim(rest);
            if (!rhs.empty())
            {
                if (!parse_piece_set_token_string(rhs, v, mask, true, true))
                    return false;
            }

            std::string token;
            while (ss >> token)
            {
                if (token == "-")
                {
                    mask = NO_PIECE_SET;
                    continue;
                }
                PieceType pt = parse_piece_type_token(v, token);
                if (pt == NO_PIECE_TYPE)
                    return false;
                mask |= pt;
            }

            parsed[from] = mask;
        }
        if (!sawGroup)
            return false;
        std::copy(std::begin(parsed), std::end(parsed), target);
        return true;
    }

    bool parse_piece_set_token_string(const std::string& text, const Variant* v, PieceSet& target, bool allowAll, bool allowNone) {
        std::string remaining = trim(text);
        PieceSet parsed = NO_PIECE_SET;
        if (remaining.empty())
            return false;
        if (allowAll && remaining == "*") {
            target = v->pieceTypes;
            return true;
        }
        if (allowNone && remaining == "-") {
            target = NO_PIECE_SET;
            return true;
        }
        while (!remaining.empty())
        {
            std::string token = read_piece_token(remaining);
            if (token.empty())
                return false;
            PieceType pt = parse_piece_type_token(v, token);
            if (pt == NO_PIECE_TYPE)
                return false;
            parsed |= pt;
            remaining.erase(0, token.size());
            remaining = trim(remaining);
        }
        target = parsed;
        return true;
    }

    template <typename T, typename ParseOne>
    bool parse_named_color_pair(const Config& config,
                                const std::string& whiteKey,
                                const std::string& blackKey,
                                T& whiteTarget,
                                T& blackTarget,
                                bool DoCheck,
                                ParseOne&& parseOne) {
        const auto& itWhite = config.find(whiteKey);
        if (itWhite != config.end() && !parseOne(whiteKey, itWhite->second, whiteTarget))
        {
            if (DoCheck)
                std::cerr << whiteKey << " - Invalid syntax." << std::endl;
            return false;
        }

        const auto& itBlack = config.find(blackKey);
        if (itBlack != config.end() && !parseOne(blackKey, itBlack->second, blackTarget))
        {
            if (DoCheck)
                std::cerr << blackKey << " - Invalid syntax." << std::endl;
            return false;
        }
        return true;
    }

    bool looks_like_piece_definition_value(const std::string& value) {
        auto [token, rest] = split_piece_entry(value);
        return !token.empty() && !rest.empty();
    }

    bool validate_custom_piece_betza_structure(const std::string& betza, const std::string& name) {
        int braceDepth = 0;
        int bracketDepth = 0;

        for (char ch : betza) {
            if (ch == '{')
                ++braceDepth;
            else if (ch == '}') {
                if (braceDepth == 0) {
                    std::cerr << name << " - Invalid Betza hopper parameters in '" << betza
                              << "': missing opening '{'." << std::endl;
                    return false;
                }
                --braceDepth;
            }
            else if (ch == '[')
                ++bracketDepth;
            else if (ch == ']') {
                if (bracketDepth == 0) {
                    std::cerr << name << " - Invalid Betza rider range in '" << betza
                              << "': missing opening '['." << std::endl;
                    return false;
                }
                --bracketDepth;
            }
        }

        if (braceDepth != 0) {
            std::cerr << name << " - Invalid Betza hopper parameters in '" << betza
                      << "': missing closing '}'." << std::endl;
            return false;
        }
        if (bracketDepth != 0) {
            std::cerr << name << " - Invalid Betza rider range in '" << betza
                      << "': missing closing ']'." << std::endl;
            return false;
        }
        return true;
    }

    bool parse_rank_index(const std::string& value, int& out) {
        int rank = 0;
        if (!parse_positive_int(value, rank))
            return false;
        out = rank - 1;
        return true;
    }

    bool apply_edge_insert_from_alias(const std::string& value, bool& top, bool& bottom, bool& left, bool& right) {
        std::stringstream ss(value);
        std::string token;
        bool any = false;
        while (ss >> token)
        {
            if (token == "all")
                top = bottom = left = right = true;
            else if (token == "vertical")
                top = bottom = true;
            else if (token == "horizontal")
                left = right = true;
            else if (token == "top")
                top = true;
            else if (token == "bottom")
                bottom = true;
            else if (token == "left")
                left = true;
            else if (token == "right")
                right = true;
            else
                return false;
            any = true;
        }
        return any && only_trailing_space(ss);
    }

    constexpr int MAX_PIECE_POINTS = 20;

    template <typename T> bool set(const std::string& value, T& target)
    {
        std::stringstream ss(value);
        T parsed{};
        ss >> parsed;
        if (ss.fail() || !only_trailing_space(ss))
            return false;
        target = parsed;
        return true;
    }

    template <> bool set(const std::string& value, int& target)
    {
        int parsed = 0;
        if (!parse_int_strict(value, parsed))
            return false;
        target = parsed;
        return true;
    }

    template <> bool set(const std::string& value, std::vector<int>& target)
    {
        std::stringstream ss(value);
        std::string token;
        std::vector<int> parsed;
        while (ss >> token)
        {
            int i = 0;
            if (!parse_int_strict(token, i))
                return false;
            parsed.push_back(i);
        }
        target = std::move(parsed);
        return true;
    }

    template <> bool set(const std::string& value, Rank& target) {
        int rank = 0;
        if (!parse_rank_index(value, rank))
            return false;
        Rank parsed = Rank(rank);
        if (parsed < RANK_1 || parsed > RANK_MAX)
            return false;
        target = parsed;
        return true;
    }

    template <> bool set(const std::string& value, File& target) {
        int file = 0;
        if (!parse_file_index(value, file))
            return false;
        File parsed = File(file);
        if (parsed < FILE_A || parsed > FILE_MAX)
            return false;
        target = parsed;
        return true;
    }

    template <> bool set(const std::string& value, std::string& target) {
        target = value;
        return true;
    }

    template <> bool set(const std::string& value, bool& target) {
        static constexpr auto values = std::array{
            std::pair{"true", true},
            std::pair{"false", false},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, CheckingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"true", CheckingRule::ALLOWED},
            std::pair{"false", CheckingRule::FORBIDDEN},
            std::pair{"onlyMate", CheckingRule::MATE_ONLY},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, Value& target) {
        static constexpr auto values = std::array{
            std::pair{"win", VALUE_MATE},
            std::pair{"loss", -VALUE_MATE},
            std::pair{"draw", VALUE_DRAW},
            std::pair{"none", VALUE_NONE},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, CapturingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"out", MOVE_OUT},
            std::pair{"hand", HAND},
            std::pair{"prison", PRISON},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, PushFirstColor& target) {
        static constexpr auto values = std::array{
            std::pair{"us", PUSH_US},
            std::pair{"them", PUSH_THEM},
            std::pair{"either", PUSH_EITHER},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, PushRemoval& target) {
        static constexpr auto values = std::array{
            std::pair{"none", PUSH_REMOVE_NONE},
            std::pair{"shove", PUSH_REMOVE_SHOVE},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, TrapProtection& target) {
        static constexpr auto values = std::array{
            std::pair{"none", TrapProtection::NONE},
            std::pair{"friendly-orthogonal", TrapProtection::FRIENDLY_ORTHOGONAL},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, MaterialCounting& target) {
        static constexpr auto values = std::array{
            std::pair{"janggi", JANGGI_MATERIAL},
            std::pair{"unweighted", UNWEIGHTED_MATERIAL},
            std::pair{"whitedrawodds", WHITE_DRAW_ODDS},
            std::pair{"blackdrawodds", BLACK_DRAW_ODDS},
            std::pair{"connectn", CONNECT_N_COUNT},
            std::pair{"none", NO_MATERIAL_COUNTING},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, CountingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"makruk", MAKRUK_COUNTING},
            std::pair{"cambodian", CAMBODIAN_COUNTING},
            std::pair{"asean", ASEAN_COUNTING},
            std::pair{"none", NO_COUNTING},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, ChasingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"axf", AXF_CHASING},
            std::pair{"all", ALL_ATTACKS_CHASING},
            std::pair{"none", NO_CHASING},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, EnclosingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"reversi", REVERSI},
            std::pair{"ataxx", ATAXX},
            std::pair{"quadwrangle", QUADWRANGLE},
            std::pair{"snort", SNORT},
            std::pair{"anyside", ANYSIDE},
            std::pair{"top", TOP},
            std::pair{"edge", NEAREST_EDGE},
            std::pair{"horizontal-center", HORIZONTAL_CENTER},
            std::pair{"none", NO_ENCLOSING},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, GravityRule& target) {
        static constexpr auto values = std::array{
            std::pair{"north", GRAVITY_NORTH},
            std::pair{"south", GRAVITY_SOUTH},
            std::pair{"east", GRAVITY_EAST},
            std::pair{"west", GRAVITY_WEST},
            std::pair{"none", NO_GRAVITY},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, WallingRule& target) {
        static constexpr auto values = std::array{
            std::pair{"arrow", ARROW},
            std::pair{"duck", DUCK},
            std::pair{"edge", EDGE},
            std::pair{"past", PAST},
            std::pair{"static", STATIC},
            std::pair{"none", NO_WALLING},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, HoleRule& target) {
        static constexpr auto values = std::array{
            std::pair{"past", HOLE_PAST},
            std::pair{"none", NO_HOLE},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, ColorChangeTrigger& target) {
        static constexpr auto values = std::array{
            std::pair{"capture", ColorChangeTrigger::ON_CAPTURE},
            std::pair{"non-capture", ColorChangeTrigger::ON_NON_CAPTURE},
            std::pair{"always", ColorChangeTrigger::ALWAYS},
            std::pair{"never", ColorChangeTrigger::NEVER},
            std::pair{"none", ColorChangeTrigger::NEVER},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, EnPassantPassedSquares& target) {
        static constexpr auto values = std::array{
            std::pair{"first", EnPassantPassedSquares::FIRST},
            std::pair{"last", EnPassantPassedSquares::LAST},
            std::pair{"all", EnPassantPassedSquares::ALL},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, LibertyAction& target) {
        static constexpr auto values = std::array{
            std::pair{"none", LibertyAction::NONE},
            std::pair{"remove", LibertyAction::REMOVE},
            std::pair{"forbid", LibertyAction::FORBID},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, PointsRule& target) {
        static constexpr auto values = std::array{
            std::pair{"us", POINTS_US},
            std::pair{"them", POINTS_THEM},
            std::pair{"owner", POINTS_OWNER},
            std::pair{"non-owner", POINTS_NON_OWNER},
            std::pair{"none", POINTS_NONE},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, TransferSide& target) {
        static constexpr auto values = std::array{
            std::pair{"us", TRANSFER_US},
            std::pair{"them", TRANSFER_THEM},
            std::pair{"owner", TRANSFER_OWNER},
            std::pair{"non-owner", TRANSFER_NON_OWNER},
        };
        return parse_named_value(value, target, values);
    }

    template <> bool set(const std::string& value, Bitboard& target) {
        std::string symbol;
        std::stringstream ss(value);
        Bitboard parsed = 0;
        while (!ss.eof() && ss >> symbol && symbol != "-")
        {
            if (symbol == "**")  // documented "all squares" default
            {
                parsed |= AllSquares;
                continue;
            }
            if (symbol.back() == '*') {
                if (std::isalpha(static_cast<unsigned char>(symbol[0])) && symbol.length() == 2) {
                    char file = std::tolower(static_cast<unsigned char>(symbol[0]));
                    if (File(file - 'a') > FILE_MAX) return false;
                    parsed |= file_bb(File(file - 'a'));
                } else {
                    return false;
                }
            } else if (symbol[0] == '*') {
                int rank = 0;
                if (!parse_positive_int(symbol.substr(1), rank) || Rank(rank - 1) > RANK_MAX)
                    return false;
                parsed |= rank_bb(Rank(rank - 1));
            } else if (std::isalpha(static_cast<unsigned char>(symbol[0])) && symbol.length() > 1) {
                char file = std::tolower(static_cast<unsigned char>(symbol[0]));
                int rank = 0;
                if (!parse_positive_int(symbol.substr(1), rank)
                    || Rank(rank - 1) > RANK_MAX
                    || File(file - 'a') > FILE_MAX)
                    return false;
                parsed |= square_bb(make_square(File(file - 'a'), Rank(rank - 1)));
            } else {
                return false;
            }
        }
        if (ss.fail() || !only_trailing_space(ss))
            return false;
        target = parsed;
        return true;
    }

    template <> bool set(const std::string& value, PieceTypeBitboardGroup& target) {
        // Try parsing as Bitboard first for backward compatibility
        Bitboard b;
        if (set(value, b)) {
            target = PieceTypeBitboardGroup(b);
            return true;
        }
        size_t i;
        int ParserState = -1;
        int RankNum = 0;
        int FileNum = 0;
        bool RankWildcardSeen = false;
        char PieceChar = 0;
        Bitboard board = 0x00;
        PieceTypeBitboardGroup parsedTarget = target;
        // String parser using state machine
        for (i = 0; i < value.length(); i++)
        {
            const char ch = value.at(i);
            if (ch == ' ')
            {
                continue;
            }
            if (ParserState == -1)  // Initial state, if "-" exists here then it means a null value. e.g. promotionRegion = - means no promotion region
            {
                if (ch == '-')
                {
                    for (size_t j = i + 1; j < value.length(); ++j)
                        if (!std::isspace(static_cast<unsigned char>(value[j])))
                            return false;
                    parsedTarget = PieceTypeBitboardGroup();
                    target = parsedTarget;
                    return true;
                }
                ParserState = 0;
            }
            if (ParserState == 0)  // Find piece type character
            {
                if ((ch >= 'A' && ch <= 'Z') || ch == '*')
                {
                    PieceChar = ch;
                    ParserState = 1;
                }
                else
                {
                    std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Illegal piece type character: " << ch << std::endl;
                    return false;
                }
            }
            else if (ParserState == 1)  // Find "("
            {
                if (ch == '(')
                {
                    ParserState = 2;
                }
                else
                {
                    std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Expect \"(\". Actual: " << ch << std::endl;
                    return false;
                }
            }
            else if (ParserState == 2)  //Find file
            {
                if (ch >= 'a' && ch <= 'z')
                {
                    FileNum = ch - 'a';
                    ParserState = 3;
                }
                else if (ch == '*')
                {
                    FileNum = -1;
                    ParserState = 3;
                }
                else
                {
                    std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Illegal file character: " << ch << std::endl;
                    return false;
                }
            }
            else if (ParserState == 3)  //Find rank and terminator "," or ")"
            {
                if (ch == '*')
                {
                    if (RankNum != 0 || RankWildcardSeen)
                    {
                        std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Illegal rank character: " << ch << std::endl;
                        return false;
                    }
                    RankNum = -1;
                    RankWildcardSeen = true;
                }
                else if (ch >= '0' && ch <= '9' && RankNum >= 0)
                {
                    if (RankNum > (std::numeric_limits<int>::max() - (ch - '0')) / 10)
                    {
                        std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Rank number overflow." << std::endl;
                        return false;
                    }
                    RankNum = RankNum * 10 + (ch - '0');
                }
                else if (ch == ',' || ch == ')')
                {
                    if (RankNum == 0)  // Here if RankNum==0 then it means either user declared a 0 as rank, or no rank number declared at all
                    {
                        std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Illegal rank number: " << RankNum << std::endl;
                        return false;
                    }
                    if (RankNum > 0)  //When RankNum==-1, it means a whole File.
                    {
                        RankNum--;
                    }
                    if (RankNum < -1 || RankNum > RANK_MAX)
                    {
                        std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Max rank number exceeds. Max: " << RANK_MAX << "; Actual: " << RankNum << std::endl;
                        return false;
                    }
                    else if (FileNum < -1 || FileNum > FILE_MAX)
                    {
                        std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Max file number exceeds. Max: " << FILE_MAX << "; Actual: " << FileNum << std::endl;
                        return false;
                    }
                    if (RankNum == -1 && FileNum == -1)
                    {
                        board = AllSquares;
                    }
                    else if (FileNum == -1)
                    {
                        board |= rank_bb(Rank(RankNum));
                    }
                    else if (RankNum == -1)
                    {
                        board |= file_bb(File(FileNum));
                    }
                    else
                    {
                        board |= square_bb(make_square(File(FileNum), Rank(RankNum)));
                    }
                    if (ch == ')')
                    {
                        // Repeated piece clauses (e.g. "P(a8);P(h8)") are additive.
                        parsedTarget.set(PieceChar, parsedTarget.explicitBoardOfPiece(PieceChar) | board);
                        ParserState = 4;
                    }
                    else
                    {
                        RankNum = 0;
                        FileNum = 0;
                        RankWildcardSeen = false;
                        ParserState = 2;
                    }
                }
                else
                {
                    std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Illegal rank character: " << ch << std::endl;
                    return false;
                }
            }
            else if (ParserState == 4)  // Find ";"
            {
                if (ch == ';')
                {
                    ParserState = 0;
                    RankNum = 0;
                    FileNum = 0;
                    RankWildcardSeen = false;
                    PieceChar = 0;
                    board = 0x00;
                }
                else
                {
                    std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Expects \";\"." << std::endl;
                    return false;
                }
            }
        }
        if (ParserState != 0 && ParserState != 4)
        {
            std::cerr << "At char " << i << " of PieceTypeBitboardGroup declaration: Unterminated expression." << std::endl;
            return false;
        }
        target = parsedTarget;
        return true;
    }


    template <> bool set(const std::string& value, CastlingRights& target) {
        char c;
        CastlingRights castlingRight;
        std::stringstream ss(value);
        CastlingRights parsed = NO_CASTLING;
        bool valid = true;
        while (ss >> c && c != '-')
        {
            castlingRight =  c == 'K' ? WHITE_OO
                           : c == 'Q' ? WHITE_OOO
                           : c == 'k' ? BLACK_OO
                           : c == 'q' ? BLACK_OOO
                           : NO_CASTLING;
            if (castlingRight)
                parsed = CastlingRights(parsed | castlingRight);
            else
            {
                valid = false;
                break;
            }
        }
        const bool trailingOk = only_trailing_space(ss);
        if (valid && trailingOk)
            target = parsed;
        return valid && trailingOk;
    }

    template <typename T> void set(PieceType pt, T& target) {
        target.insert(pt);
    }

    template <> void set(PieceType pt, PieceType& target) {
        target = pt;
    }

    template <> void set(PieceType pt, PieceSet& target) {
        target |= pt;
    }

    bool parse_hostage_exchanges(Variant *v, const std::string &map, bool DoCheck) {
        std::stringstream groups(map);
        std::string group;
        PieceSet parsed[PIECE_TYPE_NB];
        std::copy(v->hostageExchange, v->hostageExchange + PIECE_TYPE_NB, parsed);
        bool sawGroup = false;
        while (groups >> group)
        {
            sawGroup = true;
            if (group.find(':') == std::string::npos)
            {
                if (DoCheck)
                    std::cerr << "hostageExchange - Invalid mapping token: " << group << std::endl;
                return false;
            }
            auto [token, rest] = split_piece_entry(group);
            PieceType from = parse_piece_type_token(v, token);
            if (from == NO_PIECE_TYPE)
            {
                if (DoCheck)
                    std::cerr << "hostageExchange - Invalid piece type: " << token << std::endl;
                return false;
            }
            PieceSet mask = NO_PIECE_SET;
            std::string rhs = trim(rest);
            while (!rhs.empty())
            {
                std::string hostage = read_piece_token(rhs);
                if (hostage.empty())
                {
                    if (DoCheck)
                        std::cerr << "hostageExchange - Invalid hostage piece type in: " << group << std::endl;
                    return false;
                }
                PieceType pt = parse_piece_type_token(v, hostage);
                if (pt == NO_PIECE_TYPE)
                {
                    if (DoCheck)
                        std::cerr << "hostageExchange - Invalid hostage piece type: " << hostage << std::endl;
                    return false;
                }
                mask |= pt;
                rhs.erase(0, hostage.size());
                rhs = trim(rhs);
            }
            parsed[from] = mask;
        }
        if (!sawGroup)
        {
            if (DoCheck)
                std::cerr << "hostageExchange - Empty value is not allowed." << std::endl;
            return false;
        }
        std::copy(parsed, parsed + PIECE_TYPE_NB, v->hostageExchange);
        return true;
    }

} // namespace

template <bool DoCheck>
template <bool Current, class T> bool VariantParser<DoCheck>::parse_attribute(const std::string& key, T& target) {
    auto it = config.find(key);
    if (it != config.end())
    {
        bool valid = set(it->second, target);
        if (DoCheck && !Current)
            std::cerr << key << " - Deprecated option might be removed in future version." << std::endl;
        if (DoCheck && !valid)
        {
            std::string typeName =  std::is_same_v<T, int> ? "int"
                                  : std::is_same_v<T, Rank> ? "Rank"
                                  : std::is_same_v<T, File> ? "File"
                                   : std::is_same_v<T, bool> ? "bool"
                                   : std::is_same_v<T, CheckingRule> ? "true|false|onlyMate"
                                  : std::is_same_v<T, PieceType> ? "PieceType"
                                  : std::is_same_v<T, Value> ? "Value"
                                  : std::is_same_v<T, MaterialCounting> ? "MaterialCounting"
                                  : std::is_same_v<T, CountingRule> ? "CountingRule"
                                  : std::is_same_v<T, ChasingRule> ? "ChasingRule"
                                  : std::is_same_v<T, PointsRule> ? "PointsRule"
                                  : std::is_same_v<T, CapturingRule> ? "CapturingRule"
                                  : std::is_same_v<T, EnclosingRule> ? "EnclosingRule"
                                  : std::is_same_v<T, GravityRule> ? "GravityRule"
                                  : std::is_same_v<T, Bitboard> ? "Bitboard"
                                  : std::is_same_v<T, PieceTypeBitboardGroup> ? "PieceTypeBitboardGroup"
                                  : std::is_same_v<T, CastlingRights> ? "CastlingRights"
                                  : std::is_same_v<T, ColorChangeTrigger> ? "ColorChangeTrigger"
                                  : std::is_same_v<T, TransferSide> ? "TransferSide"
                                  : std::is_same_v<T, PushFirstColor> ? "PushFirstColor"
                                  : std::is_same_v<T, PushRemoval> ? "PushRemoval"
                                  : std::is_same_v<T, TrapProtection> ? "TrapProtection"
                                  : std::is_same_v<T, EnPassantPassedSquares> ? "EnPassantPassedSquares"
                                  : std::is_same_v<T, LibertyAction> ? "LibertyAction"
                                  : std::is_same_v<T, WallingRule> ? "WallingRule"
                                  : std::is_same_v<T, HoleRule> ? "HoleRule"
                                  : std::is_same_v<T, std::vector<int>> ? "vector<int>"
                                  : typeid(T).name();
            std::cerr << key << " - Invalid value " << it->second << " for type " << typeName << std::endl;
        }
        if (!valid)
            parseHadError = true;
        return valid;
    }
    return false;
}

template <bool DoCheck>
template <bool Current, class T> bool VariantParser<DoCheck>::parse_attribute(const std::string& key, T& target, const Variant* v) {
    auto it = config.find(key);
    if (it != config.end())
    {
        if (DoCheck && !Current)
            std::cerr << key << " - Deprecated option might be removed in future version." << std::endl;

        if constexpr (std::is_same_v<T, PieceSet>)
        {
            PieceSet parsedTarget = NO_PIECE_SET;
            // For extinctionMustAppear, '*' is an aggregate activation gate,
            // rather than the expanded set of every concrete piece type.
            bool aggregateExtinctionAppearance = key == "extinctionMustAppear" && trim(it->second) == "*";
            // For extinctionPieceTypes, '*' is the wildcard matching any piece
            // type (including future promotions), as in built-in variants
            // using piece_set(ALL_PIECES), not just current v->pieceTypes.
            bool wildcardExtinctionTypes = key.rfind("extinctionPieceTypes", 0) == 0 && trim(it->second) == "*";
            if (aggregateExtinctionAppearance || wildcardExtinctionTypes || parse_piece_set_token_string(it->second, v, parsedTarget))
            {
                if (aggregateExtinctionAppearance || wildcardExtinctionTypes)
                    parsedTarget = piece_set(ALL_PIECES);
                target = parsedTarget;
                return true;
            }
            if (DoCheck)
                std::cerr << key << " - Invalid piece type: " << it->second << std::endl;
            parseHadError = true;
            return false;
        }

        if constexpr (std::is_same_v<T, PieceType>)
        {
            if (trim(it->second) == "-")
            {
                target = NO_PIECE_TYPE;
                return true;
            }
        }

        T parsedTarget = Current ? target : T();
        std::string token;
        std::stringstream ss(it->second);
        bool sawToken = false;
        bool valid = true;
        while (ss >> token && token != "-")
        {
            sawToken = true;
            const bool wildcard = token == "*";
            PieceType pt = wildcard ? ALL_PIECES : parse_piece_type_token(v, token);
            if (pt == NO_PIECE_TYPE && !wildcard)
            {
                valid = false;
                break;
            }
            set(pt, parsedTarget);
            if constexpr (std::is_same_v<T, PieceType>)
                break;
        }
        if (DoCheck && !valid && token != "-")
            std::cerr << key << " - Invalid piece type: " << token << std::endl;
        else if ((sawToken || token == "-") && !only_trailing_space(ss))
        {
            if (DoCheck)
                std::cerr << key << " - Invalid trailing characters." << std::endl;
            parseHadError = true;
            return false;
        }

        if ((sawToken && valid) || token == "-")
        {
            target = parsedTarget;
            return true;
        }
        parseHadError = true;
        return false;
    }
    return false;
}

template <bool DoCheck>
template <typename T>
void VariantParser<DoCheck>::apply_color_setting(ColorSetting<T>& target, Color color, const T& parsed) {
    if (color == WHITE)
        target.set_color(WHITE, parsed);
    else if (color == BLACK)
        target.set_color(BLACK, parsed);
    else
        target.set_global(parsed);
}

template <bool DoCheck>
template <typename T>
void VariantParser<DoCheck>::parse_color_setting(const std::string& key, ColorSetting<T>& target) {
    parse_color_triplet(config, key, [&](const std::string& option, Color color) {
        T parsed = color == WHITE ? target.byColor[WHITE] : color == BLACK ? target.byColor[BLACK] : target.global;
        if (parse_attribute(option, parsed))
        {
            if constexpr (std::is_same_v<T, PieceTypeBitboardGroup>)
                if (key == "promotionRegion" && config.find(option)->second.find('(') != std::string::npos
                    && config.find(option)->second.find("*(") == std::string::npos)
                    parsed.clearFallback();
            apply_color_setting(target, color, parsed);
        }
    });
}

template <bool DoCheck>
template <typename T>
bool VariantParser<DoCheck>::parse_color_setting_piece(const std::string& key, ColorSetting<T>& target, const Variant* v) {
    bool ok = true;
    parse_color_triplet(config, key, [&](const std::string& option, Color color) {
        T parsed = color == WHITE ? target.byColor[WHITE] : color == BLACK ? target.byColor[BLACK] : target.global;
        if (parse_attribute(option, parsed, v))
        {
            apply_color_setting(target, color, parsed);
        }
        else
        {
            if (DoCheck)
                std::cerr << option << " - Invalid syntax." << std::endl;
            ok = false;
        }
    });
    return ok;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_color_setting_first_piece(const std::string& key, ColorSetting<PieceType>& target, const Variant* v) {
    bool ok = true;
    parse_color_triplet(config, key, [&](const std::string& option, Color color) {
        PieceType parsed = color == WHITE ? target.byColor[WHITE] : color == BLACK ? target.byColor[BLACK] : target.global;
        auto it = config.find(option);
        if (it == config.end())
            return;
        if (trim(it->second) == "-")
        {
            parsed = NO_PIECE_TYPE;
            apply_color_setting(target, color, parsed);
            return;
        }
        const std::string value = trim(it->second);
        std::string token = read_piece_token(value);
        PieceType pt = NO_PIECE_TYPE;
        if (value == "*" || !token.empty())
        {
            // Guard against a pieceless variant: lsb(NO_PIECE_SET) is UB.
            pt = value == "*" ? (v->pieceTypes ? lsb(v->pieceTypes) : NO_PIECE_TYPE)
                              : parse_piece_type_token(v, token);
            if (pt != NO_PIECE_TYPE)
            {
                parsed = pt;
                apply_color_setting(target, color, parsed);
            }
            else
            {
                if (DoCheck)
                    std::cerr << option << " - Invalid syntax." << std::endl;
                ok = false;
            }
        }
        else
        {
            if (DoCheck)
                std::cerr << option << " - Invalid syntax." << std::endl;
            ok = false;
        }
    });
    return ok;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_piece_types(Variant* v) {
    for (Color c : {WHITE, BLACK})
    {
        Bitboard region = 0;
        if (parse_attribute("mobilityRegion" + std::string(c == WHITE ? "White" : "Black"), region))
            for (PieceType pt = PAWN; pt <= KING; ++pt)
                v->mobilityRegion[c][pt] = region;
    }
    for (PieceType pt = PAWN; pt <= KING; ++pt)
    {
        if (pt == CUSTOM_PIECES_ROYAL)
            // reserved custom royal/king slot
            continue;

        // piece char
        std::string name = piece_name(pt);

        const auto& keyValue = config.find(name);
        if (keyValue != config.end())
        {
            auto [token, rest] = split_piece_entry(keyValue->second);
            const bool remove = trim(keyValue->second) == "-";
            if (remove)
                v->remove_piece(pt);
            else if (!token.empty())
                v->add_piece(pt, token);
            else
            {
                if (DoCheck)
                    std::cerr << name << " - Invalid syntax." << std::endl;
                return false;
            }

            if (remove)
            {
                if (pt == KING)
                {
                    // A removed king definition must also remove the reserved
                    // custom-royal slot used by king = <symbol>:<Betza>.
                    v->remove_piece(CUSTOM_PIECES_ROYAL);
                    v->kingType = NO_PIECE_TYPE;
                    v->castlingKingPiece = NO_PIECE_TYPE;
                }
            }
            else
            {
                // betza
                if (is_custom(pt))
                {
                    if (!rest.empty())
                    {
                        if (!validate_custom_piece_betza_structure(rest, name))
                            return false;
                        if (!validate_custom_piece_betza(rest, name, v))
                            return false;
                        v->customPiece[pt - CUSTOM_PIECES] = rest;
                        for (Color c : {WHITE, BLACK})
                            v->enPassantTypes[c] &= ~piece_set(pt);
                        // The en-passant marker is a Betza atom, not text in a parameter.
                        const std::string& betza = v->customPiece[pt - CUSTOM_PIECES];
                        bool parameter = false;
                        bool enPassant = false;
                        for (char c : betza)
                        {
                            if (c == '{' || c == '[') parameter = true;
                            else if (c == '}' || c == ']') parameter = false;
                            else if (!parameter && c == 'e') enPassant = true;
                        }
                        if (enPassant)
                        {
                            v->enPassantTypes[WHITE] |= piece_set(pt);
                            v->enPassantTypes[BLACK] |= piece_set(pt);
                        }
                    }
                    else
                    {
                        if (DoCheck)
                            std::cerr << name << " - Missing Betza move notation" << std::endl;
                        return false;
                    }
                }
                else if (pt != KING && !rest.empty())
                {
                    if (DoCheck)
                        std::cerr << name << " only supports a piece letter here. Use customPieceN = "
                                  << keyValue->second << " and remap " << name << " to that letter instead." << std::endl;
                    return false;
                }
                else if (!is_custom(pt) && !keyValue->second.empty() && keyValue->second.back() == ':')
                {
                    if (DoCheck)
                        std::cerr << name << " - Invalid syntax." << std::endl;
                    return false;
                }
                else if (pt == KING)
                {
                    if (!rest.empty())
                    {
                        if (!validate_custom_piece_betza_structure(rest, name))
                            return false;
                        if (!validate_custom_piece_betza(rest, name, v))
                            return false;
                        // custom royal piece
                        v->add_piece(CUSTOM_PIECES_ROYAL, token);
                        v->customPiece[CUSTOM_PIECES_ROYAL - CUSTOM_PIECES] = rest;
                        v->kingType = CUSTOM_PIECES_ROYAL;
                        v->castlingKingPiece[WHITE] = v->castlingKingPiece[BLACK] = CUSTOM_PIECES_ROYAL;
                    }
                    else
                    {
                        v->remove_piece(CUSTOM_PIECES_ROYAL);
                        v->kingType = KING;
                        for (Color c : {WHITE, BLACK})
                            if (v->castlingKingPiece[c] == CUSTOM_PIECES_ROYAL)
                                v->castlingKingPiece[c] = KING;
                    }
                }
            }
        }
        // mobility region
        std::string capitalizedPiece = name;
        capitalizedPiece[0] = std::toupper(static_cast<unsigned char>(capitalizedPiece[0]));
        // The "King" mobility attribute follows the piece that is actually
        // royal, so a custom royal (king = <symbol>:<Betza>) stops writing the
        // unused KING slot. Variants that keep a physical KING (xiangqi,
        // knightmate) resolve to KING and are unchanged.
        PieceType regionType = pt;
        if (pt == KING)
        {
            const PieceType royal = royal_piece_slot(v);
            if (royal != NO_PIECE_TYPE)
                regionType = royal;
        }
        for (Color c : {WHITE, BLACK})
        {
            std::string color = c == WHITE ? "White" : "Black";
            parse_attribute("mobilityRegion" + color + capitalizedPiece, v->mobilityRegion[c][regionType]);
        }
    }
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_piece_values(Variant* v) {
    for (Phase phase : {MG, EG})
    {
        const std::string optionName = phase == MG ? "pieceValueMg" : "pieceValueEg";
        const auto& pv = config.find(optionName);
        if (pv != config.end())
        {
            if (!parse_piece_int_map_option<DoCheck>(optionName, pv->second, v, v->pieceValue[phase], [](int (&)[PIECE_TYPE_NB]) {
                return true;
            }))
                return false;
        }
    }

    // piece points (for games of points, not evaluation)
    const auto& pv = config.find("piecePoints");
    if (pv != config.end())
    {
        if (!parse_piece_int_map_option<DoCheck>("piecePoints", pv->second, v, v->piecePoints, [&](int (&parsed)[PIECE_TYPE_NB]) {
            for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
            {
                int points = parsed[pt];
                if (points < 0)
                {
                    if (DoCheck)
                        std::cerr << "piecePoints - Invalid negative value: " << points << "." << std::endl;
                    return false;
                }
                else if (points > MAX_PIECE_POINTS)
                {
                    if (DoCheck)
                        std::cerr << "piecePoints - Value exceeds MAX_PIECE_POINTS (" << MAX_PIECE_POINTS << "): " << points << "." << std::endl;
                    return false;
                }
                parsed[pt] = points;
            }
            return true;
        }))
            return false;
    }
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_legacy_attributes(Variant* v) {
    // Parse deprecated values for backwards compatibility
    Rank promotionRank = RANK_8;
    if (parse_attribute<false>("promotionRank", promotionRank))
    {
        // A rank beyond the board would produce negative relative ranks
        // (and thus out-of-bounds bitboard accesses) in zone_bb.
        if (int(promotionRank) > int(v->maxRank))
        {
            if (DoCheck)
                std::cerr << "Inconsistent settings: promotionRank > maxRank." << std::endl;
            return false;
        }
        for (Color c : {WHITE, BLACK})
            v->promotionRegion[c] = zone_bb(c, promotionRank, v->maxRank);
    }
    Rank doubleStepRank = RANK_2;
    Rank doubleStepRankMin = RANK_2;
    const bool hasDoubleStepRank = parse_attribute<false>("doubleStepRank", doubleStepRank);
    const bool hasDoubleStepRankMin = parse_attribute<false>("doubleStepRankMin", doubleStepRankMin);
    if (hasDoubleStepRank || hasDoubleStepRankMin)
    {
        if (int(doubleStepRank) > int(v->maxRank))
        {
            if (DoCheck)
                std::cerr << "Inconsistent settings: doubleStepRank > maxRank." << std::endl;
            return false;
        }
        if (int(doubleStepRankMin) > int(v->maxRank))
        {
            if (DoCheck)
                std::cerr << "Inconsistent settings: doubleStepRankMin > maxRank." << std::endl;
            return false;
        }
        for (Color c : {WHITE, BLACK})
            v->doubleStepRegion[c] =   zone_bb(c, doubleStepRankMin, v->maxRank)
                                    & ~forward_ranks_bb(c, relative_rank(c, doubleStepRank, v->maxRank));
    }
    if (!parse_named_color_pair(
            config, "whiteFlag", "blackFlag",
            v->flagRegion[WHITE], v->flagRegion[BLACK], DoCheck,
            [&](const std::string&, const std::string& raw, Bitboard& target) { return set(raw, target); }))
        return false;
    parse_attribute<false>("castlingRookPiece", v->castlingRookPieces[WHITE], v);
    parse_attribute<false>("castlingRookPiece", v->castlingRookPieces[BLACK], v);
    if (!parse_named_color_pair(
            config, "whiteDropRegion", "blackDropRegion",
            v->dropRegion[WHITE], v->dropRegion[BLACK], DoCheck,
            [&](const std::string&, const std::string& raw, PieceTypeBitboardGroup& target) { return set(raw, target); }))
        return false;

    bool dropOnTop = false;
    parse_attribute<false>("dropOnTop", dropOnTop);
    if (dropOnTop) v->enclosingDrop=TOP;

    // Parse aliases
    if (!parse_color_setting_first_piece("pawnTypes", v->mainPromotionPawnType, v)) return false;
    if (!parse_color_setting_piece("pawnTypes", v->promotionPawnTypes, v)) return false;
    if (!parse_color_setting_piece("pawnTypes", v->enPassantTypes, v)) return false;
    if (!parse_color_setting_piece("pawnTypes", v->nMoveRuleTypes, v)) return false;
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_official_options(Variant* v) {
    parse_attribute("laserGame", v->laserGame);
    parse_attribute("laserDiagonal", v->laserDiagonal);
    parse_attribute("laserAutoFire", v->laserAutoFire);
    parse_attribute("laserRotationPathFilter", v->laserRotationPathFilter);
    parse_attribute("laserFireAnyRotation", v->laserFireAnyRotation);
    parse_attribute("laserFireSelectedEmitter", v->laserFireSelectedEmitter);
    parse_attribute("laserRotationRequiresAction", v->laserRotationRequiresAction);
    parse_attribute("rotationDelta", v->rotationDelta);
    parse_attribute("rotationTwoWay", v->rotationTwoWay);
    parse_attribute("laserEmitterOrientationOffset", v->laserEmitterOrientationOffset);
    auto portal_fallback = config.find("laserPortalFallback");
    if (portal_fallback != config.end())
    {
        Variant::LaserOutcome outcome;
        if (!parse_laser_outcome(portal_fallback->second, outcome, DoCheck, "laserPortalFallback")
            || outcome == Variant::OUTCOME_PORTAL_IN
            || outcome == Variant::OUTCOME_PORTAL_OUT
            || outcome == Variant::OUTCOME_PORTAL_BIDIRECTIONAL)
        {
            if (DoCheck)
                std::cerr << "laserPortalFallback must be a non-portal laser outcome." << std::endl;
            return false;
        }
        v->laserPortalFallback = outcome;
    }
    if (v->rotationDelta < 0 || v->rotationDelta > 3
        || v->laserEmitterOrientationOffset < 0 || v->laserEmitterOrientationOffset > 3)
    {
        if (DoCheck)
            std::cerr << "Laser orientation offsets must be in [0, 3]." << std::endl;
        return false;
    }
    for (Color c : {WHITE, BLACK})
    {
        const std::string key = c == WHITE ? "rotationAllowedOrientationsWhite"
                                           : "rotationAllowedOrientationsBlack";
        auto it = config.find(key);
        if (it == config.end())
            continue;
        std::istringstream iss(it->second);
        std::string entry;
        std::array<uint8_t, PIECE_TYPE_NB> allowed{};
        while (iss >> entry)
        {
            size_t colon = entry.find(':');
            if (colon == std::string::npos || colon == 0 || colon == entry.size() - 1)
            {
                if (DoCheck)
                    std::cerr << key << " - Malformed entry: " << entry << std::endl;
                return false;
            }
            PieceType base = colon == std::string::npos ? NO_PIECE_TYPE
                                                        : parse_piece_type_token(v, entry.substr(0, colon));
            std::string values = colon == std::string::npos ? "" : entry.substr(colon + 1);
            if (base == NO_PIECE_TYPE || values.empty())
            {
                if (DoCheck)
                    std::cerr << key << " - Malformed entry: " << entry << std::endl;
                return false;
            }
            for (char value : values)
            {
                if (value < '0' || value > '3')
                {
                    if (DoCheck)
                        std::cerr << key << " - Invalid orientation: " << value << std::endl;
                    return false;
                }
                allowed[base] |= uint8_t(1u << (value - '0'));
            }
        }
        // Replace, do not merge: a value that mentions a piece defines its
        // whole allowed set, otherwise a child could only widen the parent's.
        for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
            if (allowed[pt])
                v->rotationAllowedOrientations[c][pt] = allowed[pt];
    }

    for (Color c : {WHITE, BLACK})
    {
        const std::string key = c == WHITE ? "laserPromotionOrientationWhite" : "laserPromotionOrientationBlack";
        auto it = config.find(key);
        if (it == config.end())
            continue;
        std::istringstream iss(it->second);
        std::string entry;
        while (iss >> entry)
        {
            size_t colon = entry.find(':');
            PieceType pt = colon == std::string::npos ? NO_PIECE_TYPE
                                                      : parse_piece_type_token(v, entry.substr(0, colon));
            std::string orient = colon == std::string::npos ? "" : entry.substr(colon + 1);
            if (pt == NO_PIECE_TYPE || orient.size() != 1 || orient[0] < '0' || orient[0] > '3')
            {
                if (DoCheck)
                    std::cerr << key << " - Malformed entry: " << entry << std::endl;
                return false;
            }
            v->laserPromotionOrientation[c][pt] = orient[0] - '0';
            v->hasLaserPromotionOrientation[c][pt] = true;
        }
    }
    parse_attribute("orientedPieceTypes", v->orientedPieceTypes, v);
    parse_attribute("rotateAfterMove", v->rotateAfterMove);

    auto it_orients = config.find("orientationCounts");
    if (it_orients != config.end())
    {
        std::istringstream iss(it_orients->second);
        std::string entry;
        while (iss >> entry)
        {
            size_t colon = entry.find(':');
            if (colon == std::string::npos || colon == 0 || colon == entry.size() - 1)
            {
                if (DoCheck)
                    std::cerr << "orientationCounts - Malformed entry: " << entry << std::endl;
                return false;
            }
            std::string sym = entry.substr(0, colon);
            std::string count_str = entry.substr(colon + 1);
            PieceType pt = parse_piece_type_token(v, sym);
            if (pt == NO_PIECE_TYPE)
            {
                if (DoCheck)
                    std::cerr << "orientationCounts - Unknown piece symbol: " << sym << std::endl;
                return false;
            }
            int count;
            if (!parse_bounded_decimal(count_str, 4, count) || count < 1)
            {
                if (DoCheck)
                    std::cerr << "orientationCounts - Invalid orientation count: " << count_str << std::endl;
                return false;
            }
            v->orientationCounts[pt] = count;
        }
    }

    // Validate semantic references after orientation counts are known.
    for (Color c : {WHITE, BLACK})
    {
        const std::string rotationKey = c == WHITE ? "rotationAllowedOrientationsWhite"
                                                   : "rotationAllowedOrientationsBlack";
        auto rotationIt = config.find(rotationKey);
        if (rotationIt != config.end())
        {
            std::istringstream iss(rotationIt->second);
            std::string entry;
            while (iss >> entry)
            {
                size_t colon = entry.find(':');
                PieceType base = parse_piece_type_token(v, entry.substr(0, colon));
                std::string values = entry.substr(colon + 1);
                int count = v->orientationCounts[base] > 0 ? v->orientationCounts[base] : 4;
                if (!(v->orientedPieceTypes & base)
                    || std::any_of(values.begin(), values.end(), [&](char value) {
                           return value - '0' >= count;
                       }))
                {
                    if (DoCheck)
                        std::cerr << rotationKey << " - Invalid oriented piece entry: " << entry << std::endl;
                    return false;
                }
            }
        }

        const std::string promotionKey = c == WHITE ? "laserPromotionOrientationWhite"
                                                    : "laserPromotionOrientationBlack";
        auto promotionIt = config.find(promotionKey);
        if (promotionIt != config.end())
        {
            std::istringstream iss(promotionIt->second);
            std::string entry;
            while (iss >> entry)
            {
                size_t colon = entry.find(':');
                PieceType base = parse_piece_type_token(v, entry.substr(0, colon));
                int orientation = entry[colon + 1] - '0';
                int count = v->orientationCounts[base] > 0 ? v->orientationCounts[base] : 4;
                if (!(v->orientedPieceTypes & base) || orientation >= count)
                {
                    if (DoCheck)
                        std::cerr << promotionKey << " - Invalid oriented piece entry: " << entry << std::endl;
                    return false;
                }
            }
        }
    }

    parse_attribute("variantTemplate", v->variantTemplate);
    parse_attribute("nnueAlias", v->nnueAlias);
    parse_attribute("pieceToCharTable", v->pieceToCharTable);
    parse_attribute("pocketSize", v->pocketSize);
    parse_attribute("chess960", v->chess960);
    parse_attribute("twoBoards", v->twoBoards);
    parse_attribute("hexBoard", v->hexBoard);
    parse_attribute("cylindrical", v->cylindrical);
    parse_attribute("toroidal", v->toroidal);
    parse_attribute("startFen", v->startFen);
    parse_color_setting("promotionRegion", v->promotionRegion);
    parse_attribute("promotionDeclineRule", v->promotionDeclineRule);
    parse_attribute("promotionDeclineFinalRankRetryTypes", v->promotionDeclineFinalRankRetryTypes, v);
    parse_color_setting("mandatoryPromotionRegion", v->mandatoryPromotionRegion);
    // Take the first promotionPawnTypes as the main promotionPawnType
    if (!parse_color_setting_first_piece("promotionPawnTypes", v->mainPromotionPawnType, v)) return false;
    if (!parse_color_setting_piece("promotionPawnTypes", v->promotionPawnTypes, v)) return false;
    if (!parse_color_setting_piece("promotionPieceTypes", v->promotionPieceTypes, v)) return false;
    parse_attribute("sittuyinPromotion", v->sittuyinPromotion);
    parse_attribute("promotionSteal", v->promotionSteal);
    parse_attribute("promotionRequireInHand", v->promotionRequireInHand);
    parse_attribute("promotionConsumeInHand", v->promotionConsumeInHand);
    // promotion limit
    auto it_prom_limit = config.find("promotionLimit");
    if (it_prom_limit != config.end())
    {
        if (!parse_non_negative_piece_int_map<DoCheck>("promotionLimit", it_prom_limit->second, v, v->promotionLimit))
            return false;
    }
    // promoted piece types
    auto it_prom_pt = config.find("promotedPieceType");
    if (it_prom_pt != config.end())
    {
        if (!parse_piece_type_map(it_prom_pt->second, v, v->promotedPieceType))
        {
            if (DoCheck)
                std::cerr << "promotedPieceType - Invalid syntax." << std::endl;
            return false;
        }
    }
    // Automatic movement ("immortal snail"): autoMoveTarget maps an
    // auto-moving piece type to the enemy type it chases, autoMoveN sets the
    // number of normal turns before each forced automatic turn.
    parse_attribute("autoMoveN", v->autoMoveN);
    parse_attribute("autoMoveSidestep", v->autoMoveSidestep);
    auto it_auto_move_pt = config.find("autoMoveTarget");
    if (it_auto_move_pt != config.end())
    {
        if (!parse_piece_type_map(it_auto_move_pt->second, v, v->autoMoveTarget))
        {
            if (DoCheck)
                std::cerr << "autoMoveTarget - Invalid syntax." << std::endl;
            return false;
        }
    }
    // Rebuild from the final inherited target map so a child can clear an
    // inherited target with "-" without leaving a stale auto-moving type.
    v->autoMoveTypes = NO_PIECE_SET;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
        if (v->autoMoveTarget[pt] != NO_PIECE_TYPE)
            v->autoMoveTypes |= piece_set(pt);
    auto it_capture_demoted_pt = config.find("captureDemotedPieceType");
    if (it_capture_demoted_pt != config.end())
    {
        if (!parse_piece_type_map(it_capture_demoted_pt->second, v, v->captureDemotedPieceType))
        {
            if (DoCheck)
                std::cerr << "captureDemotedPieceType - Invalid syntax." << std::endl;
            return false;
        }
    }
    auto it_move_morph_pt = config.find("moveMorphPieceType");
    if (it_move_morph_pt != config.end())
    {
        if (!parse_piece_type_map(it_move_morph_pt->second, v, v->moveMorphPieceType))
        {
            if (DoCheck)
                std::cerr << "moveMorphPieceType - Invalid syntax." << std::endl;
            return false;
        }
    }
    if (!parse_gating_piece_after(v))
        return false;
    auto it_first_move_pt = config.find("firstMovePieceTypes");
    if (it_first_move_pt != config.end())
    {
        if (!parse_piece_type_map(it_first_move_pt->second, v, v->firstMovePieceType))
        {
            if (DoCheck)
                std::cerr << "firstMovePieceTypes - Invalid syntax." << std::endl;
            return false;
        }
    }
    auto it_drop_piece_types = config.find("dropPieceTypes");
    if (it_drop_piece_types != config.end())
    {
        if (!parse_drop_piece_type_map(it_drop_piece_types->second, v, v->dropPieceTypes))
        {
            if (DoCheck)
                std::cerr << "dropPieceTypes - Invalid syntax." << std::endl;
            return false;
        }
    }
    if (!parse_priority_drops(v))
        return false;
    parse_attribute("piecePromotionOnCapture", v->piecePromotionOnCapture);
    parse_color_setting("mandatoryPawnPromotion", v->mandatoryPawnPromotion);
    parse_color_setting("mandatoryPiecePromotion", v->mandatoryPiecePromotion);
    parse_attribute("pieceDemotion", v->pieceDemotion);
    parse_attribute("captureDemotion", v->captureDemotion);
    parse_attribute("blastOnCapture", v->blastOnCapture);
    parse_attribute("blastOnMove", v->blastOnMove);
    parse_attribute("blastOnSelfDestruct", v->blastOnSelfDestruct);
    parse_attribute("selfDestructTypes", v->selfDestructTypes, v);
    parse_color_setting("selfDestructRegion", v->selfDestructRegion);
    parse_attribute("gravity", v->gravity);
    parse_attribute("blastPromotion", v->blastPromotion);
    const bool hasLegacyBlastShape = config.count("blastDiagonals")
                                  || config.count("blastOrthogonals")
                                  || config.count("blastCenter");
    std::string blastPattern = v->blastPattern;
    if (parse_attribute("blastPattern", blastPattern))
    {
        blastPattern = trim(blastPattern);
        if (blastPattern == "-")
            v->blastPattern.clear();
        else
        {
            std::vector<std::pair<int, int>> offsets;
            bool includeCenter = false;
            if (hasLegacyBlastShape || !parse_blast_pattern(blastPattern, offsets, includeCenter))
            {
                if (DoCheck)
                    std::cerr << "blastPattern must use symmetric leaper atoms or tuple leapers, with an optional trailing '*', and cannot be combined with legacy blast shape options." << std::endl;
                return false;
            }
            v->blastPattern = blastPattern;
        }
    }
    else if (hasLegacyBlastShape && !v->blastPattern.empty())
    {
        if (DoCheck)
            std::cerr << "Legacy blast shape options cannot override an inherited blastPattern; set blastPattern = - to select the legacy shape." << std::endl;
        return false;
    }
    parse_attribute("blastDiagonals", v->blastDiagonals);
    parse_attribute("blastCenter", v->blastCenter);
    parse_attribute("blastOnCaptureMoverCenter", v->blastOnCaptureMoverCenter);
    parse_attribute("blastPassiveTypes", v->blastPassiveTypes, v);
    parse_attribute("blastImmuneTypes", v->blastImmuneTypes, v);
    parse_attribute("mutuallyImmuneTypes", v->mutuallyImmuneTypes, v);
    parse_attribute("deathOnCaptureTypes", v->deathOnCaptureTypes, v);
    parse_attribute("mutuallyHopIllegalTypes", v->mutuallyHopIllegalTypes, v);
    if (!parse_capture_maps(v))
        return false;
    parse_attribute("petrifyOnCaptureTypes", v->petrifyOnCaptureTypes, v);
    if (v->deathOnCaptureTypes & v->petrifyOnCaptureTypes)
    {
        if (DoCheck)
            std::cerr << "deathOnCaptureTypes and petrifyOnCaptureTypes cannot overlap." << std::endl;
        return false;
    }
    parse_attribute("petrifyOnCaptureSuppressTransfer", v->petrifyOnCaptureSuppressTransfer);
    parse_attribute("petrifyBlastPieces", v->petrifyBlastPieces);
    parse_attribute("removeConnectN", v->removeConnectN);
    if (v->removeConnectN < 0 || v->removeConnectN > int(SQUARE_NB)) {
        if (DoCheck)
            std::cerr << "removeConnectN - Value must be in range [0, " << int(SQUARE_NB) << "]." << std::endl;
        return false;
    }
    parse_attribute("removeConnectNByType", v->removeConnectNByType);
    parse_attribute("crushTurns", v->crushTurns);
    if (v->crushTurns < 0 || v->crushTurns > std::numeric_limits<int>::max() / 2) {
        if (DoCheck)
            std::cerr << "crushTurns - Value must be in range [0, " << std::numeric_limits<int>::max() / 2 << "]." << std::endl;
        return false;
    }
    parse_attribute("crushLimit", v->crushLimit);
    if (v->crushLimit < 0) {
        if (DoCheck)
            std::cerr << "crushLimit must be non-negative." << std::endl;
        return false;
    }
    parse_attribute("surroundCaptureOpposite", v->surroundCaptureOpposite);
    parse_attribute("surroundCaptureCount", v->surroundCaptureCount);
    if (v->surroundCaptureCount < 1 || v->surroundCaptureCount > int(SQUARE_NB)) {
        if (DoCheck)
            std::cerr << "surroundCaptureCount - Value must be in range [1, " << int(SQUARE_NB) << "]." << std::endl;
        return false;
    }
    parse_attribute("surroundCaptureIntervene", v->surroundCaptureIntervene);
    parse_attribute("surroundCaptureEdge", v->surroundCaptureEdge);
    parse_attribute("surroundCaptureMaxRegion", v->surroundCaptureMaxRegion);
    parse_attribute("surroundCaptureHostileRegion", v->surroundCaptureHostileRegion);
    parse_attribute("libertyCapture", v->libertyCapture);
    parse_attribute("libertySelfCapture", v->libertySelfCapture);
    parse_attribute("freezePieceTypes", v->freezePieceTypes, v);
    parse_attribute("freezeImmunePieceTypes", v->freezeImmunePieceTypes, v);
    parse_attribute("freezeDiagonals", v->freezeDiagonals);
    parse_attribute("freezeAttackedSquares", v->freezeAttackedSquares);
    parse_attribute("freezeSameType", v->freezeSameType);
    if (v->freezeSameType && !v->freezeAttackedSquares) {
        if (DoCheck)
            std::cerr << "freezeSameType requires freezeAttackedSquares." << std::endl;
        return false;
    }
    parse_attribute("trapRegion", v->trapRegion);
    parse_attribute("trapProtection", v->trapProtection);
    parse_attribute("doubleStep", v->doubleStep);
    parse_color_setting("doubleStepRegion", v->doubleStepRegion);
    parse_color_setting("tripleStepRegion", v->tripleStepRegion);
    parse_color_setting("enPassantRegion", v->enPassantRegion);
    if (!parse_color_setting_piece("enPassantTypes", v->enPassantTypes, v)) return false;
    parse_attribute("enPassantPassedSquares", v->enPassantPassedSquares);
    parse_attribute("castling", v->castling);
    parse_attribute("castlingDroppedPiece", v->castlingDroppedPiece);
    parse_attribute("castlingPromotedPiece", v->castlingPromotedPiece);
    parse_attribute("castlingIgnoreCheck", v->castlingIgnoreCheck);
    parse_attribute("castlingForbiddenPlies", v->castlingForbiddenPlies);
    parse_attribute("castlingKingsideFile", v->castlingKingsideFile);
    parse_attribute("castlingQueensideFile", v->castlingQueensideFile);
    parse_attribute("castlingRank", v->castlingRank);
    parse_attribute("castlingKingFile", v->castlingKingFile);
    if (!parse_color_setting_piece("castlingKingPiece", v->castlingKingPiece, v)) return false;
    parse_attribute("castlingRookKingsideFile", v->castlingRookKingsideFile);
    parse_attribute("castlingRookQueensideFile", v->castlingRookQueensideFile);
    if (!parse_color_setting_piece("castlingRookPieces", v->castlingRookPieces, v)) return false;
    parse_attribute("oppositeCastling", v->oppositeCastling);
    parse_attribute("checking", v->checking);
    parse_attribute("allowChecks", v->allowChecks);
    parse_attribute("royalPieceNoThroughCheck", v->royalPieceNoThroughCheck);
    parse_attribute("checkedRoyalsIgnoreFreeze", v->checkedRoyalsIgnoreFreeze);
    parse_color_setting("dropChecks", v->dropChecks);
    parse_color_setting("dropMates", v->dropMates);
    parse_color_setting("mustCapture", v->mustCapture);
    parse_color_setting("mustCaptureEnPassant", v->mustCaptureEnPassant);
    parse_attribute("rifleCapture", v->rifleCapture);
    auto it_push_strength = config.find("pushingStrength");
    if (it_push_strength != config.end())
    {
        if (!parse_non_negative_piece_int_map<DoCheck>("pushingStrength", it_push_strength->second, v, v->pushingStrength))
            return false;
    }
    auto it_pull_strength = config.find("pullingStrength");
    if (it_pull_strength != config.end())
    {
        if (!parse_non_negative_piece_int_map<DoCheck>("pullingStrength", it_pull_strength->second, v, v->pullingStrength))
            return false;
    }
    auto it_two_step = config.find("twoStepMoves");
    if (it_two_step != config.end())
    {
        if (!parse_two_step_moves<DoCheck>("twoStepMoves", it_two_step->second, v, v->twoStepMoves))
            return false;
    }
    parse_attribute("lionMoveTypes", v->lionMoveTypes, v);
    parse_attribute("lionInsignificantPieces", v->lionInsignificantPieces, v);
    parse_attribute("lionCapturingRule", v->lionCapturingRule);
    parse_attribute("lionCounterstrikeIfUnprotected", v->lionCounterstrikeIfUnprotected);
    auto it_hook = config.find("hookMoves");
    if (it_hook != config.end())
    {
        if (!parse_hook_moves<DoCheck>("hookMoves", it_hook->second, v, v->hookMoves))
            return false;
    }
    parse_attribute("pushFirstColor", v->pushFirstColor);
    parse_attribute("pushingRemoves", v->pushingRemoves);
    parse_attribute("pushChainEnemyOnly", v->pushChainEnemyOnly);
    parse_attribute("pushCaptureAgainstFriendlyBlocker", v->pushCaptureAgainstFriendlyBlocker);
    parse_attribute("pushNoImmediateReturn", v->pushNoImmediateReturn);
    parse_attribute("stepwisePushing", v->stepwisePushing);
    parse_attribute("adjacentSwapMoveTypes", v->adjacentSwapMoveTypes, v);
    parse_attribute("adjacentSwapTargetTypes", v->adjacentSwapTargetTypes, v);
    parse_attribute("adjacentSwapFriendly", v->adjacentSwapFriendly);
    parse_attribute("adjacentSwapDiagonal", v->adjacentSwapDiagonal);
    parse_attribute("adjacentSwapRequiresEmptyNeighbor", v->adjacentSwapRequiresEmptyNeighbor);
    parse_attribute("swapNoImmediateReturn", v->swapNoImmediateReturn);
    parse_attribute("swapForbiddenPlies", v->swapForbiddenPlies);
    if (!parse_edge_insert(v))
        return false;
    parse_attribute("edgeInsertOpponentEjectionLock", v->edgeInsertOpponentEjectionLock);
    parse_attribute("changingColorTrigger", v->changingColorTrigger);
    parse_attribute("changingColorPieceTypes", v->changingColorPieceTypes, v);
    parse_color_setting("selfCapture", v->selfCapture);
    if (!parse_color_setting_piece("selfCaptureTypes", v->selfCaptureTypes, v)) return false;
    parse_attribute("blastOrthogonals", v->blastOrthogonals);
    parse_attribute("blastOnSameTypeCapture", v->blastOnSameTypeCapture);
    parse_attribute("captureMorph", v->captureMorph);
    parse_attribute("rexExclusiveMorph", v->rexExclusiveMorph);
    parse_color_setting("mustDrop", v->mustDrop);
    if (!parse_color_setting_piece("mustDropType", v->mustDropType, v)) return false;
    parse_attribute("openingSwapDrop", v->openingSwapDrop);
    parse_attribute("openingSwapMirrorMainDiagonal", v->openingSwapMirrorMainDiagonal);
    parse_attribute("dropKingLast", v->dropKingLast);
    parse_attribute("openingSelfRemoval", v->openingSelfRemoval);
    parse_attribute("openingSelfRemovalAdjacentToLast", v->openingSelfRemovalAdjacentToLast);
    parse_color_setting("openingSelfRemovalRegion", v->openingSelfRemovalRegion);
    parse_attribute("pieceDrops", v->pieceDrops);
    parse_attribute("borrowOpponentDropsWhenEmpty", v->borrowOpponentDropsWhenEmpty);
    parse_attribute("virtualDrops", v->virtualDrops);
    auto it_virtual_drop_limit = config.find("virtualDropLimit");
    if (it_virtual_drop_limit != config.end())
    {
        if (!parse_non_negative_piece_int_map<DoCheck>("virtualDropLimit", it_virtual_drop_limit->second, v, v->virtualDropLimit))
            return false;
        v->virtualDropLimitEnabled = true;
    }
    parse_attribute("dropLoop", v->dropLoop);

    bool capturesToHand = false;
    if (parse_attribute<false>("capturesToHand", capturesToHand)) {
        v->captureType = capturesToHand ? HAND : MOVE_OUT;
    }

    parse_attribute("captureType", v->captureType);
    parse_attribute("captureToHandSide", v->captureToHandSide);
    parse_attribute("captureToHandTypes", v->captureToHandTypes, v);
    // hostage price
    auto it_host_p = config.find("hostageExchange");
    if (it_host_p != config.end()) {
        if (!parse_hostage_exchanges(v, it_host_p->second, DoCheck))
            return false;
    }
    parse_attribute("prisonPawnPromotion", v->prisonPawnPromotion);
    parse_attribute("firstRankPawnDrops", v->firstRankPawnDrops);
    parse_attribute("promotionZonePawnDrops", v->promotionZonePawnDrops);
    parse_attribute("enclosingDrop", v->enclosingDrop);
    parse_attribute("enclosingDropStart", v->enclosingDropStart);
    parse_color_setting("dropRegion", v->dropRegion);
    parse_attribute("sittuyinRookDrop", v->sittuyinRookDrop);
    // Legacy boolean drop aliases fold tri-state into the piece-set rules:
    // present-true adds the piece, present-false removes it, absent inherits.
    auto fold_legacy_drop_bool = [&](const std::string& boolKey, PieceType pt,
                                     ColorSetting<PieceSet>& target) {
        auto applySide = [&](Color c, bool value) {
            if (value)
                target[c] |= piece_set(pt);
            else
                target[c] &= ~piece_set(pt);
        };
        ColorSetting<bool> legacy;
        parse_color_setting(boolKey, legacy);
        if (config.find(boolKey) != config.end())
        {
            applySide(WHITE, legacy.global);
            applySide(BLACK, legacy.global);
        }
        if (config.find(boolKey + "White") != config.end())
            applySide(WHITE, legacy.byColor[WHITE]);
        if (config.find(boolKey + "Black") != config.end())
            applySide(BLACK, legacy.byColor[BLACK]);
    };
    // Legacy aliases fold first so explicit new keys win when both are present.
    fold_legacy_drop_bool("dropOppositeColoredBishop", BISHOP, v->dropOnOppositeColors);
    if (!parse_color_setting_piece("dropOnOppositeColors", v->dropOnOppositeColors, v)) return false;
    parse_attribute("dropPromoted", v->dropPromoted);
    parse_attribute("symmetricDropTypes", v->symmetricDropTypes, v);
    parse_attribute("captureDrops", v->captureDrops, v);
    if (!parse_color_setting_piece("dropNoDoubled", v->dropNoDoubled, v)) return false;
    parse_color_setting("dropNoDoubledCount", v->dropNoDoubledCount);
    for (Color c : {WHITE, BLACK})
        if (v->dropNoDoubledCount.get(c) < 0)
        {
            if (DoCheck)
                std::cerr << "dropNoDoubledCount - Invalid negative value." << std::endl;
            return false;
        }
    parse_attribute("freeDrops", v->freeDrops);
    parse_attribute("payPointsToDrop", v->payPointsToDrop);
    parse_attribute("potions", v->potions);
    parse_attribute("freezePotion", v->potionPiece[Variant::POTION_FREEZE], v);
    parse_attribute("jumpPotion", v->potionPiece[Variant::POTION_JUMP], v);
    parse_attribute("freezeCooldown", v->potionCooldown[Variant::POTION_FREEZE]);
    parse_attribute("jumpCooldown", v->potionCooldown[Variant::POTION_JUMP]);
    for (int cooldown : v->potionCooldown)
        if (cooldown < 0 || cooldown >= (1 << POTION_COOLDOWN_BITS))
        {
            if (DoCheck)
                std::cerr << "Potion cooldown must be between 0 and "
                          << ((1 << POTION_COOLDOWN_BITS) - 1) << "." << std::endl;
            return false;
        }
    if (v->potionPiece[Variant::POTION_FREEZE] != NO_PIECE_TYPE
        && v->potionPiece[Variant::POTION_FREEZE] == v->potionPiece[Variant::POTION_JUMP])
    {
        if (DoCheck)
            std::cerr << "freezePotion and jumpPotion must use different piece types." << std::endl;
        return false;
    }
    parse_attribute("potionDropOnOccupied", v->potionDropOnOccupied);
    parse_attribute("immobilityIllegal", v->immobilityIllegal);
    parse_attribute("gating", v->gating);
    parse_attribute("holeRule", v->holeRule);
    parse_attribute("wallingRule", v->wallingRule);
    parse_color_setting("walling", v->wallingSide);
    parse_color_setting("wallingRegion", v->wallingRegion);
    parse_attribute("wallOrMove", v->wallOrMove);
    parse_attribute("surroundClaimRegion", v->surroundClaimRegion);
    parse_attribute("surroundClaimPiece", v->surroundClaimPiece, v);
    parse_attribute("surroundClaimExtraTurn", v->surroundClaimExtraTurn);
    parse_attribute("gatingFromHand", v->gatingFromHand);
    parse_attribute("seirawanGating", v->seirawanGating);
    parse_attribute("commitGates", v->commitGates);
    parse_attribute("cloneMoveTypes", v->cloneMoveTypes, v);
    if (v->cloneMoveTypes & PAWN)
    {
        if (DoCheck)
            std::cerr << "cloneMoveTypes - PAWN is not supported for clone moves." << std::endl;
        return false;
    }
    parse_attribute("forcedJumpContinuation", v->forcedJumpContinuation);
    parse_attribute("forcedJumpSameDirection", v->forcedJumpSameDirection);
    parse_attribute("cambodianMoves", v->cambodianMoves);
    parse_attribute("firstMoveLoseOnCheck", v->firstMoveLoseOnCheck);
    parse_attribute("diagonalLines", v->diagonalLines);
    parse_color_setting("pass", v->pass);
    parse_color_setting("passOnStalemate", v->passOnStalemate);
    parse_attribute("doublePassEndsGame", v->doublePassEndsGame);
    parse_attribute("passUntilSetup", v->passUntilSetup);
    if (!parse_multimoves(v))
        return false;
    parse_attribute("progressiveMultimove", v->progressiveMultimove);
    parse_attribute("multimoveCheck", v->multimoveCheck);
    parse_attribute("multimoveCapture", v->multimoveCapture);
    parse_attribute("makpongRule", v->makpongRule);
    parse_attribute("flyingGeneral", v->flyingGeneral);
    parse_attribute("diagonalGeneral", v->diagonalGeneral);
    parse_attribute("soldierPromotionRank", v->soldierPromotionRank);
    parse_attribute("flipEnclosedPieces", v->flipEnclosedPieces);
    // game end
    if (!parse_color_setting_piece("nMoveRuleTypes", v->nMoveRuleTypes, v)) return false;
    parse_attribute("nMoveRule", v->nMoveRule);
    parse_attribute("nMoveRuleImmediate", v->nMoveRuleImmediate);
    parse_attribute("nMoveHardLimitRule", v->nMoveHardLimitRule);
    parse_attribute("nMoveHardLimitRuleValue", v->nMoveHardLimitRuleValue);
    parse_attribute("nFoldRule", v->nFoldRule);
    parse_attribute("nFoldRuleImmediate", v->nFoldRuleImmediate);
    parse_attribute("bareKingRule", v->bareKingRule);
    parse_attribute("bareKingExemptTypes", v->bareKingExemptTypes, v);
    parse_attribute("bareKingDeadTypes", v->bareKingDeadTypes, v);
    parse_attribute("nonRoyalDrawThreshold", v->nonRoyalDrawThreshold);
    parse_color_setting("nFoldValue", v->nFoldValue);
    // nFoldValueAbsolute folding happens in Variant::conclude() so that
    // built-in variants get the same per-color mirroring.
    parse_attribute("nFoldValueAbsolute", v->nFoldValueAbsolute);
    parse_attribute("perpetualCheckIllegal", v->perpetualCheckIllegal);
    parse_attribute("moveRepetitionIllegal", v->moveRepetitionIllegal);
    parse_attribute("samePlayerBoardRepetitionIllegalAtN", v->samePlayerBoardRepetitionIllegalAtN);
    parse_attribute("alternating2x2DropIllegal", v->alternating2x2DropIllegal);
    parse_attribute("pathwayDropRule", v->pathwayDropRule);
    parse_attribute("weakDiagonalConnect", v->weakDiagonalConnect);
    parse_attribute("reciprocalWeakConnectionDrop", v->reciprocalWeakConnectionDrop);
    parse_attribute("weakCrosscutDropIllegal", v->weakCrosscutDropIllegal);
    parse_attribute("weakConnectionNobiImpossible", v->weakConnectionNobiImpossible);
    parse_attribute("chasingRule", v->chasingRule);
    parse_color_setting("stalemateValue", v->stalemateValue);
    parse_attribute("stalematePieceCount", v->stalematePieceCount);
    parse_color_setting("checkmateValue", v->checkmateValue);
    // Legacy alias folds first so explicit dropNoCheckmate wins when both are present.
    fold_legacy_drop_bool("shogiPawnDropMateIllegal", SHOGI_PAWN, v->dropNoCheckmate);
    if (!parse_color_setting_piece("dropNoCheckmate", v->dropNoCheckmate, v)) return false;
    parse_attribute("shatarMateRule", v->shatarMateRule);
    parse_attribute("bikjangRule", v->bikjangRule);
    parse_attribute("pseudoRoyalTypes", v->pseudoRoyalTypes, v);
    parse_attribute("pseudoRoyalCount", v->pseudoRoyalCount);
    parse_attribute("pseudoRoyalValue", v->pseudoRoyalValue);
    parse_attribute("pseudoRoyalCaptureIllegal", v->pseudoRoyalCaptureIllegal);
    parse_attribute("antiRoyalTypes", v->antiRoyalTypes, v);
    parse_attribute("antiRoyalCount", v->antiRoyalCount);
    parse_attribute("antiRoyalSelfCaptureOnly", v->antiRoyalSelfCaptureOnly);
    parse_attribute("antiRoyalKingMutuallyImmune", v->antiRoyalKingMutuallyImmune);
    parse_color_setting("extinctionValue", v->extinctionValue);
    parse_attribute("extinctionClaim", v->extinctionClaim);
    parse_attribute("extinctionPseudoRoyal", v->extinctionPseudoRoyal);
    parse_attribute("dupleCheck", v->dupleCheck);
    // extinction piece types
    parse_attribute("extinctionMustAppear", v->extinctionMustAppear, v);
    if (!parse_color_setting_piece("extinctionPieceTypes", v->extinctionPieceTypes, v)) return false;
    parse_color_setting("extinctionAllPieceTypes", v->extinctionAllPieceTypes);
    parse_color_setting("extinctionPieceCount", v->extinctionPieceCount);
    parse_color_setting("extinctionOpponentPieceCount", v->extinctionOpponentPieceCount);

    // Legacy extinctionPseudoRoyal folding lives solely in Variant::conclude(),
    // which runs for parser-created variants (via check_consistency below) and
    // built-in variants (via VariantMap::add) alike.
    if (!parse_color_setting_piece("flagPiece", v->flagPieceTypes, v)) return false;
    if (!parse_color_setting_piece("flagPieceTypes", v->flagPieceTypes, v)) return false;
    parse_color_setting("flagRegion", v->flagRegion);
    parse_attribute("flagPieceCount", v->flagPieceCount);
    parse_attribute("flagPieceBlockedWin", v->flagPieceBlockedWin);
    parse_attribute("flagMove", v->flagMove);
    parse_attribute("flagPieceSafe", v->flagPieceSafe);
    parse_attribute("checkCounting", v->checkCounting);
    parse_attribute("connectN", v->connectN);
    parse_attribute("connectNForfeit", v->connectNForfeit);
    parse_attribute("connectPieceTypes", v->connectPieceTypes, v);
    parse_attribute("connectGoalByType", v->connectGoalByType);
    parse_color_setting("connectPieceGoal", v->connectPieceGoal);
    parse_attribute("connectHorizontal", v->connectHorizontal);
    parse_attribute("connectVertical", v->connectVertical);
    parse_attribute("connectDiagonal", v->connectDiagonal);
    parse_attribute("connectNorthEast", v->connectNorthEast);
    parse_attribute("connectSouthEast", v->connectSouthEast);
    parse_attribute("connect3D", v->connect3D);
    parse_attribute("connect4D", v->connect4D);
    parse_color_setting("connectRegion1", v->connectRegion1);
    parse_color_setting("connectRegion2", v->connectRegion2);
    parse_color_setting("connectRegion3", v->connectRegion3);
    parse_attribute("connectNxN", v->connectNxN);
    parse_attribute("collinearN", v->collinearN);
    parse_attribute("connectGroup", v->connectGroup);
    parse_attribute("connectValue", v->connectValue);
    parse_attribute("connectGoalSimulValueByMover", v->connectGoalSimulValueByMover);
    parse_attribute("materialCounting", v->materialCounting);
    parse_attribute("materialCountingPieceTypes", v->materialCountingPieceTypes, v);
    parse_attribute("adjudicateFullBoard", v->adjudicateFullBoard);
    parse_attribute("countingRule", v->countingRule);
    parse_attribute("castlingWins", v->castlingWins);
    parse_attribute("pointsCounting", v->pointsCounting);
    parse_attribute("pointsRuleCaptures", v->pointsRuleCaptures);
    parse_attribute("pointsGoal", v->pointsGoal);
    parse_attribute("pointsGoalValue", v->pointsGoalValue);
    parse_attribute("pointsGoalSimulValueByMover", v->pointsGoalSimulValueByMover);
    parse_attribute("pointsGoalSimulValueByMostPoints", v->pointsGoalSimulValueByMostPoints);
    if (config.find("pointsGoalSimulValueByMostPoints") == config.end())
        parse_attribute("pointsGoalSimulValue", v->pointsGoalSimulValueByMostPoints);
    else
        config.find("pointsGoalSimulValue");
    if (v->payPointsToDrop)
        v->pointsCounting = true;

    auto it_stacked_pt = config.find("stackedPieceType");
    if (it_stacked_pt != config.end())
    {
        if (!parse_piece_type_map(it_stacked_pt->second, v, v->stackedPieceType))
        {
            if (DoCheck)
                std::cerr << "stackedPieceType - Invalid syntax." << std::endl;
            return false;
        }
    }
    std::fill(std::begin(v->unstackedPieceType), std::end(v->unstackedPieceType), NO_PIECE_TYPE);
    v->stackingPieceTypes = v->stackedPieceTypes = NO_PIECE_SET;
    for (PieceType base = PAWN; base < PIECE_TYPE_NB; ++base)
    {
        PieceType result = v->stackedPieceType[base];
        if (result == NO_PIECE_TYPE)
            continue;
        if (result == base || v->stackedPieceType[result] != NO_PIECE_TYPE
            || v->unstackedPieceType[result] != NO_PIECE_TYPE)
        {
            if (DoCheck)
                std::cerr << "stackedPieceType - Result types must be distinct and unique." << std::endl;
            return false;
        }
        v->unstackedPieceType[result] = base;
        v->stackingPieceTypes |= base;
        v->stackedPieceTypes |= result;
    }

    auto it_emitters = config.find("laserEmitters");
    if (it_emitters != config.end())
    {
        bool hasPieceEmitter = false;
        std::string val = it_emitters->second;
        std::istringstream iss(val);
        std::string token;
        while (std::getline(iss, token, ','))
        {
            token = trim(token);
            if (token.rfind("piece:", 0) == 0)
            {
                if (hasPieceEmitter)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Multiple piece emitters are not supported." << std::endl;
                    return false;
                }
                hasPieceEmitter = true;
                std::string symbol = token.substr(6);
                v->emitterPieceType = parse_piece_type_token(v, symbol);
                if (v->emitterPieceType == NO_PIECE_TYPE)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Unknown piece symbol: " << symbol << std::endl;
                    return false;
                }
                if (!v->is_oriented(v->emitterPieceType))
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Piece emitter must be an oriented piece type: "
                                  << symbol << std::endl;
                    return false;
                }
            }
            else
            {
                Color explicitColor = COLOR_NB;
                if (token.rfind("white@", 0) == 0)
                    explicitColor = WHITE, token.erase(0, 6);
                else if (token.rfind("black@", 0) == 0)
                    explicitColor = BLACK, token.erase(0, 6);
                size_t colon = token.find(':');
                if (colon == std::string::npos || colon < 2)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Malformed token: " << token << std::endl;
                    return false;
                }
                std::string sq_str = token.substr(0, colon);
                std::string dir_str = token.substr(colon + 1);
                std::string rank_str = sq_str.size() > 1 ? sq_str.substr(1) : "";
                int rankNumber;
                if (sq_str.size() < 2 || sq_str[0] < 'a' || sq_str[0] > 'z'
                    || !parse_bounded_decimal(rank_str, RANK_NB, rankNumber)
                    || rankNumber < 1)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Invalid square coordinates: " << sq_str << std::endl;
                    return false;
                }
                File f = File(sq_str[0] - 'a');
                int rank = rankNumber - 1;
                if (rank < 0 || rank >= RANK_NB)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Invalid square coordinates: " << sq_str << std::endl;
                    return false;
                }
                Rank r = Rank(rank);
                if (f > v->maxFile || r > v->maxRank)
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Square out of board bounds: " << sq_str << std::endl;
                    return false;
                }
                int dir;
                if (!parse_bounded_decimal(dir_str, 3, dir))
                {
                    if (DoCheck)
                        std::cerr << "laserEmitters - Invalid direction: " << dir_str << std::endl;
                    return false;
                }
                Square sq = make_square(f, r);
                Color c = explicitColor != COLOR_NB ? explicitColor
                                                     : (rank_of(sq) > v->maxRank / 2 ? BLACK : WHITE);
                // Static emitters are additive across inheritance: child entries extend the list.
                v->staticEmitters[c].push_back(sq);
                v->staticEmitterDirs[c].push_back(v->laserDiagonal ? (dir == 0 ? NORTH_EAST : dir == 1 ? SOUTH_EAST : dir == 2 ? SOUTH_WEST : NORTH_WEST) : (dir == 0 ? NORTH : dir == 1 ? EAST : dir == 2 ? SOUTH : WEST));
            }
        }
    }

    if (!v->laserAutoFire && v->emitterPieceType == NO_PIECE_TYPE
        && (!v->staticEmitters[WHITE].empty() || !v->staticEmitters[BLACK].empty()))
    {
        if (DoCheck)
            std::cerr << "laserAutoFire = false requires a piece laser emitter." << std::endl;
        return false;
    }
    if (v->laserFireSelectedEmitter
        && (!v->staticEmitters[WHITE].empty() || !v->staticEmitters[BLACK].empty()))
    {
        if (DoCheck)
            std::cerr << "laserFireSelectedEmitter is incompatible with static laser emitters."
                      << std::endl;
        return false;
    }

    auto parse_optics = [&](const std::string& key, const std::string& val,
                            Variant::LaserOptics& optics) {
        std::istringstream iss(val);
        std::string outcome_str;
        int face = 0;
        while (std::getline(iss, outcome_str, '/'))
        {
            if (face >= 4)
            {
                if (DoCheck)
                    std::cerr << key << " - Too many laser outcome faces: expected 4." << std::endl;
                return false;
            }
            outcome_str.erase(0, outcome_str.find_first_not_of(" \t"));
            outcome_str.erase(outcome_str.find_last_not_of(" \t") + 1);
            Variant::LaserOutcome outcome;
            if (!parse_laser_outcome(outcome_str, outcome, DoCheck, key))
                return false;
            optics.outcomes[face++] = outcome;
        }
        if (face != 4)
        {
            if (DoCheck)
                std::cerr << key << " - Incomplete laser outcome faces: expected 4, got " << face << std::endl;
            return false;
        }
        return true;
    };

    // 1. Parse base piece optics (keys without ':'). A base definition covers
    // every orientation of that piece and the orientation keys below refine it.
    // Only pieces this config actually redefines are touched, so a child that
    // does not mention a piece keeps the parent's per-orientation optics.
    for (auto const& [key, val] : config)
    {
        if (key.rfind("laser_", 0) == 0 && key.find(':') == std::string::npos)
        {
            config.find(key); // marks the key as consumed for the unknown-option report
            std::string symbol = key.substr(6);
            PieceType pt = parse_piece_type_token(v, symbol);
            if (pt == NO_PIECE_TYPE)
            {
                if (DoCheck)
                    std::cerr << key << " - Unknown piece symbol: " << symbol << std::endl;
                return false;
            }
            if (!parse_optics(key, val, v->pieceOptics[pt][0]))
                return false;
            for (int orientation = 1; orientation < v->orientation_count(pt); ++orientation)
                v->pieceOptics[pt][orientation] = v->pieceOptics[pt][0];
        }
    }

    // 2. Parse explicit orientation overrides (keys with ':')
    for (auto const& [key, val] : config)
    {
        if (key.rfind("laser_", 0) == 0 && key.find(':') != std::string::npos)
        {
            config.find(key);
            std::string symbol = key.substr(6);
            size_t colon = symbol.find(':');
            std::string base_symbol = symbol.substr(0, colon);
            std::string orient_str = symbol.substr(colon + 1);
            PieceType pt = parse_piece_type_token(v, base_symbol);
            int orientation;
            if (!parse_bounded_decimal(orient_str, 3, orientation) || pt == NO_PIECE_TYPE
                || !(v->orientedPieceTypes & pt))
            {
                if (DoCheck)
                    std::cerr << key << " - Invalid oriented piece override." << std::endl;
                return false;
            }
            int count = v->orientationCounts[pt] > 0 ? v->orientationCounts[pt] : 4;
            if (orientation < 0 || orientation >= count)
            {
                if (DoCheck)
                    std::cerr << key << " - Orientation out of range: " << orientation << std::endl;
                return false;
            }
            if (!parse_optics(key, val, v->pieceOptics[pt][orientation]))
                return false;
        }
    }

    // Unknown options are diagnosed but ignored so newer configs remain usable.
    {
        const std::set<std::string>& parsedKeys = config.get_consumed_keys();
        for (const auto& it : config)
            if (parsedKeys.find(it.first) == parsedKeys.end())
            {
                std::cerr << "Unknown option ignored: " << it.first << std::endl;
                if (looks_like_piece_definition_value(it.second))
                    std::cerr << it.first << " looks like a custom piece definition. Use customPieceN = "
                              << it.second << " for new custom pieces." << std::endl;
            }
    }
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::check_consistency(Variant* v) {
    bool valid = true;

    const bool wrapsTopology = v->cylindrical || v->toroidal;
    v->rebuild_piece_symbol_maps();
    const bool hasRoyalKing = v->checking != CheckingRule::FORBIDDEN
                           && royal_piece_slot(v) != NO_PIECE_TYPE;

    // pieces
    if (DoCheck)
        for (PieceSet ps = v->pieceTypes; ps;)
        {
            PieceType pt = pop_lsb(ps);
            for (Color c : {WHITE, BLACK})
            {
                Piece pc = make_piece(c, pt);
                const std::string& symbol = v->piece_symbol(pc);
                if (symbol.empty())
                    continue;
                auto exact = v->symbolToPiece.find(symbol);
                if (exact == v->symbolToPiece.end() || exact->second != pc)
                    std::cerr << piece_name(pt) << " - Ambiguous piece symbol: " << symbol << std::endl;
            }
        }

    v->conclude(); // In preparation for the consistency checks below

    // startFen
    if (FEN::validate_fen(v->startFen, v, v->chess960) != FEN::FEN_OK)
    {
        if (DoCheck)
            std::cerr << "startFen - Invalid starting position: " << v->startFen << std::endl;
        valid = false;
    }

    // Single-royal policy: at most one actual royal per side (a physical KING
    // singleton, else a kingType singleton when no KING is present, mirroring
    // royal_piece_type()). Zero royals is unambiguous (royal-less flows handle
    // it explicitly); multiple royals must go through extinction or
    // pseudo-royal mechanisms, which keep the orthodox single-royal hot paths
    // untouched. Counts cover board and pockets.
    {
        int kingCount[COLOR_NB] = {};
        int kingTypeCount[COLOR_NB] = {};
        const bool distinctKingType = v->kingType != NO_PIECE_TYPE && v->kingType != KING;
        const std::string& startFen = v->startFen;
        const std::size_t pocketStart = startFen.find('[');
        const std::size_t boardEnd = std::min(startFen.find(' '),
                                              pocketStart == std::string::npos ? startFen.size() : pocketStart);
        for (std::size_t i = 0; i < startFen.size();)
        {
            const bool inBoard = i < boardEnd;
            const std::size_t pocketEnd = pocketStart == std::string::npos ? std::string::npos : startFen.find(']', pocketStart);
            const bool inPocket = pocketStart != std::string::npos && i > pocketStart && i < pocketEnd;
            if (!inBoard && !inPocket)
            {
                ++i;
                continue;
            }
            if (!Variant::is_piece_id_start(startFen[i]))
            {
                ++i;
                continue;
            }
            const std::string symbol = FEN::read_piece_symbol(startFen, i);
            const auto it = v->symbolToPiece.find(symbol);
            if (it == v->symbolToPiece.end())
                continue;
            const Piece pc = it->second;
            const PieceType pt = type_of(pc);
            if (pt == KING)
                kingCount[color_of(pc)]++;
            else if (distinctKingType && pt == v->kingType)
                kingTypeCount[color_of(pc)]++;
        }
        for (Color c : { WHITE, BLACK })
        {
            // Ambiguous only with multiple royal candidates: several KINGs,
            // or several kingTypes with no KING singleton to prefer (e.g.
            // twokings2 remaps kings to commoners with extinctionPseudoRoyal
            // instead).
            const bool ambiguous = kingCount[c] > 1
                                || (kingCount[c] == 0 && kingTypeCount[c] > 1);
            const bool covered = v->extinctionValue.get(c) != VALUE_NONE || v->pseudoRoyalTypes;
            if (ambiguous && !covered)
            {
                if (DoCheck)
                    std::cerr << "startFen - Expected at most one royal per side without extinction or pseudo-royal coverage." << std::endl;
                valid = false;
            }
        }
    }

    if (v->hexBoard && wrapsTopology)
    {
        if (DoCheck)
            std::cerr << "hexBoard is not supported together with cylindrical or toroidal topology." << std::endl;
        valid = false;
    }

    // pieceToCharTable
    if (DoCheck && v->pieceToCharTable != "-")
    {
        const std::string fenBoard = v->startFen.substr(0, v->startFen.find(' '));
        std::stringstream ss(v->pieceToCharTable);
        char token;
        while (ss >> token)
            if (std::isalpha(static_cast<unsigned char>(token))
                && v->pieceToChar.find(std::toupper(static_cast<unsigned char>(token))) == std::string::npos)
                std::cerr << "pieceToCharTable - Invalid piece type: " << token << std::endl;
        for (PieceSet ps = v->pieceTypes; ps;)
        {
            PieceType pt = pop_lsb(ps);
            char ptl = std::tolower(static_cast<unsigned char>(v->pieceToChar[pt]));
            if (v->pieceToCharTable.find(ptl) == std::string::npos && fenBoard.find(ptl) != std::string::npos)
                std::cerr << "pieceToCharTable - Missing piece type: " << ptl << std::endl;
            char ptu = std::toupper(static_cast<unsigned char>(v->pieceToChar[pt]));
            if (v->pieceToCharTable.find(ptu) == std::string::npos && fenBoard.find(ptu) != std::string::npos)
                std::cerr << "pieceToCharTable - Missing piece type: " << ptu << std::endl;
        }
    }

    // Contradictory options
    if (v->checking != CheckingRule::ALLOWED && v->checkCounting)
    {
        if (DoCheck)
            std::cerr << "checkCounting=true requires checking=true." << std::endl;
        valid = false;
    }
    if (v->checking == CheckingRule::MATE_ONLY && v->allowChecks)
    {
        if (DoCheck)
            std::cerr << "checking=onlyMate requires allowChecks=false: mate is defined by legal replies." << std::endl;
        valid = false;
    }
    if ((v->autoMoveN != 0) != bool(v->autoMoveTypes) || v->autoMoveN < 0)
    {
        if (DoCheck)
            std::cerr << "autoMoveTarget and a positive autoMoveN must be specified together." << std::endl;
        valid = false;
    }
    // Movement phases range over [0, autoMoveN] with an exact Zobrist key each.
    if (v->autoMoveN > 511)
    {
        if (DoCheck)
            std::cerr << "autoMoveN must not exceed 511." << std::endl;
        valid = false;
    }
    for (PieceSet ps = v->autoMoveTypes; ps;)
    {
        PieceType pt = pop_lsb(ps);
        if (pt != KING && pt != COMMONER
            && (!is_custom(pt) || v->customPiece[pt - CUSTOM_PIECES] != "K"))
        {
            if (DoCheck)
                std::cerr << "autoMoveTarget requires king movement (K) for every auto-moving type." << std::endl;
            valid = false;
        }
    }
    if (v->autoMoveTypes)
    {
        if (popcount(v->autoMoveTypes) != 1)
        {
            if (DoCheck)
                std::cerr << "autoMoveTarget supports one auto-moving piece type per variant." << std::endl;
            valid = false;
        }
        bool createsAutoMover = v->captureType != MOVE_OUT || v->captureMorph
                             || v->promotionSteal || v->flipEnclosedPieces != NO_ENCLOSING
                             || v->borrowOpponentDropsWhenEmpty
                             || bool(v->cloneMoveTypes & v->autoMoveTypes)
                             || v->freeDrops || v->twoBoards
                             || (v->changingColorPieceTypes & v->autoMoveTypes)
                             || (v->edgeInsertTypes & v->autoMoveTypes)
                             || (v->surroundClaimPiece != NO_PIECE_TYPE
                                 && (v->autoMoveTypes & piece_set(v->surroundClaimPiece)));
        for (Color c : {WHITE, BLACK})
            createsAutoMover |= bool(v->promotionPieceTypes[c] & v->autoMoveTypes);
        for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
            createsAutoMover |= (v->promotedPieceType[pt] != NO_PIECE_TYPE
                                 && (v->autoMoveTypes & piece_set(v->promotedPieceType[pt])))
                             || (v->moveMorphPieceType[pt] != NO_PIECE_TYPE
                                 && (v->autoMoveTypes & piece_set(v->moveMorphPieceType[pt])));
        if (createsAutoMover)
        {
            if (DoCheck)
                std::cerr << "autoMove is incompatible with piece creation, cloning, freeDrops, or twoBoards rules." << std::endl;
            valid = false;
        }
    }
    // A forced automatic turn replaces the whole turn, so it cannot satisfy
    // royal check-evasion obligations: automove games with royal kings must
    // be king-capture games.
    if (v->autoMoveTypes && v->kingType != NO_PIECE_TYPE && !v->allowChecks)
    {
        if (DoCheck)
            std::cerr << "autoMove with royal kings requires allowChecks=true: forced turns cannot satisfy check-evasion obligations." << std::endl;
        valid = false;
    }
    // Intermediate jump-chain moves are not completed turns, so the two
    // counters cannot share a turn cycle.
    if (v->autoMoveTypes && v->forcedJumpContinuation)
    {
        if (DoCheck)
            std::cerr << "autoMove cannot be combined with forcedJumpContinuation." << std::endl;
        valid = false;
    }
    if (v->autoMoveTypes && (!v->multimoves.empty() || v->progressiveMultimove
                             || v->surroundClaimExtraTurn))
    {
        if (DoCheck)
            std::cerr << "autoMove requires alternating turns without extra-turn rules." << std::endl;
        valid = false;
    }
    // Contradictory adjudication: pseudo-royal loss precedes extinction, so
    // overlapping targets with different results are ambiguous.
    if (v->pseudoRoyalValue != VALUE_NONE && v->pseudoRoyalTypes)
        for (Color c : { WHITE, BLACK })
            if (v->extinctionValue.get(c) != VALUE_NONE
                && v->extinctionValue.get(c) != v->pseudoRoyalValue
                && (v->extinctionPieceTypes.get(c) & v->pseudoRoyalTypes))
            {
                if (DoCheck)
                    std::cerr << "extinctionPieceTypes overlaps pseudoRoyalTypes with a different result." << std::endl;
                valid = false;
            }
    if (DoCheck && v->checking == CheckingRule::FORBIDDEN && v->allowChecks)
        std::cerr << "checking=false with allowChecks=true is unusual: king safety is disabled, so the no-check rule will not constrain legality." << std::endl;
    if (DoCheck && v->progressiveMultimove && !v->multimoves.empty())
        std::cerr << "progressiveMultimove ignores multimoves sequence." << std::endl;
    for (Color c : {WHITE, BLACK})
    {
        std::stringstream ss(v->connectPieceGoal[c]);
        std::string token;
        while (ss >> token)
            if (parse_piece_type_token(v, token) == NO_PIECE_TYPE)
            {
                if (DoCheck)
                    std::cerr << "connectPieceGoal" << (c == WHITE ? "White" : "Black")
                              << " - Invalid piece type: " << token << std::endl;
                valid = false;
                break;
            }
    }
    if (v->castling && v->castlingRank > v->maxRank)
    {
        if (DoCheck)
            std::cerr << "Inconsistent settings: castlingRank > maxRank." << std::endl;
        valid = false;
    }
    if (v->castling && v->castlingQueensideFile > v->castlingKingsideFile)
    {
        if (DoCheck)
            std::cerr << "Inconsistent settings: castlingQueensideFile > castlingKingsideFile." << std::endl;
        valid = false;
    }
    if (v->castling)
    {
        int kingFile = int(v->castlingKingFile);
        int kingSide = int(v->castlingKingsideFile);
        int queenSide = int(v->castlingQueensideFile);
        if (std::abs(kingSide - kingFile) <= 1 || std::abs(queenSide - kingFile) <= 1)
        {
            if (DoCheck)
            std::cerr << "Castling destination is adjacent to castlingKingFile; some GUIs/protocols may not distinguish castling from a normal king move." << std::endl;
        }
        // Upstream keys: diagnose board-impossible files without rejecting.
        // Defaults are inherited (e.g. small boards keeping chess files
        // with castling inert), so only explicitly configured values are
        // diagnosed. Rook files additionally default to a FILE_MAX sentinel.
        if (DoCheck)
        {
            if (config.find("castlingKingFile") != config.end()
                && kingFile > int(v->maxFile))
                std::cerr << "castlingKingFile is outside the board." << std::endl;
            if (config.find("castlingKingsideFile") != config.end()
                && kingSide > int(v->maxFile))
                std::cerr << "castlingKingsideFile is outside the board." << std::endl;
            if (config.find("castlingQueensideFile") != config.end()
                && queenSide > int(v->maxFile))
                std::cerr << "castlingQueensideFile is outside the board." << std::endl;
            if (config.find("castlingRookKingsideFile") != config.end()
                && int(v->castlingRookKingsideFile) > int(v->maxFile))
                std::cerr << "castlingRookKingsideFile is outside the board." << std::endl;
            if (config.find("castlingRookQueensideFile") != config.end()
                && int(v->castlingRookQueensideFile) > int(v->maxFile))
                std::cerr << "castlingRookQueensideFile is outside the board." << std::endl;
        }
    }
    // Upstream key: a promotion rank beyond the board is unreachable.
    if (DoCheck && int(v->soldierPromotionRank) > int(v->maxRank))
        std::cerr << "soldierPromotionRank is outside the board." << std::endl;
    if (v->connect3D && v->connect4D)
    {
        if (DoCheck)
            std::cerr << "connect3D and connect4D are mutually exclusive." << std::endl;
        valid = false;
    }
    if (v->nMoveRule < 0
        // Consumers compute 2 * nMoveRule (game-end adjudication) and up to
        // 10 * (2 * nMoveRule - rule50) (material counting scaling); Eval::evaluate()
        // widens its v * (2 * nMoveRule - rule50) damping product to int64_t, so
        // keeping nMoveRule <= INT_MAX / 20 keeps every 32-bit int operand in range.
        || v->nMoveRule > std::numeric_limits<int>::max() / 20)
    {
        if (DoCheck)
            std::cerr << "nMoveRule must be between 0 and "
                      << std::numeric_limits<int>::max() / 20 << "." << std::endl;
        valid = false;
    }
    if (v->nMoveRuleImmediate < 0
        || v->nMoveRuleImmediate > std::numeric_limits<int>::max() / 20)
    {
        if (DoCheck)
            std::cerr << "nMoveRuleImmediate must be between 0 and "
                      << std::numeric_limits<int>::max() / 20 << "." << std::endl;
        valid = false;
    }
    if (v->nFoldRule < 0)
    {
        if (DoCheck)
            std::cerr << "nFoldRule cannot be negative." << std::endl;
        valid = false;
    }
    if (v->nFoldRuleImmediate < 0)
    {
        if (DoCheck)
            std::cerr << "nFoldRuleImmediate cannot be negative." << std::endl;
        valid = false;
    }
    // These results feed directly into game adjudication and search scores,
    // where VALUE_NONE has no valid meaning. Reject it here instead of
    // working around it at every use site. extinctionValue and
    // pseudoRoyalValue keep "none" as their documented "disabled" state.
    auto result_has_none = [](const ColorSetting<Value>& setting) {
        return setting.global == VALUE_NONE
            || setting.byColor[WHITE] == VALUE_NONE
            || setting.byColor[BLACK] == VALUE_NONE;
    };
    if (result_has_none(v->stalemateValue))
    {
        if (DoCheck)
            std::cerr << "stalemateValue cannot be none." << std::endl;
        valid = false;
    }
    if (result_has_none(v->checkmateValue))
    {
        if (DoCheck)
            std::cerr << "checkmateValue cannot be none." << std::endl;
        valid = false;
    }
    if (result_has_none(v->nFoldValue))
    {
        if (DoCheck)
            std::cerr << "nFoldValue cannot be none." << std::endl;
        valid = false;
    }
    if (v->connectValue == VALUE_NONE)
    {
        if (DoCheck)
            std::cerr << "connectValue cannot be none." << std::endl;
        valid = false;
    }
    if (v->pointsGoalValue == VALUE_NONE)
    {
        if (DoCheck)
            std::cerr << "pointsGoalValue cannot be none." << std::endl;
        valid = false;
    }
    if (v->pointsGoalSimulValueByMostPoints == VALUE_NONE)
    {
        if (DoCheck)
            std::cerr << "pointsGoalSimulValueByMostPoints cannot be none." << std::endl;
        valid = false;
    }
    if (v->nMoveHardLimitRuleValue == VALUE_NONE)
    {
        if (DoCheck)
            std::cerr << "nMoveHardLimitRuleValue cannot be none." << std::endl;
        valid = false;
    }
    if (v->nonRoyalDrawThreshold < 0)
    {
        if (DoCheck)
            std::cerr << "nonRoyalDrawThreshold must be non-negative." << std::endl;
        valid = false;
    }
    if (v->nMoveHardLimitRule < 0)
    {
        if (DoCheck)
            std::cerr << "nMoveHardLimitRule must be non-negative." << std::endl;
        valid = false;
    }
    if (v->castlingForbiddenPlies < 0)
    {
        if (DoCheck)
            std::cerr << "castlingForbiddenPlies must be non-negative." << std::endl;
        valid = false;
    }
    if (v->swapForbiddenPlies < 0)
    {
        if (DoCheck)
            std::cerr << "swapForbiddenPlies must be non-negative." << std::endl;
        valid = false;
    }
    const int boardFiles = int(v->maxFile) + 1;
    const int boardRanks = int(v->maxRank) + 1;
    if (v->connectN < 0 || v->connectN > std::max(boardFiles, boardRanks))
    {
        if (DoCheck)
            std::cerr << "connectN must be between 0 and the largest board dimension." << std::endl;
        valid = false;
    }
    if (v->connectNForfeit != 0
        && (v->connectNForfeit < 2
            || v->connectNForfeit >= v->connectN
            || v->connectNForfeit > std::max(boardFiles, boardRanks)))
    {
        if (DoCheck)
            std::cerr << "connectNForfeit must be at least 2 and less than connectN." << std::endl;
        valid = false;
    }
    if (v->connectNxN < -1 || v->connectNxN > std::min(boardFiles, boardRanks))
    {
        if (DoCheck)
            std::cerr << "connectNxN must be -1, 0, or no larger than the smallest board dimension." << std::endl;
        valid = false;
    }
    if (v->connect3D
        && !((v->connectN == 3 && (int(v->maxFile) + 1) == 3 && (int(v->maxRank) + 1) == 9)
          || (v->connectN == 4 && (int(v->maxFile) + 1) == 8 && (int(v->maxRank) + 1) == 8)))
    {
        if (DoCheck)
            std::cerr << "connect3D currently requires either connectN = 3 on a 3x9 board or connectN = 4 on an 8x8 board." << std::endl;
        valid = false;
    }
    if (v->connect4D
        && !(v->connectN >= 3
          && (int(v->maxFile) + 1) == v->connectN * v->connectN
          && (int(v->maxRank) + 1) == v->connectN * v->connectN))
    {
        if (DoCheck)
            std::cerr << "connect4D currently requires a square board of size connectN^2 with connectN >= 3." << std::endl;
        valid = false;
    }
    if (wrapsTopology && (v->connect3D || v->connect4D))
    {
        if (DoCheck)
            std::cerr << "Wrapped boards do not support connect3D/connect4D win conditions." << std::endl;
        valid = false;
    }
    if (v->connectGroup < -1)
    {
        if (DoCheck)
            std::cerr << "connectGroup must be -1, 0, or a positive group size." << std::endl;
        valid = false;
    }
    // FSX-only key: a group larger than the board can never connect.
    if (v->connectGroup > boardFiles * boardRanks)
    {
        if (DoCheck)
            std::cerr << "connectGroup is larger than the board." << std::endl;
        valid = false;
    }
    // FSX-only key: mirror the connectN line bound for removals.
    if (v->removeConnectN > std::max(boardFiles, boardRanks))
    {
        if (DoCheck)
            std::cerr << "removeConnectN is larger than the largest board dimension." << std::endl;
        valid = false;
    }
    if (v->pocketSize < 0)
    {
        if (DoCheck)
            std::cerr << "pocketSize must be non-negative." << std::endl;
        valid = false;
    }
    if (v->pointsGoal < 0)
    {
        if (DoCheck)
            std::cerr << "pointsGoal must be non-negative." << std::endl;
        valid = false;
    }
    if (v->collinearN < 0)
    {
        if (DoCheck)
            std::cerr << "collinearN must be non-negative." << std::endl;
        valid = false;
    }
    // Upstream key: a line longer than the board can never be arranged.
    if (DoCheck && v->collinearN > std::max(boardFiles, boardRanks))
        std::cerr << "collinearN is larger than the largest board dimension." << std::endl;
    if (v->flagPieceCount < 0)
    {
        if (DoCheck)
            std::cerr << "flagPieceCount must be non-negative." << std::endl;
        valid = false;
    }
    if (v->samePlayerBoardRepetitionIllegalAtN < 0)
    {
        if (DoCheck)
            std::cerr << "samePlayerBoardRepetitionIllegalAtN must be non-negative." << std::endl;
        valid = false;
    }
    if (v->antiRoyalCount < 0)
    {
        if (DoCheck)
            std::cerr << "antiRoyalCount must be non-negative." << std::endl;
        valid = false;
    }
    if (v->pseudoRoyalCount < 0)
    {
        if (DoCheck)
            std::cerr << "pseudoRoyalCount must be non-negative." << std::endl;
        valid = false;
    }
    if (v->extinctionPieceCount[WHITE] < 0 || v->extinctionPieceCount[BLACK] < 0)
    {
        if (DoCheck)
            std::cerr << "extinctionPieceCount must be non-negative." << std::endl;
        valid = false;
    }
    if (v->extinctionOpponentPieceCount[WHITE] < 0 || v->extinctionOpponentPieceCount[BLACK] < 0)
    {
        if (DoCheck)
            std::cerr << "extinctionOpponentPieceCount must be non-negative." << std::endl;
        valid = false;
    }
    // Check for limitations
    if ((v->pieceDrops || v->freeDrops) && v->wallingRule != NO_WALLING)
    {
        if (DoCheck)
            std::cerr << "pieceDrops and any walling are incompatible." << std::endl;
        valid = false;
    }
    if ((v->libertyCapture != LibertyAction::NONE
      || v->libertySelfCapture != LibertyAction::NONE)
        && (!v->pieceDrops
            || v->captureDrops
            || v->symmetricDropTypes
            || v->openingSwapDrop
            || v->selfCapture
            || v->selfCaptureTypes != NO_PIECE_SET
            || v->selfCapture.get(WHITE)
            || v->selfCapture.get(BLACK)
            || v->selfCaptureTypes.get(WHITE) != NO_PIECE_SET
            || v->selfCaptureTypes.get(BLACK) != NO_PIECE_SET))
    {
        if (DoCheck)
            std::cerr << "libertyCapture/libertySelfCapture require ordinary single-piece drops onto empty squares." << std::endl;
        valid = false;
    }
    if (v->edgeInsertTypes && !v->pieceDrops)
    {
        if (DoCheck)
            std::cerr << "edgeInsertTypes requires pieceDrops=true." << std::endl;
        valid = false;
    }
    if (v->lionCapturingRule && !v->lionMoveTypes)
    {
        if (DoCheck)
            std::cerr << "lionCapturingRule=true requires lionMoveTypes." << std::endl;
        valid = false;
    }
    if (v->lionMoveTypes && !v->lionCapturingRule)
    {
        if (DoCheck)
            std::cerr << "lionMoveTypes requires lionCapturingRule=true." << std::endl;
        valid = false;
    }
    if (v->lionCounterstrikeIfUnprotected && !v->lionCapturingRule)
    {
        if (DoCheck)
            std::cerr << "lionCounterstrikeIfUnprotected=true requires lionCapturingRule=true." << std::endl;
        valid = false;
    }
    if (v->promotionDeclineFinalRankRetryTypes && !v->promotionDeclineRule)
    {
        if (DoCheck)
            std::cerr << "promotionDeclineFinalRankRetryTypes requires promotionDeclineRule=true." << std::endl;
        valid = false;
    }
    if (v->bareKingRule && !v->pseudoRoyalTypes)
    {
        if (DoCheck)
            std::cerr << "bareKingRule=true requires pseudoRoyalTypes." << std::endl;
        valid = false;
    }
    if (v->bareKingExemptTypes && !v->bareKingRule)
    {
        if (DoCheck)
            std::cerr << "bareKingExemptTypes requires bareKingRule=true." << std::endl;
        valid = false;
    }
    if (v->bareKingDeadTypes && !v->bareKingRule)
    {
        if (DoCheck)
            std::cerr << "bareKingDeadTypes requires bareKingRule=true." << std::endl;
        valid = false;
    }
    if (v->openingSwapDrop
        && (!v->pieceDrops
            || !v->mustDrop
            || v->captureType != MOVE_OUT
            || v->selfCapture
            || v->selfCaptureTypes != NO_PIECE_SET
            || v->selfCapture.get(WHITE)
            || v->selfCapture.get(BLACK)
            || v->selfCaptureTypes.get(WHITE) != NO_PIECE_SET
            || v->selfCaptureTypes.get(BLACK) != NO_PIECE_SET
            || v->captureDrops
            || v->symmetricDropTypes
            || v->twoBoards
            || v->edgeInsertTypes))
    {
        if (DoCheck)
            std::cerr << "openingSwapDrop is only supported for simple move-out mandatory drop variants without capture drops, paired drops, self capture, edge inserts, or two-board reserves." << std::endl;
        valid = false;
    }
    if (v->openingSwapMirrorMainDiagonal
        && (!v->openingSwapDrop
            || int(v->maxFile) != int(v->maxRank)))
    {
        if (DoCheck)
            std::cerr << "openingSwapMirrorMainDiagonal requires openingSwapDrop on a square board." << std::endl;
        valid = false;
    }

    bool hasCustomDropPieceTypes = false;
    for (int pt = 0; pt < PIECE_TYPE_NB; ++pt)
        if (v->dropPieceTypes[pt] != NO_PIECE_SET)
            hasCustomDropPieceTypes = true;

    if (v->symmetricDropTypes && (v->dropPromoted || hasCustomDropPieceTypes))
    {
        if (DoCheck)
            std::cerr << "symmetricDropTypes is incompatible with dropPromoted or custom dropPieceTypes." << std::endl;
        valid = false;
    }

    bool hasGatingPieceAfter = false;
    for (Color c : {WHITE, BLACK})
        for (int i = 0; i < PIECE_TYPE_NB; ++i)
            if (v->gatingPieceAfter[c][i] != NO_PIECE_TYPE)
                hasGatingPieceAfter = true;

    if (v->laserGame && (v->gating || v->seirawanGating || v->commitGates
                         || v->potions || hasGatingPieceAfter))
    {
        if (DoCheck)
            std::cerr << "laserGame is incompatible with legacy gating, potions, and commit gates." << std::endl;
        valid = false;
    }

    if (v->laserGame && (v->cylindrical || v->toroidal || v->hexBoard))
    {
        if (DoCheck)
            std::cerr << "laserGame is not supported on wrapped or hexagonal boards." << std::endl;
        valid = false;
    }

    // Hook rays stop at board edges; wrapping topologies would need
    // wrap-around rays with triple-level dedup, which is not implemented.
    const bool hasTwoStepMoves = std::any_of(std::begin(v->twoStepMoves), std::end(v->twoStepMoves),
                                             [](const DirectionPairSpec& spec) { return spec.relative != 0; });
    const bool hasHookMoves = std::any_of(std::begin(v->hookMoves), std::end(v->hookMoves),
                                          [](const HookMoveSpec& spec) { return spec.directions.relative != 0; });

    PieceSet twoLegPieceTypes = NO_PIECE_SET;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
        if (v->twoStepMoves[pt].relative || v->hookMoves[pt].directions.relative)
            twoLegPieceTypes |= piece_set(pt);
    bool hasDemotingTwoLegPiece = false;
    for (PieceType pt = PAWN; pt < PIECE_TYPE_NB; ++pt)
        if (v->promotedPieceType[pt] != NO_PIECE_TYPE
            && (twoLegPieceTypes & v->promotedPieceType[pt]))
            hasDemotingTwoLegPiece = true;

    if (hasDemotingTwoLegPiece && v->pieceDemotion
        && (v->mandatoryPiecePromotion.get(WHITE) || v->mandatoryPiecePromotion.get(BLACK)))
    {
        if (DoCheck)
            std::cerr << "mandatoryPiecePromotion with pieceDemotion is not supported with twoStepMoves or hookMoves." << std::endl;
        valid = false;
    }

    if (hasHookMoves && (v->cylindrical || v->toroidal))
    {
        if (DoCheck)
            std::cerr << "hookMoves is not supported on wrapped boards." << std::endl;
        valid = false;
    }

    // Two-step moves can capture two pieces, while twoBoards
    // transfers only one captured piece to the partner board.
    // Hooks are single-capture and remain allowed there.
    if (v->twoBoards && hasTwoStepMoves)
    {
        if (DoCheck)
            std::cerr << "twoBoards is not supported with multi-capture twoStepMoves." << std::endl;
        valid = false;
    }

    if (v->wallingRule != NO_WALLING && (v->seirawanGating || v->potions || v->gating || hasGatingPieceAfter))
    {
        if (DoCheck)
            std::cerr << "wallingRule and gating features (seirawanGating, potions, gating, gatingPieceAfter) are incompatible." << std::endl;
        valid = false;
    }
    if (v->wallOrMove && v->wallingRule == ARROW)
    {
        if (DoCheck)
            std::cerr << "wallOrMove is not supported with wallingRule=arrow." << std::endl;
        valid = false;
    }
    if (v->wallingRule == DUCK && v->petrifyOnCaptureTypes)
    {
        if (DoCheck)
            std::cerr << "wallingRule=duck and petrifyOnCaptureTypes are incompatible." << std::endl;
        valid = false;
    }

    if (hasGatingPieceAfter && (v->seirawanGating || v->potions))
    {
        if (DoCheck)
            std::cerr << "gatingPieceAfter and other gating features (seirawanGating, potions) are incompatible." << std::endl;
        valid = false;
    }
    if (v->seirawanGating && v->potions)
    {
        if (DoCheck)
            std::cerr << "seirawanGating and potions are incompatible." << std::endl;
        valid = false;
    }
    if (v->potions && v->gating)
    {
        if (DoCheck)
            std::cerr << "potions and gating are incompatible." << std::endl;
        valid = false;
    }

    if (hasRoyalKing)
    {
        if (v->flipEnclosedPieces)
        {
            if (DoCheck)
            {
                std::cerr << "Can not use kings with flipEnclosedPieces." << std::endl;
                std::cerr << "Reason: Flip processing recolors the KING, causing royal_square() assumptions to fail." << std::endl;
            }
            valid = false;
        }
        if (v->wallingRule==DUCK)
        {
            if (DoCheck)
            {
                std::cerr << "Can not use kings with wallingRule = duck." << std::endl;
                std::cerr << "Reason: Evasion generation does not support compound blocking with duck placement." << std::endl;
            }
            valid = false;
        }
        // We can not fully check support for custom king movements at this point,
        // since custom pieces are only initialized on loading of the variant.
        // We will assume this is valid, but it might cause problems later if it's not.
        if (!is_custom(v->kingType))
        {
            const PieceInfo* pi = pieceMap.find(v->kingType)->second;
            if (   pi->hopper[0][MODALITY_QUIET].size()
                || pi->hopper[0][MODALITY_CAPTURE].size()
                || std::any_of(pi->steps[0][MODALITY_CAPTURE].begin(),
                               pi->steps[0][MODALITY_CAPTURE].end(),
                               [](const std::pair<const Direction, int>& d) { return d.second; }))
            {
                if (DoCheck)
                    std::cerr << piece_name(v->kingType) << " is not supported as kingType." << std::endl;
                valid = false;
            }
        }
    }

    if (v->removeConnectN)
    {
        if (hasRoyalKing || v->pseudoRoyalTypes || v->antiRoyalTypes)
        {
            if (DoCheck)
                std::cerr << "removeConnectN is incompatible with (pseudo/anti-)royal pieces." << std::endl;
            valid = false;
        }
        if (v->connectN || v->connectNForfeit || v->connect3D || v->connect4D || v->connectNxN || v->collinearN || v->connectGroup
            || v->connectRegion1[WHITE] || v->connectRegion1[BLACK]
            || !v->connectPieceGoal[WHITE].empty() || !v->connectPieceGoal[BLACK].empty())
        {
            if (DoCheck)
                std::cerr << "removeConnectN is incompatible with connection win conditions." << std::endl;
            valid = false;
        }
    }

    if (v->crushLimit > 0 && v->crushTurns == 0)
    {
        if (DoCheck)
            std::cerr << "crushLimit requires crushTurns > 0." << std::endl;
        valid = false;
    }
    if (v->crushTurns > 0)
    {
        if (v->pseudoRoyalTypes || v->antiRoyalTypes)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with pseudo-royal and anti-royal pieces." << std::endl;
            valid = false;
        }
        if (v->extinctionClaim)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with extinctionClaim." << std::endl;
            valid = false;
        }
        // Kingless variants need no special adjudication setup. A variant with
        // a royal piece must use a royal-extinction loss setup so a crushed
        // royal ends the game instead of leaving a royal-check variant without it.
        const PieceType royal = royal_piece_slot(v);
        if (royal != NO_PIECE_TYPE)
        {
            const PieceSet royalSet = piece_set(royal);
            auto coversRoyalExtinction = [&](Color c) {
                const PieceSet targets = v->extinctionPieceTypes.get(c);
                return v->extinctionAllPieceTypes.get(c)
                     ? targets == royalSet
                     : bool(targets & royalSet);
            };
            const bool kingExtinctionOnly =
                   v->allowChecks
                && v->extinctionValue.get(WHITE) == -VALUE_MATE
                && v->extinctionValue.get(BLACK) == -VALUE_MATE
                && v->extinctionPieceCount.get(WHITE) == 0
                && v->extinctionPieceCount.get(BLACK) == 0
                && v->extinctionOpponentPieceCount.get(WHITE) == 0
                && v->extinctionOpponentPieceCount.get(BLACK) == 0
                && v->extinctionMustAppear == NO_PIECE_SET
                && coversRoyalExtinction(WHITE)
                && coversRoyalExtinction(BLACK);
            if (!kingExtinctionOnly)
            {
                if (DoCheck)
                    std::cerr << "crushTurns requires a king-extinction-only variant (allowChecks=true, "
                                 "extinctionValue=loss, extinctionPieceTypes covering the royal piece, "
                                 "zero extinction counts, no extinctionMustAppear, "
                                 "and extinctionClaim=false)." << std::endl;
                valid = false;
            }
        }
        else if (v->extinctionMustAppear != NO_PIECE_SET
                 && (v->extinctionValue.get(WHITE) != VALUE_NONE
                     || v->extinctionValue.get(BLACK) != VALUE_NONE))
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with extinctionMustAppear." << std::endl;
            valid = false;
        }
        if (v->wallingRule != NO_WALLING)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with wallingRule." << std::endl;
            valid = false;
        }
        if (v->commitGates)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with commitGates." << std::endl;
            valid = false;
        }
        if (v->potions)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with potions." << std::endl;
            valid = false;
        }
        if (v->petrifyOnCaptureTypes || v->petrifyBlastPieces)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with petrifyOnCaptureTypes and petrifyBlastPieces." << std::endl;
            valid = false;
        }
        if (v->edgeInsertTypes)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with edgeInsertTypes." << std::endl;
            valid = false;
        }
        if (v->laserGame)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with laserGame." << std::endl;
            valid = false;
        }
        if (v->gravity != NO_GRAVITY)
        {
            if (DoCheck)
                std::cerr << "crushTurns is incompatible with gravity." << std::endl;
            valid = false;
        }
        if (v->cylindrical || v->toroidal || v->hexBoard)
        {
            if (DoCheck)
                std::cerr << "crushTurns is not supported on wrapped or hexagonal boards." << std::endl;
            valid = false;
        }
    }

    if (v->hexBoard && (v->reciprocalWeakConnectionDrop || v->weakCrosscutDropIllegal || v->weakConnectionNobiImpossible))
    {
        if (DoCheck)
            std::cerr << "Hex boards do not support square weak-connection drop rules." << std::endl;
        valid = false;
    }

    if (v->pseudoRoyalTypes || v->antiRoyalTypes || hasRoyalKing)
    {
        if (v->antiRoyalTypes & v->pseudoRoyalTypes)
        {
            if (DoCheck)
                std::cerr << "Piece can not be both pseudo-royal and anti-royal." << std::endl;
            valid = false;
        }
        if (v->antiRoyalTypes & KING)
        {
            if (DoCheck)
                std::cerr << "Piece can not be both royal king and anti-royal." << std::endl;
            valid = false;
        }
    }
    if (v->flagPieceSafe)
    {
        if (v->blastOnCapture)
        {
            if (DoCheck)
                std::cerr << "Can not use flagPieceSafe with blastOnCapture (flagPieceSafe uses simple assessment that does not see blast)." << std::endl;
            valid = false;
        }
        if ((v->antiRoyalTypes & v->flagPieceTypes.get(WHITE)) || (v->antiRoyalTypes & v->flagPieceTypes.get(BLACK)))
        {
            if (DoCheck)
                std::cerr << "Flag piece can not be anti-royal when flagPieceSafe is enabled." << std::endl;
            valid = false;
        }
    }
    if (v->pseudoRoyalTypes
        && (v->checking == CheckingRule::FORBIDDEN || v->sittuyinPromotion))
    {
        // gives_check() does not detect checks of pseudo-royal pieces, so
        // these check restrictions would be silently ignored (upstream #1056).
        if (DoCheck)
            std::cerr << "Can not use pseudo-royal pieces with checking = false or sittuyinPromotion." << std::endl;
        valid = false;
    }
    return valid;
}

template <bool DoCheck>
Variant* VariantParser<DoCheck>::parse() {
    auto v = std::make_unique<Variant>();
    v->reset_pieces();
    Variant* parsed = parse(v.get());
    return parsed ? v.release() : nullptr;
}

template <bool DoCheck>
Variant* VariantParser<DoCheck>::parse(Variant* v) {
    parseHadError = false;
    // Inherited variants carry derived caches from their parent. All parsing
    // below must use the fields being mutated, not those stale caches.
    v->concluded = false;
    int cfgMaxRank = -1;
    int cfgMaxFile = -1;
    const auto itRank = config.find("maxRank");
    if (itRank != config.end())
        parse_rank_index(itRank->second, cfgMaxRank);
    const auto itFile = config.find("maxFile");
    if (itFile != config.end())
        parse_file_index(itFile->second, cfgMaxFile);

    // Fail early when a variant exceeds compile-time board dimensions.
    if ((cfgMaxRank >= 0 && cfgMaxRank > RANK_MAX) || (cfgMaxFile >= 0 && cfgMaxFile > FILE_MAX))
    {
        if (DoCheck)
            std::cerr << "maxRank/maxFile exceeds supported board dimensions." << std::endl;
        return nullptr;
    }

    if (itRank != config.end())
    {
        int parsedRank = 0;
        if (!parse_rank_index(itRank->second, parsedRank))
        {
            if (DoCheck)
                std::cerr << "Invalid maxRank value: '" << itRank->second << "'." << std::endl;
            return nullptr;
        }
        v->maxRank = Rank(parsedRank);
    }
    if (itFile != config.end())
    {
        int parsedFile = 0;
        if (!parse_file_index(itFile->second, parsedFile))
        {
            if (DoCheck)
                std::cerr << "Invalid maxFile value: '" << itFile->second << "'." << std::endl;
            return nullptr;
        }
        v->maxFile = File(parsedFile);
    }

    if (!parse_piece_types(v) ||
        !parse_piece_values(v) ||
        !parse_legacy_attributes(v) ||
        !parse_official_options(v))
        return nullptr;

    if (parseHadError)
        return nullptr;

    if (!check_consistency(v))
        return nullptr;

    return v;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_gating_piece_after(Variant* v) {
    bool parse_gating_piece_after_ok = true;
    parse_color_triplet(config, "gatingPieceAfter", [&](const std::string& option, Color color) {
        if (!parse_gating_piece_after_ok)
            return;
        auto it = config.find(option);
        if (it != config.end())
        {
            std::array<PieceType, PIECE_TYPE_NB> parsed{};
            if (!parse_piece_type_map(it->second, v, parsed.data()))
            {
                if (DoCheck)
                    std::cerr << option << " - Invalid syntax." << std::endl;
                parse_gating_piece_after_ok = false;
                return;
            }
            if (color == WHITE)
                v->gatingPieceAfter.set_color(WHITE, parsed);
            else if (color == BLACK)
                v->gatingPieceAfter.set_color(BLACK, parsed);
            else
                v->gatingPieceAfter.set_global(parsed);
        }
    });
    return parse_gating_piece_after_ok;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_capture_maps(Variant* v) {
    // Apply one key's attacker:target entries to a single map, starting from
    // its current (possibly inherited) content. Global edits compose onto the
    // global map and both color maps the same way, so inherited color
    // customizations survive child global keys; color edits compose onto
    // their own map only. An empty map still means "allow all", so a lone
    // Allowed key keeps its allowlist meaning by starting from forbid-all.
    auto apply_capture_entries = [&](const std::string& key, const std::string& value,
                                     PieceSet (&target)[PIECE_TYPE_NB], bool allow) {
        auto map_empty = [&]() {
            for (int i = 0; i < PIECE_TYPE_NB; ++i)
                if (target[i] != NO_PIECE_SET)
                    return false;
            return true;
        };
        PieceSet parsed[PIECE_TYPE_NB];
        bool sawEntry = false;
        if (allow && map_empty())
            std::fill(std::begin(parsed), std::end(parsed), v->pieceTypes);
        else
            std::copy(target, target + PIECE_TYPE_NB, parsed);
        std::string entry;
        std::stringstream ss(value);
        while (ss >> entry) {
            sawEntry = true;
            size_t sep = entry.find(':');
            if (sep == std::string::npos || sep == 0 || sep + 1 >= entry.size()) {
                if (DoCheck)
                    std::cerr << key << " - Invalid mapping token: " << entry << std::endl;
                return false;
            }

            PieceSet attackerSet = NO_PIECE_SET;
            if (!parse_piece_set_token_string(entry.substr(0, sep), v, attackerSet, true, false))
            {
                if (DoCheck)
                    std::cerr << key << " - Invalid attacker piece type list: " << entry.substr(0, sep) << std::endl;
                return false;
            }

            PieceSet targetSet = NO_PIECE_SET;
            if (!parse_piece_set_token_string(entry.substr(sep + 1), v, targetSet, true, true))
            {
                if (DoCheck)
                    std::cerr << key << " - Invalid target piece type list: " << entry.substr(sep + 1) << std::endl;
                return false;
            }

            if (!attackerSet)
                return false;

            for (PieceSet ps = attackerSet; ps; ) {
                PieceType attacker = pop_lsb(ps);
                if (allow)
                    parsed[attacker] &= ~targetSet;
                else
                    parsed[attacker] |= targetSet;
            }
        }
        if (!sawEntry)
        {
            if (DoCheck)
                std::cerr << key << " - Empty value." << std::endl;
            return false;
        }
        std::copy(parsed, parsed + PIECE_TYPE_NB, target);
        return true;
    };
    auto parse_global = [&](const std::string& key, bool allow) {
        auto it = config.find(key);
        if (it == config.end())
            return true;
        if (!apply_capture_entries(key, it->second, v->captureForbidden, allow))
            return false;
        for (Color c : { WHITE, BLACK })
            if (!apply_capture_entries(key, it->second, v->captureForbiddenByColor[c], allow))
                return false;
        return true;
    };
    if (!parse_global("captureForbidden", false))
        return false;
    if (!parse_global("captureAllowed", true))
        return false;

    auto parse_color = [&](const std::string& key, Color c, bool allow) {
        auto it = config.find(key);
        return it == config.end()
            || apply_capture_entries(key, it->second, v->captureForbiddenByColor[c], allow);
    };
    return parse_color("captureForbiddenWhite", WHITE, false)
        && parse_color("captureForbiddenBlack", BLACK, false)
        && parse_color("captureAllowedWhite", WHITE, true)
        && parse_color("captureAllowedBlack", BLACK, true);
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_edge_insert(Variant* v) {
    parse_attribute("edgeInsertTypes", v->edgeInsertTypes, v);
    parse_attribute("edgeInsertOnly", v->edgeInsertOnly);
    parse_color_setting("edgeInsertRegion", v->edgeInsertRegion);
    auto parse_edge_insert_from = [&](const std::string& key, const Color* color) -> bool {
        auto it = config.find(key);
        if (it != config.end())
        {
            bool top = false, bottom = false, left = false, right = false;
            if (!apply_edge_insert_from_alias(it->second, top, bottom, left, right))
            {
                if (DoCheck)
                    std::cerr << key << " - Invalid syntax." << std::endl;
                return false;
            }
            if (color)
            {
                v->edgeInsertFromTop.set_color(*color, top);
                v->edgeInsertFromBottom.set_color(*color, bottom);
                v->edgeInsertFromLeft.set_color(*color, left);
                v->edgeInsertFromRight.set_color(*color, right);
            }
            else
            {
                v->edgeInsertFromTop.set_global(top);
                v->edgeInsertFromBottom.set_global(bottom);
                v->edgeInsertFromLeft.set_global(left);
                v->edgeInsertFromRight.set_global(right);
            }
        }
        return true;
    };
    Color white = WHITE;
    Color black = BLACK;
    if (!parse_edge_insert_from("edgeInsertFrom", nullptr)
        || !parse_edge_insert_from("edgeInsertFromWhite", &white)
        || !parse_edge_insert_from("edgeInsertFromBlack", &black))
        return false;
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_priority_drops(Variant* v) {
    auto it_pr_drop = config.find("priorityDropTypes");
    if (it_pr_drop != config.end())
    {
        PieceSet parsedPriorityDrops = NO_PIECE_SET;
        if (parse_piece_set_token_string(it_pr_drop->second, v, parsedPriorityDrops))
            v->isPriorityDrop = parsedPriorityDrops;
        else
        {
            if (DoCheck)
                std::cerr << "priorityDropTypes - Invalid piece set: " << it_pr_drop->second << std::endl;
            return false;
        }
    }
    return true;
}

template <bool DoCheck>
bool VariantParser<DoCheck>::parse_multimoves(Variant* v) {
    if (config.count("multimoves") && !parse_attribute("multimoves", v->multimoves))
        return false;
    if (config.count("multimoves"))
    {
        for (int n : v->multimoves)
            if (n <= 0)
            {
                if (DoCheck)
                    std::cerr << "multimoves - Invalid non-positive value." << std::endl;
                return false;
            }
    }
    int64_t firstMultimove = v->multimoves.size() >= 2 ? v->multimoves[v->multimoves.size() - 2]
                           : v->multimoves.size() == 1 ? v->multimoves.back() : 1;
    int64_t secondMultimove = v->multimoves.empty() ? 1 : v->multimoves.back();
    int64_t cycle = 2 * firstMultimove - 1 + 2 * secondMultimove - 1;
    if (cycle <= 0 || cycle > std::numeric_limits<int>::max())
    {
        if (DoCheck)
            std::cerr << "multimoves - Derived cycle exceeds the supported int range." << std::endl;
        return false;
    }

    int64_t usedPly = 0;
    size_t usedEntries = 0;
    for (int n : v->multimoves)
    {
        int64_t segment = 2 * int64_t(n) - 1;
        if (segment <= 0 || usedPly + segment > START_MULTIMOVES)
            break;
        usedPly += segment;
        ++usedEntries;
    }
    if (usedEntries < v->multimoves.size())
    {
        if (DoCheck)
            std::cerr << "multimoves - start pattern exceeds START_MULTIMOVES (" << START_MULTIMOVES << ")." << std::endl;
        return false;
    }
    return true;
}

template Variant* VariantParser<true>::parse();
template Variant* VariantParser<false>::parse();
template Variant* VariantParser<true>::parse(Variant* v);
template Variant* VariantParser<false>::parse(Variant* v);

} // namespace Stockfish
