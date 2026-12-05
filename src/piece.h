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

#ifndef PIECE_H_INCLUDED
#define PIECE_H_INCLUDED

#include <cassert>
#include <cstdlib>
#include <array>
#include <string>
#include <map>
#include <vector>

#include "types.h"
#include "variant.h"

namespace Stockfish {


// Special distance value for dynamic slider length (Betza 'x' modifier)
constexpr int DYNAMIC_SLIDER_LIMIT = -2;
// Special distance value for ski/slip sliders (Betza 'j' modifier)
constexpr int SKI_SLIDER_LIMIT = -3;
// Special distance value for max-distance sliders (Betza 'z' modifier)
constexpr int MAX_SLIDER_LIMIT = -4;
// Encoded bounded/open-ended slider range for bracketed Betza syntax.
constexpr int SLIDER_RANGE_FLAG = 1 << 29;

inline bool is_slider_range(int limit) {
  return limit > 0 && (limit & SLIDER_RANGE_FLAG);
}

inline int encode_slider_range(int minDistance, int maxDistance) {
  assert(minDistance > 0);
  assert(maxDistance >= 0 && maxDistance <= 255);
  assert(minDistance <= 255);
  return SLIDER_RANGE_FLAG | (minDistance << 8) | maxDistance;
}

inline int slider_min_distance(int limit) {
  return is_slider_range(limit) ? ((limit >> 8) & 0xFF) : (limit == SKI_SLIDER_LIMIT ? 2 : 1);
}

inline int slider_max_distance(int limit) {
  return is_slider_range(limit) ? (limit & 0xFF) : (limit > 0 ? limit : 0);
}

inline int slider_fraction(const std::map<Direction, int>& slider) {
  int s = 0;
  for (auto const& [_, limit] : slider) {
    if (limit == 0 || limit == MAX_SLIDER_LIMIT)
        s += 100;
    else if (limit == DYNAMIC_SLIDER_LIMIT)
        s += 30;
    else if (limit == SKI_SLIDER_LIMIT)
        s += 97;
    else if (is_slider_range(limit))
    {
        int minDistance = slider_min_distance(limit);
        int maxDistance = slider_max_distance(limit);
        int reach = (maxDistance ? maxDistance : 8) - minDistance + 1;
        s += 200 * std::max(0, std::min(reach, 8)) / 16;
    }
    else
        s += 200 * std::min(limit + 1, 8) / 16;
  }
  return s;
}

/// PieceInfo struct stores information about the piece movements.

struct PieceInfo {
  enum Augment : uint8_t {
    AUGMENT_NONE = 0,
    AUGMENT_DYNAMIC = 1 << 0,
    AUGMENT_MAX = 1 << 1
  };

  struct TupleRay {
    int dr;
    int df;
    int limit;
  };

  enum CaptureMode {
    CAPTURE_DEST,
    CAPTURE_LOCUST_ALL,
    CAPTURE_LOCUST_FIRST,
    CAPTURE_LOCUST_LAST
  };

  enum EquiRule {
    EQUI_NONE,
    EQUI_HOPPER,
    EQUI_STOPPER
  };

  struct HopperProfile {
    enum SpecialType : uint8_t {
      NONE = 0,
      ENEMY = 1 << 0,
      FRIENDLY = 1 << 1,
      WALL = 1 << 2,
      DEAD = 1 << 3,
      ALL_SPECIAL = ENEMY | FRIENDLY | WALL | DEAD
    };

    int hurdlesMin = 1;
    int hurdlesMax = 1;
    int preMin = 1;
    int preMax = 255;
    int postMin = 1;
    int postMax = 1;
    CaptureMode captureMode = CAPTURE_DEST;
    EquiRule equiRule = EQUI_NONE;
    PieceSet hurdlePieceTypes = PieceSet(0);
    PieceSet transparentPieceTypes = PieceSet(0);
    uint8_t hurdleSpecialTypes = ENEMY | FRIENDLY;
    uint8_t transparentSpecialTypes = NONE;
    bool isHopper = false;
  };

  struct LameProfile {
    enum PathType : uint8_t {
      ORTH_FIRST,
      DIAG_FIRST,
      ANY_PATH,
      MIDPOINT
    };

    PathType path = MIDPOINT;
    // -1 = single leap, 0 = unlimited rider, positive = maximum rider hops.
    int limit = -1;
  };

  std::string name = "";
  std::string betza = "";
  std::map<Direction, int> steps[2][MOVE_MODALITY_NB] = {};
  std::map<Direction, LameProfile> stepsLame[2][MOVE_MODALITY_NB] = {};
  std::vector<std::pair<int, int>> tupleSteps[2][MOVE_MODALITY_NB] = {};
  std::vector<TupleRay> tupleSlider[2][MOVE_MODALITY_NB] = {};
  std::map<Direction, int> slider[2][MOVE_MODALITY_NB] = {};
  std::map<Direction, int> leapRider[2][MOVE_MODALITY_NB] = {};
  std::map<Direction, int> hopper[2][MOVE_MODALITY_NB] = {};
  std::map<Direction, HopperProfile> universalHopper[2][MOVE_MODALITY_NB] = {};
  bool griffon[2][MOVE_MODALITY_NB] = {};
  bool manticore[2][MOVE_MODALITY_NB] = {};
  bool rose[2][MOVE_MODALITY_NB] = {};
  uint8_t riderAugmentMask = AUGMENT_NONE;
  bool friendlyJump = false;
  bool rifleCapture = false;
  int mobilityScaling = 100;
  bool diagonalLimitedSlider = false;

  inline void add_rider_augment(Augment augment) { riderAugmentMask |= augment; }
  inline bool has_hopper_like_movement() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        if (!hopper[initial][modality].empty() || !universalHopper[initial][modality].empty())
          return true;
    return false;
  }
  inline bool has_hopper_like_capture() const {
    for (int initial = 0; initial < 2; ++initial)
      if (!hopper[initial][MODALITY_CAPTURE].empty() || !universalHopper[initial][MODALITY_CAPTURE].empty())
        return true;
    return false;
  }
  inline bool has_nonstandard_pawn_movement() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
      {
          if (!slider[initial][modality].empty()
              || !leapRider[initial][modality].empty()
              || !hopper[initial][modality].empty()
              || !universalHopper[initial][modality].empty()
              || !stepsLame[initial][modality].empty()
              || !tupleSteps[initial][modality].empty()
              || !tupleSlider[initial][modality].empty()
              || griffon[initial][modality]
              || manticore[initial][modality]
              || rose[initial][modality])
              return true;
      }
    return false;
  }
  inline bool has_universal_hopper() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        if (!universalHopper[initial][modality].empty())
          return true;
    return false;
  }
  inline bool has_typed_universal_hopper() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        for (const auto& [_, profile] : universalHopper[initial][modality])
          if (profile.hurdlePieceTypes || profile.transparentPieceTypes)
            return true;
    return false;
  }
  inline bool has_universal_capture_hopper() const {
    for (int initial = 0; initial < 2; ++initial)
      if (!universalHopper[initial][MODALITY_CAPTURE].empty())
        return true;
    return false;
  }
  inline bool has_lame_leaper() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        if (!stepsLame[initial][modality].empty())
          return true;
    return false;
  }
  inline bool has_lame_capture() const {
    for (int initial = 0; initial < 2; ++initial)
      if (!stepsLame[initial][MODALITY_CAPTURE].empty())
        return true;
    return false;
  }
  inline RiderType standard_lame_rider_for(int initial, MoveModality modality, Direction d, const LameProfile& profile) const {
    auto [dr, df] = decode_direction(d);
    const int adr = std::abs(dr);
    const int adf = std::abs(df);
    const bool standardPath = profile.path == LameProfile::MIDPOINT
                           || profile.path == LameProfile::ORTH_FIRST;

    auto family_all_standard = [&](auto matches_family) {
      for (const auto& [od, oprof] : stepsLame[initial][modality])
      {
          auto [odr, odf] = decode_direction(od);
          if (matches_family(std::abs(odr), std::abs(odf)))
          {
              if (oprof.limit >= 0
                  || (oprof.path != LameProfile::MIDPOINT
                      && oprof.path != LameProfile::ORTH_FIRST))
                  return false;
          }
      }
      return true;
    };

    if (profile.limit < 0 && standardPath)
    {
        if ((adr == 2 && adf == 1) || (adr == 1 && adf == 2))
        {
            if (family_all_standard([](int r, int f) { return (r == 2 && f == 1) || (r == 1 && f == 2); }))
                return RIDER_HORSE;
        }
        if ((adr == 3 && adf == 2) || (adr == 2 && adf == 3))
        {
            if (family_all_standard([](int r, int f) { return (r == 3 && f == 2) || (r == 2 && f == 3); }))
                return RIDER_JANGGI_ELEPHANT;
        }
    }

    const bool canUseMultiHopFastLame = (profile.limit == 0)
                                     || (   slider[initial][modality].empty()
                                         && hopper[initial][modality].empty()
                                         && universalHopper[initial][modality].empty()
                                         && tupleSlider[initial][modality].empty()
                                         && leapRider[initial][modality].empty()
                                         && !rose[initial][modality]
                                         && !griffon[initial][modality]
                                         && !manticore[initial][modality]);
    if (canUseMultiHopFastLame)
    {
        if ((adr == 2 && adf == 0) || (adr == 0 && adf == 2))
            return RIDER_LAME_DABBABA;
        if (adr == 2 && adf == 2)
            return RIDER_ELEPHANT;
    }

    return NO_RIDER;
  }
  inline bool has_custom_lame(int initial, MoveModality modality) const {
    for (const auto& [d, profile] : stepsLame[initial][modality])
      if (standard_lame_rider_for(initial, modality, d, profile) == NO_RIDER)
        return true;
    return false;
  }
  inline bool has_custom_lame_leaper() const {
    for (int initial = 0; initial < 2; ++initial)
      for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
        if (has_custom_lame(initial, static_cast<MoveModality>(modality)))
          return true;
    return false;
  }
  inline bool has_custom_lame_capture() const {
    for (int initial = 0; initial < 2; ++initial)
      if (has_custom_lame(initial, MODALITY_CAPTURE))
        return true;
    return false;
  }
  inline bool has_simple_hopper_capture() const {
    for (int initial = 0; initial < 2; ++initial)
      if (!hopper[initial][MODALITY_CAPTURE].empty())
        return true;
    return false;
  }
  inline bool has_runtime_rider_augment() const { return riderAugmentMask != AUGMENT_NONE || has_universal_hopper() || has_custom_lame_leaper() || friendlyJump; }
  inline bool has_dynamic_slider() const { return riderAugmentMask & AUGMENT_DYNAMIC; }
  inline bool has_max_slider() const { return riderAugmentMask & AUGMENT_MAX; }
  inline bool has_explicit_initial_moves() const {
    for (int modality = 0; modality < MOVE_MODALITY_NB; ++modality)
      if (!steps[1][modality].empty()
          || !stepsLame[1][modality].empty()
          || !tupleSteps[1][modality].empty()
          || !tupleSlider[1][modality].empty()
          || !slider[1][modality].empty()
          || !leapRider[1][modality].empty()
          || !hopper[1][modality].empty()
          || !universalHopper[1][modality].empty()
          || griffon[1][modality]
          || manticore[1][modality]
          || rose[1][modality])
        return true;
    return false;
  }
  inline bool needs_generic_attack_assembly() const {
    return has_runtime_rider_augment()
        || has_universal_hopper()
        || has_explicit_initial_moves()
        || has_simple_hopper_capture()
        || has_custom_lame_capture()
        || griffon[0][MODALITY_CAPTURE]
        || griffon[1][MODALITY_CAPTURE]
        || manticore[0][MODALITY_CAPTURE]
        || manticore[1][MODALITY_CAPTURE]
        || rose[0][MODALITY_CAPTURE]
        || rose[1][MODALITY_CAPTURE]
        || !tupleSlider[0][MODALITY_CAPTURE].empty()
        || !tupleSlider[1][MODALITY_CAPTURE].empty();
  }
};

struct PieceMap : public std::map<PieceType, PieceInfo*> {
  PieceMap() {
    direct.fill(nullptr);
    runtimeRiderAugmentTypes = PieceSet(0);
    simpleHopperCaptureTypes = PieceSet(0);
    genericAttackAssemblyTypes = PieceSet(0);
  }
  ~PieceMap() { clear_all(); }
  void init(const Variant* v = nullptr);
  void add(PieceType pt, PieceInfo* v);
  void clear_all();
  const PieceInfo* get(PieceType pt) const {
    assert(pt < PIECE_TYPE_NB);
    assert(direct[pt] != nullptr);
    return direct[pt];
  }
  PieceInfo* get(PieceType pt) {
    assert(pt < PIECE_TYPE_NB);
    assert(direct[pt] != nullptr);
    return direct[pt];
  }
  PieceSet runtime_rider_augment_types() const { return runtimeRiderAugmentTypes; }
  PieceSet simple_hopper_capture_types() const { return simpleHopperCaptureTypes; }
  PieceSet generic_attack_assembly_types() const { return genericAttackAssemblyTypes; }

private:
  std::array<PieceInfo*, PIECE_TYPE_NB> direct;
  PieceSet runtimeRiderAugmentTypes;
  PieceSet simpleHopperCaptureTypes;
  PieceSet genericAttackAssemblyTypes;
};

extern PieceMap pieceMap;

bool validate_custom_piece_betza(const std::string& betza, const std::string& name, const Variant* variant = nullptr);
bool custom_piece_has_wide_fanout(const std::string& betza, const Variant* variant = nullptr);
bool parse_blast_pattern(const std::string& pattern,
                         std::vector<std::pair<int, int>>& offsets,
                         bool& includeCenter);

inline std::string piece_name(PieceType pt) {
  return is_custom(pt) ? "customPiece" + std::to_string(pt - CUSTOM_PIECES + 1)
                       : pieceMap.get(pt)->name;
}

} // namespace Stockfish

#endif // #ifndef PIECE_H_INCLUDED
