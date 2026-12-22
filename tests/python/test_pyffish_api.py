import unittest
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT_DIR))

import pyffish as sf

class TestBindings(unittest.TestCase):
    @unittest.skipUnless(" HB " in sf.info(), "requires a Huge boards extension")
    def test_huge_placement_definitions(self):
        for variant, size, passes in [("gomoku-19x19", 19, False), ("hex-19x19", 19, False),
                                     ("hex-22x22", 22, False), ("go19", 19, True),
                                     ("capture-go19", 19, False), ("nogo19", 19, False),
                                     ("suicide-go19", 19, True)]:
            with self.subTest(variant=variant):
                info = json.loads(sf.variant_info(variant))
                self.assertEqual(info["board"]["width"], size)
                start = info["board"]["startFen"]
                self.assertEqual(sf.validate_fen(start, variant, False), sf.FEN_OK)
                moves = sf.legal_moves(variant, start, [])
                self.assertEqual(len(moves), size * size + passes)
                move = f"P@{chr(96 + size)}{size}"
                self.assertIn(move, moves)
                self.assertNotEqual(sf.get_fen(variant, start, [move]), sf.get_fen(variant, start, []))

    @unittest.skipUnless(" HB " in sf.info(), "requires a Huge boards extension")
    def test_board_512_coordinates(self):
        fen = "21k/20R1/" + "22/" * 19 + "K21 w - - 0 1"
        sf.load_variant_config(
            "[api-board-512:chess]\nmaxFile = v\nmaxRank = 22\n"
            "castling = false\nallowChecks = true\nstartFen = " + fen + "\n"
        )
        self.assertEqual(sf.validate_fen(fen, "api-board-512", False), sf.FEN_OK)
        self.assertIn("u21u22", sf.legal_moves("api-board-512", fen, []))
        moved = "20Rk/" + "22/" * 20 + "K21 b - - 1 1"
        self.assertEqual(sf.get_fen("api-board-512", fen, ["u21u22"]), moved)
        self.assertEqual(json.loads(sf.variant_info("api-board-512"))["board"]["width"], 22)

    @unittest.skipUnless(" VLB " in sf.info() or " HB " in sf.info(), "requires a large-board extension")
    def test_thai_notation_falls_back_on_large_board_coordinates(self):
        fen = "15k/14R1/" + "16/" * 13 + "K15 w - - 0 1"
        sf.load_variant_config(
            "[api-thai-large:chess]\nmaxFile = p\nmaxRank = 16\n"
            "castling = false\nallowChecks = true\nstartFen = " + fen + "\n"
        )
        self.assertEqual(sf.get_san("api-thai-large", fen, "o15o16", False, sf.NOTATION_THAI_SAN), "ร-o16+")
        self.assertIn("o16", sf.get_san("api-thai-large", fen, "o15o16", False, sf.NOTATION_THAI_LAN))

    @classmethod
    def setUpClass(cls):
        with open(ROOT_DIR / "src" / "variants.ini", "r", encoding="utf-8") as f:
            sf.load_variant_config(f.read())

    def test_is_capture_invalid_move(self):
        with self.assertRaises(ValueError):
            sf.is_capture("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", [], "invalid")

    def test_validate_position_reports_encoding_failure(self):
        with self.assertRaises((ValueError, UnicodeEncodeError)):
            sf.validate_position("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", ["\udcff"])

    def test_game_result_not_terminal(self):
        res = sf.game_result("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", [])
        self.assertEqual(res, sf.VALUE_NONE)

    def test_stalemate_precedes_optional_draw(self):
        sf.load_variant_config("[api-stalemate-claim-precedence:chess]\nstalemateValue = loss\n")
        fen = "7k/5Q2/6K1/8/8/8/8/8 b - - 100 51"
        self.assertEqual(sf.legal_moves("api-stalemate-claim-precedence", fen, []), [])
        self.assertTrue(sf.is_optional_game_end("api-stalemate-claim-precedence", fen, [])[0])
        self.assertEqual(sf.game_result("api-stalemate-claim-precedence", fen, []), -sf.VALUE_MATE)

    def test_castling_piece_file_disambiguation(self):
        # A leading file letter can disambiguate a non-king castling piece
        # (upstream #1087/#1089). Validation must accept it and FEN output
        # must round-trip it for black; bogus flags still fail.
        sf.load_variant_config(
            "[castlingqueen-api:chess]\n"
            "castlingKingPiece = q\n"
            "startFen = rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBKQBNR w KQkq - 0 1\n"
        )
        fen = "r1q1q1r1/8/3k4/8/8/8/8/4K3 w ega - 0 1"
        self.assertEqual(sf.validate_fen(fen, "castlingqueen-api", True), sf.FEN_OK)
        self.assertEqual(sf.get_fen("castlingqueen-api", fen, [], True), fen)
        self.assertNotEqual(
            sf.validate_fen("r1q1q1r1/8/3k4/8/8/8/8/4K3 w eia - 0 1",
                            "castlingqueen-api", True), sf.FEN_OK)

    def test_pseudo_royal_combination_rejected(self):
        # gives_check() ignores pseudo-royal checks, so check-restricting
        # settings are rejected with extinctionPseudoRoyal or pseudoRoyalTypes
        # (upstream #1056).
        for variant_key in ("extinctionValue = loss\nextinctionPieceTypes = k\n"
                            "extinctionPseudoRoyal = true\n",
                            "pseudoRoyalTypes = k\n"):
            for name, extra in (("nocheck", "checking = false\n"),
                                ("sittu", "sittuyinPromotion = true\n")):
                suffix = "ext" if "extinctionPseudoRoyal" in variant_key else "prt"
                sf.load_variant_config(
                    f"[api-{name}-{suffix}-pseudo:chess]\n"
                    "king = -\ncommoner = k\ncastling = false\n"
                    + extra
                    + variant_key)
                self.assertNotIn(f"api-{name}-{suffix}-pseudo", sf.variants())

    def test_validate_fen_out_of_bounds(self):
        # Inputs that used to write/read outside the board in upstream (#1090).
        # FSX's guards already reject all of them; pin that behavior.
        cases = (
            ("shogi", "lnsgkgsnl/1r5b14ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL[-] w 0 1"),
            ("shogi", " w 0 1"),
            ("chess", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkqz - 0 1"),
        )
        for variant, fen in cases:
            self.assertNotEqual(sf.validate_fen(fen, variant), sf.FEN_OK)
        with open(ROOT_DIR / "src" / "variants.ini", encoding="utf-8") as f:
            sf.load_variant_config(f.read())
        fen = "6*3/3**3*1/2*2**1**/q2*2*3/*3*3*1/1**q*Qq*2/4*1**1*/3**1**qQ/1*Q*1*Q1*1/2*2*3* b r - 33 17"
        self.assertNotEqual(sf.validate_fen(fen, "amazons"), sf.FEN_OK)

    def test_pseudo_royal_perpetual_check(self):
        # Perpetual check applies to all royal pieces, including pseudo-royals
        # (Sho-Shogi crown prince). Upstream #1056 / official rules.
        sf.load_variant_config(
            "[api-perpetual-pseudo-royal:chess]\n"
            "king = -\n"
            "commoner = k\n"
            "castlingKingPiece = k\n"
            "extinctionValue = loss\n"
            "extinctionPieceTypes = k\n"
            "extinctionPseudoRoyal = true\n"
            "perpetualCheckIllegal = true\n"
        )
        fen = "4k3/8/8/8/8/8/8/K2R4 w - - 0 1"
        cycle = 2 * ["d1e1", "e8d8", "e1d1", "d8e8"]
        self.assertEqual(
            sf.is_optional_game_end("api-perpetual-pseudo-royal", fen, cycle),
            (True, -sf.VALUE_MATE))
        self.assertEqual(
            sf.game_result("api-perpetual-pseudo-royal", fen, cycle),
            -sf.VALUE_MATE)
        # A single non-terminal repetition cycle remains undetermined.
        self.assertEqual(
            sf.game_result("api-perpetual-pseudo-royal", fen, cycle[:4]),
            sf.VALUE_NONE)

    def test_pseudo_royal_san_check_suffixes(self):
        # gives_check() does not see pseudo-royal checks, so SAN must use the
        # post-move broad check state (upstream #1056).
        fen = "8/8/8/8/5R2/8/6R1/3Kn2k w - - 0 1"
        self.assertEqual(sf.get_san("atomic", fen, "f4f1"), "Rf1#")
        self.assertEqual(sf.get_san("atomic", fen, "g2g1"), "Rg1+")
        self.assertEqual(
            sf.get_san("atomic", "rnbqkbnr/ppp2ppp/8/8/8/8/PPP2PPP/RNBQKBNR w KQkq - 0 4", "d1d7"),
            "Qd7#")
        # allowChecks=true leaves pos.checkers() empty, so SAN must still use
        # gives_check(m).
        sf.load_variant_config(
            "[api-allowchecks-san:chess]\n"
            "castling = false\n"
            "allowChecks = true\n"
        )
        self.assertEqual(
            sf.get_san("api-allowchecks-san", "7k/6R1/8/8/8/8/8/K7 w - - 0 1", "g7g8"),
            "Rg8+")
        # allowChecks pseudo-royal games keep checkers() empty, so a pseudo-royal
        # threat gets no suffix and the post-move probe can be skipped.
        sf.load_variant_config(
            "[api-allowchecks-pseudoroyal:chess]\n"
            "king = -\ncommoner = k\ncastling = false\n"
            "allowChecks = true\npseudoRoyalTypes = k\npseudoRoyalCount = 1\n"
        )
        self.assertEqual(
            sf.get_san("api-allowchecks-pseudoroyal", "7k/8/8/8/8/8/7R/K7 w - - 0 1", "h2h7"),
            "Rh7")

    def test_pseudo_royal_drop_checks(self):
        # gives_check() does not see checks of pseudo-royal pieces, so
        # dropChecks=false needs an explicit drop-attack guard (upstream #1056).
        sf.load_variant_config(
            "[api-atomic-nodropchecks:atomic]\n"
            "dropChecks = false\n"
            "pieceDrops = true\n"
            "capturesToHand = true\n"
            "castling = false\n"
        )
        fen = "4k3/8/8/8/8/8/8/4K3[R] w - - 0 1"
        moves = sf.legal_moves("api-atomic-nodropchecks", fen, [])
        self.assertNotIn("R@e2", moves)
        self.assertNotIn("R@a8", moves)
        self.assertIn("R@a1", moves)
        # Touching pseudo-royals are immune, so a drop there is allowed.
        fen = "8/8/8/8/8/8/4k3/4K3[R] w - - 0 1"
        self.assertIn("R@e8", sf.legal_moves("api-atomic-nodropchecks", fen, []))

        # pseudoRoyalTypes without extinctionPseudoRoyal + pseudoRoyalCount
        # overflow + non-diagonal blastDiagonals=false geometry.
        sf.load_variant_config(
            "[api-pseudoroyal-blast-nodropchecks:chess]\n"
            "king = -\n"
            "commoner = k\n"
            "castling = false\n"
            "pseudoRoyalTypes = k\n"
            "blastOnCapture = true\n"
            "dropChecks = false\n"
            "pieceDrops = true\n"
            "capturesToHand = true\n"
            "[api-pseudoroyal-orthoblast-nodropchecks:api-pseudoroyal-blast-nodropchecks]\n"
            "blastDiagonals = false\n"
        )
        # White already has one commoner on a1 (pseudoRoyalCount=1): dropping a
        # second on e7 removes white's pseudo-royalty, so black's k is not
        # blast-immune and K@e7 is an illegal drop check.
        self.assertNotIn(
            "K@e7",
            sf.legal_moves("api-pseudoroyal-blast-nodropchecks",
                            "4k3/8/8/8/8/8/8/K7[K] w - - 0 1", []))
        # With no commoner on board, K@e7 becomes white's sole pseudo-royal so
        # black's touching k is blast-immune and K@e7 is allowed.
        self.assertIn(
            "K@e7",
            sf.legal_moves("api-pseudoroyal-blast-nodropchecks",
                            "4k3/8/8/8/8/8/8/8[K] w - - 0 1", []))
        # Diagonally touching pseudo-royals are blast-immune with
        # blastDiagonals=true, but NOT with blastDiagonals=false.
        diag_fen = "4k3/3K4/8/8/8/8/8/8[R] w - - 0 1"
        self.assertIn("R@e2", sf.legal_moves("api-pseudoroyal-blast-nodropchecks", diag_fen, []))
        self.assertNotIn("R@e2", sf.legal_moves("api-pseudoroyal-orthoblast-nodropchecks", diag_fen, []))

    def test_nmove_yields_to_pseudo_royal_mate(self):
        # The n-move rule must not declare a draw over a pseudo-royal mate
        # (upstream #1054): the mating move escapes the count, while any
        # other move still ends by it. Covers atomic and coregal families.
        self.assertEqual(
            sf.is_optional_game_end("atomic", "8/8/8/8/5R2/8/6R1/3Kn2k w - - 99 50", ["f4f1"]),
            (False, sf.VALUE_NONE))
        self.assertEqual(
            sf.is_optional_game_end("atomic", "8/8/8/8/5R2/8/6R1/3Kn2k w - - 99 50", ["g2g1"]),
            (True, sf.VALUE_DRAW))
        self.assertEqual(
            sf.is_optional_game_end("coregal", "k7/5R2/8/8/5R2/6K1/6PP/7q w - - 99 80", ["f4f1"]),
            (False, sf.VALUE_NONE))

    def test_jcsa_repetition_attacking_moves(self):
        sf.load_variant_config(
            "[api-jcsa-repetition:chess]\n"
            "castling = false\nnFoldRule = 4\nnFoldRuleImmediate = 4\n"
            "nFoldValue = loss\nchasingRule = all\n"
            "customPiece1 = j:KAD\ntwoStepMoves = j:*\n"
        )
        cases = [
            # White alternates attacked victims; Black must win, even though
            # no single pawn is attacked throughout the cycle.
            ("7k/8/8/pp6/8/8/R7/7K b - - 0 1",
             ["h8g8", "a2b2", "g8h8", "b2a2"], sf.VALUE_MATE),
            # An unchanged attack by the stationary rook is not an attacking
            # king move. The neutral repetition loses for Black to move.
            ("7k/8/8/pp6/8/8/R7/7K b - - 0 1",
             ["h8g8", "h1g1", "g8h8", "g1h1"], -sf.VALUE_MATE),
            # Both sides attack: JCSA's neutral-cycle rule applies, rather
            # than Xiangqi's mutual-chase draw.
            ("5k2/7r/8/p7/7P/8/R7/5K2 b - - 0 1",
             ["h7h6", "a2a3", "h6h7", "a3a2"], -sf.VALUE_MATE),
            # A cycle need only include an attacking move, not attack on
            # every move: a2b2 loses the attack, b2a2 restores it.
            ("7k/8/8/p7/8/8/R7/7K b - - 0 1",
             ["h8g8", "a2b2", "g8h8", "b2a2"], sf.VALUE_MATE),
            # Moving the knight exposes the stationary rook's attack.
            ("7k/8/8/p7/8/8/N7/R6K b - - 0 1",
             ["h8g8", "a2c3", "g8h8", "c3a2"], sf.VALUE_MATE),
        ]
        for fen, cycle, expected in cases:
            with self.subTest(fen=fen, cycle=cycle):
                self.assertEqual(sf.game_result("api-jcsa-repetition", fen, cycle * 2), sf.VALUE_NONE)
                self.assertEqual(sf.game_result("api-jcsa-repetition", fen, cycle * 3), expected)

        # Quiet jitto repeats after two plies: the sixth ply is already the
        # fourth occurrence, and the first passer (Black) loses.
        fen = "4k3/7j/8/8/8/8/J7/4K3 b - - 0 1"
        cycle = ["h7h8h7", "a2a3a2"]
        self.assertEqual(sf.game_result("api-jcsa-repetition", fen, cycle * 2), sf.VALUE_NONE)
        self.assertEqual(sf.game_result("api-jcsa-repetition", fen, cycle * 3), -sf.VALUE_MATE)

        sf.load_variant_config(
            "[api-jcsa-royal-repetition:api-jcsa-repetition]\n"
            "allowChecks = true\npseudoRoyalTypes = k\nperpetualCheckIllegal = true\n"
        )
        # Royal attacks may be ignored in Chu, but continuous checking still
        # takes precedence when both players also make attacking moves.
        fen = "R6k/8/8/8/8/6P1/2r3P1/7K b - - 0 1"
        cycle = ["c2c3", "a8b8", "c3c2", "b8a8"]
        self.assertEqual(sf.game_result("api-jcsa-royal-repetition", fen, cycle * 3), sf.VALUE_MATE)

        sf.load_variant_config(
            "[api-jcsa-prince-repetition:api-jcsa-royal-repetition]\n"
            "commoner = y\npseudoRoyalTypes = ky\n"
        )
        # With both King and Prince, aiming at the King is an ordinary attack:
        # both players attack, so the neutral-cycle loser is Black to move.
        fen = "R6k/5y2/8/8/8/6P1/2r3P1/7K b - - 0 1"
        self.assertEqual(sf.game_result("api-jcsa-prince-repetition", fen, cycle * 3), -sf.VALUE_MATE)

    def test_move_list_rejects_invalid_move(self):
        # Whole-request contract: one bad token fails the call.
        with self.assertRaisesRegex(ValueError, "Invalid move 'bogus'"):
            sf.game_result(
                "chess",
                "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                ["e2e4", "bogus", "g1f3"],
            )

    def test_position_rejects_invalid_fen(self):
        with self.assertRaisesRegex(ValueError, "Invalid FEN"):
            sf.legal_moves("chess", "not-a-fen", [])

    def test_game_result_nonroyal_draw_threshold(self):
        sf.load_variant_config(
            "[api-nonroyal-draw:chess]\nnonRoyalDrawThreshold = 2\n"
        )
        # Quiet 1-vs-1 endgame is drawn ...
        res = sf.game_result(
            "api-nonroyal-draw", "4k3/8/8/8/8/8/8/R3K3 w - - 0 1", []
        )
        self.assertEqual(res, 0)
        # ... while 2-vs-1 plays on.
        res = sf.game_result(
            "api-nonroyal-draw", "4k3/8/8/8/8/8/8/RR2K3 w - - 0 1", []
        )
        self.assertEqual(res, sf.VALUE_NONE)

    def test_crush_terminal_capture_transfer(self):
        sf.load_variant_config(
            "[api-crush-transfer:chess]\n"
            "king = -\n"
            "commoner = k\n"
            "castling = false\n"
            "crushTurns = 1\n"
            "extinctionValue = loss\n"
            "extinctionPieceTypes = k\n"
            "extinctionSimulValue = draw\n"
            "pieceDrops = true\n"
            "captureType = hand\n"
            "pocketSize = 6\n"
            "startFen = 8/8/4k3/8/4K3/4P3/8/4Q3[Q] w - - 0 1\n"
        )
        # Start at gamePly=1 (b - - 0 1) with crushTurns=1 so ply 2 is a collapse ply.
        root = "8/8/4K3/4r3/8/4k3/8/8[] b - - 0 1"
        expected = "8/8/4r3/8/8/4k3/8/8[k] w - - 0 2"
        self.assertIn("*", sf.get_fen("api-crush-transfer", root, ["e5d5"]))
        self.assertEqual(sf.get_fen("api-crush-transfer", root, ["e5e6"]), expected)
        self.assertEqual(sf.validate_fen(expected, "api-crush-transfer", False), sf.FEN_OK)
        self.assertEqual(sf.game_result("api-crush-transfer", root, ["e5e6"]), -sf.VALUE_MATE)
        self.assertEqual(sf.game_result("api-crush-transfer", expected, []), -sf.VALUE_MATE)
        self.assertEqual(sf.legal_moves("api-crush-transfer", expected, []), [])

    def test_game_result_does_not_infer_draw_without_royals(self):
        sf.load_variant_config(
            "[api-no-royal-result:chess]\n"
            "king = -\n"
            "castling = false\n"
            "pass = true\n"
            "nMoveRule = 0\n"
            "startFen = 8/8/8/8/8/8/8/8 w - - 0 1\n"
        )
        fen = "8/8/8/8/8/8/8/8 w - - 0 1"
        self.assertEqual(sf.legal_moves("api-no-royal-result", fen, []), ["0000"])
        self.assertEqual(sf.has_insufficient_material("api-no-royal-result", fen, []),
                         (True, True))
        self.assertFalse(sf.is_immediate_game_end("api-no-royal-result", fen, [])[0])
        self.assertEqual(sf.game_result("api-no-royal-result", fen, []), sf.VALUE_NONE)

    def test_load_variant_config_reports_added_count(self):
        # Loading is add-only: redefinitions are skipped, never replaced.
        added = sf.load_variant_config(
            "[api-load-count:chess]\n"
            "startFen = 8/8/8/8/8/8/8/4K2k w - - 0 1\n"
        )
        self.assertEqual(added, 1)
        reloaded = sf.load_variant_config(
            "[api-load-count:chess]\n"
            "startFen = 8/8/8/8/8/8/8/4K2k w - - 0 1\n"
        )
        self.assertEqual(reloaded, 0)
        self.assertEqual(sf.load_variant_config(""), 0)

    def test_game_result_material_counting_armageddon(self):
        # The armageddon stalemate resolves decisively through engine-level
        # material counting, identically in every binding (not via the
        # binding-layer counting fallback).
        res = sf.game_result(
            "armageddon",
            "2Q2bnr/4p1pq/5pkr/7p/7P/4P3/PPPP1PP1/RNB1KBNR w KQ - 1 10",
            ["c8e6"],
        )
        self.assertEqual(res, sf.VALUE_MATE)

    def test_game_result_checkmate_is_draw(self):
        # Variants where checkmate itself is a draw must report a draw, not a
        # loss: there is no mate score to normalize to.
        sf.load_variant_config(
            "[api-matedraw-only:chess]\ncheckmateValue = draw\n"
        )
        res = sf.game_result(
            "api-matedraw-only",
            "rnb1kbnr/pppp1ppp/8/4p3/5PPq/8/PPPPP2P/RNBQKBNR w KQkq - 0 1",
            [],
        )
        self.assertEqual(res, 0)

    def test_game_result_material_counting_overrides_draw(self):
        # A drawn terminal (here checkmate-is-a-draw) still resolves through
        # material counting when the variant enables it, matching the
        # ffish.js/DLL result() fallback. Black draw odds decide for Black.
        sf.load_variant_config(
            "[api-matedraw-count:chess]\n"
            "checkmateValue = draw\n"
            "materialCounting = blackdrawodds\n"
        )
        res = sf.game_result(
            "api-matedraw-count",
            "rnb1kbnr/pppp1ppp/8/4p3/5PPq/8/PPPPP2P/RNBQKBNR w KQkq - 0 1",
            [],
        )
        self.assertEqual(res, -sf.VALUE_MATE)

    def test_validate_fen_gating_mask_suffix(self):
        good = (
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe]"
            " w KQkq|11111111/11111111 - 0 1"
        )
        self.assertEqual(sf.validate_fen(good, "seirawan", False), sf.FEN_OK)
        for bad in (
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe]"
            " w KQkq|garbage - 0 1",
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe]"
            " w KQkq|1111111/11111111 - 0 1",
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe]"
            " w KQkq|11111111 - 0 1",
        ):
            self.assertEqual(sf.validate_fen(bad, "seirawan", False), sf.FEN_INVALID_CASTLING_INFO)

    def test_parser_whitespace_and_inheritance_contract(self):
        sf.load_variant_config(
            "[api-two-boards:chess]\n"
            "twoBoards = true   \n"
            "[api-capture-hand:chess]\n"
            "captureType = hand   \n"
            "[api-spaced-parent:chess]\n"
            "twoBoards = true\n"
            "[api-spaced-child:api-spaced-parent]\n"
        )
        self.assertTrue(sf.two_boards("api-two-boards"))
        self.assertTrue(sf.captures_to_hand("api-capture-hand"))
        self.assertTrue(sf.two_boards("api-spaced-child"))

    def test_validation_returns_binding_status_for_parser_diagnostics(self):
        sf.load_variant_config(
            """
[api-counter-diagnostics:gothic]
maxRank = 8
maxFile = 8
checkCounting = true
startFen = 4k3/8/8/8/8/8/8/4K3 w - - 0 1
"""
        )
        self.assertEqual(
            sf.validate_fen(
                "4k3/8/8/8/8/8/8/4K3 w - - x 1 +0+0",
                "api-counter-diagnostics",
                False,
            ),
            sf.FEN_INVALID_HALF_MOVE_COUNTER,
        )
        self.assertEqual(
            sf.validate_fen(
                "4k3/8/8/8/8/8/8/4K3 w - - 0 x +0+0",
                "api-counter-diagnostics",
                False,
            ),
            sf.FEN_INVALID_MOVE_COUNTER,
        )

    def test_fen_bounds_and_side_to_move_validation(self):
        with open(ROOT_DIR / "src" / "variants.ini", "r", encoding="utf-8") as f:
            sf.load_variant_config(f.read())

        chess_fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR"
        self.assertEqual(
            sf.validate_fen(f"{chess_fen} ww KQkq - 0 1", "chess", False),
            sf.FEN_INVALID_SIDE_TO_MOVE,
        )
        self.assertEqual(
            sf.validate_fen(f"{chess_fen} w KQkq a9 0 1", "chess", False),
            sf.FEN_INVALID_EN_PASSANT_SQ,
        )
        self.assertEqual(
            sf.validate_fen(
                "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/9 w KQkq - 0 1",
                "chess",
                False,
            ),
            sf.FEN_INVALID_BOARD_GEOMETRY,
        )
        self.assertEqual(
            sf.validate_fen(
                "4k3/8/8/8/8/8/8/4K3[999999999999999999999999P] w - - 0 1",
                "crazyhouse",
                False,
            ),
            sf.FEN_INVALID_POCKET_INFO,
        )

    def test_promotion_origin_validation(self):
        code = r'''
import pyffish

pyffish.load_variant_config(r"""
[api-promotion-origin:chess]
pieceDrops = true
captureType = hand
promotedPieceType = p:q n:q k:q
""")

assert pyffish.validate_fen(
    "4k3/8/8/8/8/8/8/Q~:N3K3[] w - - 0 1", "api-promotion-origin"
) == pyffish.FEN_OK
assert pyffish.validate_fen(
    "4k3/8/8/8/8/8/8/Q~:n3K3[] w - - 0 1", "api-promotion-origin"
) != pyffish.FEN_OK
assert pyffish.validate_fen(
    "4k3/8/8/8/8/8/8/Q~:K3K3[] w - - 0 1", "api-promotion-origin"
) == pyffish.FEN_OK
'''
        subprocess.run([sys.executable, "-c", code], check=True)

    def test_validation_diagnostic_messages_are_exposed_by_the_binding(self):
        code = r'''
import pyffish

pyffish.load_variant_config(r"""
[api-castling-diagnostics:gothic]
castling = true
castlingKingFile = f
castlingKingsideFile = i
castlingQueensideFile = c
castlingRookKingsideFile = j
castlingRookQueensideFile = b
startFen = 10/10/10/10/10/10/10/1R3K3R w JQ - 0 1

[api-counter-diagnostics:gothic]
maxRank = 8
maxFile = 8
checkCounting = true
startFen = 4k3/8/8/8/8/8/8/4K3 w - - 0 1
""")

for fen, variant in [
    ("10/10/10/10/10/10/10/1R3K2R1 w JQ - 0 1", "api-castling-diagnostics"),
    ("10/10/10/10/10/10/10/1R3K6 w KQ - 0 1", "api-castling-diagnostics"),
    ("4k3/8/8/8/8/8/8/4K3 w - - x 1 +0+0", "api-counter-diagnostics"),
    ("4k3/8/8/8/8/8/8/4K3 w - - 0 x +0+0", "api-counter-diagnostics"),
    ("4k3/8/8/8/8/8/8/4K3 w - - 0 1 a0a0", "api-counter-diagnostics"),
]:
    print(f"validate_fen {variant} {pyffish.validate_fen(fen, variant, False)}")
'''
        result = subprocess.run(
            [sys.executable, "-c", code], capture_output=True, text=True, check=True
        )
        diagnostics = result.stdout + result.stderr
        self.assertIn("validate_fen api-castling-diagnostics -5", diagnostics)
        self.assertIn("validate_fen api-counter-diagnostics -2", diagnostics)
        self.assertIn("validate_fen api-counter-diagnostics -1", diagnostics)
        self.assertIn("validate_fen api-counter-diagnostics -13", diagnostics)
        self.assertIn("Invalid half move counter: 'x'.", diagnostics)
        self.assertIn("Invalid move counter: 'x'.", diagnostics)


class TestPublicAPI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(ROOT_DIR / "src" / "variants.ini", "r", encoding="utf-8") as f:
            sf.load_variant_config(f.read())

    def test_metadata_and_variant_listing(self):
        self.assertEqual(len(sf.version()), 3)
        self.assertTrue(sf.info().startswith("Fairy-Stockfish"))
        self.assertIn("chess", sf.variants())
        self.assertIn("shogun", sf.variants())
        self.assertIn("hostage", sf.variants())

    def test_rookmate_and_omitted_castling_fen_validation(self):
        self.assertIn("rookmate", sf.variants())
        rookmate_board = "rnbqcbnk/pppppppp/8/8/8/8/PPPPPPPP/RNBQCBNK"
        self.assertEqual(
            sf.validate_fen(f"{rookmate_board} w 7+7 0 1", "rookmate", False),
            sf.FEN_OK,
        )
        self.assertEqual(
            sf.validate_fen(f"{rookmate_board} w 7+7", "rookmate", False),
            sf.FEN_OK,
        )
        self.assertEqual(
            sf.validate_fen(f"{rookmate_board} w 0 1 +2+0", "rookmate", False),
            sf.FEN_OK,
        )
        self.assertEqual(
            sf.validate_fen(f"{rookmate_board} w 7+7 x 1", "rookmate", False),
            sf.FEN_INVALID_HALF_MOVE_COUNTER,
        )
        self.assertEqual(
            sf.validate_fen(f"{rookmate_board} w 7+7 0 x", "rookmate", False),
            sf.FEN_INVALID_MOVE_COUNTER,
        )
        self.assertEqual(
            sf.validate_fen(
                "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w 7+7 0 1", "chess", False
            ),
            sf.FEN_INVALID_CASTLING_INFO,
        )
        self.assertEqual(
            sf.validate_fen(
                "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0",
                "chess",
                False,
            ),
            sf.FEN_OK,
        )
        self.assertEqual(
            sf.validate_fen("rbsgk/4p/5/P4/KGSBR b 2P 1", "minishogi", False),
            sf.FEN_OK,
        )
        if "shogi" in sf.variants():
            self.assertEqual(
                sf.validate_fen(
                    "lnsgkgsnl/1r5b1/ppppppppp/9/9/9/PPPPPPPPP/1B5R1/LNSGKGSNL b 2P 1",
                    "shogi",
                    False,
                ),
                sf.FEN_OK,
            )

    def test_installed_stub_matches_extension_exports(self):
        stub_path = Path(sf.__file__).resolve().parent / "pyffish.pyi"
        self.assertTrue(stub_path.is_file(), f"typing stub not installed beside extension: {stub_path}")
        stub_names = {
            next(name for name in match if name)
            for match in re.findall(
                r"^(?:def|class)\s+([A-Za-z_]\w*)|^([A-Z][A-Z0-9_]*):",
                stub_path.read_text(encoding="utf-8"),
                re.MULTILINE,
            )
        }
        extension_names = {name for name in dir(sf) if not name.startswith("_")}
        self.assertEqual(extension_names, stub_names)

    def test_option_and_variant_shape_contract(self):
        self.assertIsNone(sf.set_option("UCI_Variant", "capablanca"))
        with self.assertRaisesRegex(ValueError, "No such option 'DefinitelyNotAnOption'"):
            sf.set_option("DefinitelyNotAnOption", "value")
        self.assertFalse(sf.two_boards("chess"))
        self.assertTrue(sf.two_boards("bughouse"))
        self.assertFalse(sf.captures_to_hand("seirawan"))
        self.assertTrue(sf.captures_to_hand("shouse"))

    def test_option_and_start_fen(self):
        sf.set_option("Verbosity", 0)
        self.assertIn(" w ", sf.start_fen("chess"))
        self.assertEqual(
            sf.start_fen("capablanca"),
            "rnabqkbcnr/pppppppppp/10/10/10/10/PPPPPPPPPP/RNABQKBCNR w KQkq - 0 1",
        )
        self.assertEqual(
            sf.start_fen("xiangqi"),
            "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w - - 0 1",
        )
        with self.assertRaisesRegex(ValueError, "No such variant"):
            sf.start_fen("this_variant_does_not_exist")

    def test_standard_chess_variant_aliases(self):
        fen = sf.start_fen("chess")
        expected_moves = sf.legal_moves("chess", fen, [])
        for alias in ("", "Standard", "standard"):
            with self.subTest(alias=alias):
                self.assertEqual(sf.start_fen(alias), fen)
                self.assertEqual(sf.legal_moves(alias, fen, []), expected_moves)

    def test_move_and_serialization_shapes(self):
        fen = sf.start_fen("chess")
        moves = sf.legal_moves("chess", fen, [])
        self.assertIsInstance(moves, list)
        self.assertIn("e2e4", moves)
        self.assertIsInstance(sf.get_fen("chess", fen, ["e2e4"]), str)
        self.assertIsInstance(sf.get_san("chess", fen, "e2e4"), str)

    def test_variant_info(self):
        info = json.loads(sf.variant_info("chess"))
        self.assertEqual(info["schemaVersion"], 2)
        self.assertEqual(info["name"], "chess")
        self.assertEqual(info["board"]["width"], 8)
        self.assertEqual(info["board"]["height"], 8)
        self.assertEqual(info["board"]["startFen"], sf.start_fen("chess"))
        self.assertEqual([piece["fen"]["white"] for piece in info["pieces"]], ["P", "N", "B", "R", "Q", "K"])
        self.assertEqual(info["gameEnd"]["kingType"], "king")
        self.assertEqual(info["gameEnd"]["checking"], "true")
        self.assertEqual(info["gameEnd"]["nFoldValueByColor"], {"white": "draw", "black": "draw"})
        self.assertEqual(info["gameEnd"]["stalemateValueByColor"], {"white": "draw", "black": "draw"})
        self.assertEqual(info["gameEnd"]["checkmateValueByColor"], {"white": "loss", "black": "loss"})
        self.assertEqual(info["extinction"]["valueByColor"], {"white": "none", "black": "none"})
        self.assertEqual(info["royalPieceTypes"], ["king"])
        self.assertFalse(info["castling"]["wins"]["white"]["kingSide"])
        self.assertIsInstance(info["protocol"]["pieceToCharTable"], str)
        self.assertNotIn("pieceTypesByFile", info["promotion"])
        self.assertNotIn("pieceTypesByRank", info["promotion"])
        self.assertEqual(info["promotion"]["promotedPieceTypes"], {})
        self.assertEqual(info["promotion"]["captureDemotedPieceTypes"], {})
        self.assertFalse(info["promotion"]["declineRule"])

        sf.load_variant_config(
            "[api-symbol-piece-region:chess]\n"
            "customPiece1 = z!:K\n"
            "promotionRegion = Z(a7);\n"
        )
        symbol_region = json.loads(sf.variant_info("api-symbol-piece-region"))
        self.assertEqual(
            symbol_region["promotion"]["regionsByPiece"]["white"]["byPiece"]["custom1"],
            ["a7"],
        )

        janggi_info = json.loads(sf.variant_info("janggi"))
        self.assertIn("e2", janggi_info["board"]["diagonalLines"])
        self.assertEqual(janggi_info["movement"]["soldierPromotionRank"], 1)
        self.assertEqual(json.loads(sf.variant_info("racingkings"))["gameEnd"]["checking"], "false")

        sf.load_variant_config("[variantinfocheckless:chess]\nchecking = onlyMate\n")
        self.assertEqual(json.loads(sf.variant_info("variantinfocheckless"))["gameEnd"]["checking"], "onlyMate")

        sf.load_variant_config("[variantinfocustomroyal:chess]\nking = k:KN\n")
        custom_royal = json.loads(sf.variant_info("variantinfocustomroyal"))
        king = next(piece for piece in custom_royal["pieces"] if piece["type"] == "king")
        self.assertEqual(king["customBetza"], "KN")

        sf.load_variant_config(
            "[variantinforesultcolors:chess]\n"
            "extinctionValue = loss\n"
            "extinctionValueWhite = win\n"
            "extinctionPieceTypes = q\n"
            "nFoldValue = loss\n"
            "nFoldValueWhite = draw\n"
            "stalemateValueWhite = loss\n"
            "checkmateValueWhite = win\n"
        )
        result_colors = json.loads(sf.variant_info("variantinforesultcolors"))
        self.assertEqual(result_colors["extinction"]["value"], "loss")
        self.assertEqual(result_colors["extinction"]["valueByColor"], {"white": "win", "black": "loss"})
        self.assertEqual(result_colors["gameEnd"]["nFoldValue"], "loss")
        self.assertEqual(result_colors["gameEnd"]["nFoldValueByColor"], {"white": "draw", "black": "loss"})
        self.assertEqual(result_colors["gameEnd"]["stalemateValue"], "draw")
        self.assertEqual(result_colors["gameEnd"]["stalemateValueByColor"], {"white": "loss", "black": "draw"})
        self.assertEqual(result_colors["gameEnd"]["checkmateValue"], "loss")
        self.assertEqual(result_colors["gameEnd"]["checkmateValueByColor"], {"white": "win", "black": "loss"})

        sf.load_variant_config(
            "[variantinfocomposable:chess]\n"
            "freezePieceTypes = b\n"
            "freezeImmunePieceTypes = p\n"
            "freezeDiagonals = false\n"
            "freezeAttackedSquares = true\n"
            "freezeSameType = true\n"
            "trapRegion = d4\n"
            "trapProtection = friendly-orthogonal\n"
        )
        composable = json.loads(sf.variant_info("variantinfocomposable"))
        self.assertEqual(composable["movement"]["freezePieceTypes"], ["bishop"])
        self.assertEqual(composable["movement"]["freezeImmunePieceTypes"], ["pawn"])
        self.assertFalse(composable["movement"]["freezeDiagonals"])
        self.assertTrue(composable["movement"]["freezeAttackedSquares"])
        self.assertTrue(composable["movement"]["freezeSameType"])
        self.assertEqual(composable["capture"]["trapRegion"], ["d4"])
        self.assertEqual(composable["capture"]["trapProtection"], "friendly-orthogonal")

        sf.load_variant_config(
            "[variantinfodrops:chess]\n"
            "dropNoCheckmate = n\n"
            "dropOppositeColoredBishop = true\n"
        )
        drops = json.loads(sf.variant_info("variantinfodrops"))
        self.assertEqual(drops["gameEnd"]["noCheckmateTypes"], {"white": ["knight"], "black": ["knight"]})
        self.assertEqual(drops["drops"]["oppositeColorTypes"], {"white": ["bishop"], "black": ["bishop"]})

        sf.load_variant_config(
            "[variantinfotwostep:chess]\n"
            "customPiece1 = l:ADNWK\n"
            "twoStepMoves = l:*\n"
        )
        twostep = json.loads(sf.variant_info("variantinfotwostep"))
        self.assertEqual(twostep["movement"]["twoStepMoves"], {"custom1": "*"})
        self.assertEqual(json.loads(sf.variant_info("chess"))["movement"]["twoStepMoves"], {})

        sf.load_variant_config(
            "[variantinfohook:chess]\n"
            "customPiece1 = h:0\n"
            "hookMoves = h:R-sR\n"
        )
        hook = json.loads(sf.variant_info("variantinfohook"))
        self.assertEqual(hook["movement"]["hookMoves"],
                         {"custom1": {"pairs": "N>E,N>W,S>E,S>W",
                                      "firstRange": 0, "secondRange": 0}})
        self.assertEqual(json.loads(sf.variant_info("chess"))["movement"]["hookMoves"], {})

        sf.load_variant_config(
            "[variantinfocrush:chess]\n"
            "king = -\n"
            "commoner = k\n"
            "castlingKingPiece = k\n"
            "crushTurns = 2\n"
            "crushLimit = 3\n"
            "extinctionValue = loss\n"
            "extinctionPieceTypes = k\n"
            "extinctionSimulValue = draw\n"
        )
        crush = json.loads(sf.variant_info("variantinfocrush"))
        self.assertEqual(crush["movement"]["crushTurns"], 2)
        self.assertEqual(crush["movement"]["crushLimit"], 3)
        self.assertEqual(crush["extinction"]["simulValue"], "draw")

        with self.assertRaisesRegex(ValueError, "Unknown variant"):
            sf.variant_info("does-not-exist")

        for variant in sf.variants():
            with self.subTest(variant=variant):
                self.assertEqual(json.loads(sf.variant_info(variant))["name"], variant)

    def test_public_predicate_return_types(self):
        fen = sf.start_fen("chess")
        self.assertIsInstance(sf.is_capture("chess", fen, [], "e2e4"), bool)
        self.assertIsInstance(sf.get_san_moves("chess", fen, ["e2e4", "e7e5"]), list)
        self.assertEqual(sf.get_san_moves("chess", fen, ["e2e4", "e7e5"]), ["e4", "e5"])
        self.assertIsInstance(sf.gives_check("chess", fen, ["e2e4"]), bool)
        self.assertIsInstance(sf.piece_to_partner("chess", fen, ["e2e4"]), str)
        self.assertIsInstance(sf.evaluate("chess", fen, []), int)
        self.assertEqual(sf.game_result("chess", fen, []), sf.VALUE_NONE)
        immediate = sf.is_immediate_game_end("chess", fen, [])
        optional = sf.is_optional_game_end("chess", fen, [])
        self.assertIsInstance(immediate, tuple)
        self.assertEqual(len(immediate), 2)
        self.assertIsInstance(immediate[0], bool)
        self.assertIsInstance(immediate[1], int)
        self.assertIsInstance(optional, tuple)
        self.assertEqual(len(optional), 2)
        self.assertIsInstance(optional[0], bool)
        self.assertIsInstance(optional[1], int)
        self.assertEqual(immediate, (False, sf.VALUE_NONE))
        self.assertEqual(optional, (False, sf.VALUE_NONE))
        self.assertIsInstance(sf.has_insufficient_material("chess", fen, []), tuple)

    def test_free_drops_disable_insufficient_material(self):
        # Free drops mean material can always be replenished, so an empty
        # board or bare kings are never insufficient material (cf. snort).
        sf.load_variant_config(
            "[freedrop-api-material:chess]\n"
            "pieceDrops = true\n"
            "freeDrops = true\n"
            "castling = false\n"
        )
        self.assertEqual(sf.has_insufficient_material("go9", sf.start_fen("go9"), []),
                         (False, False))
        bare_kings = "4k3/8/8/8/8/8/8/4K3 w - - 0 1"
        self.assertEqual(sf.has_insufficient_material("freedrop-api-material", bare_kings, []),
                         (False, False))
        self.assertEqual(sf.game_result("freedrop-api-material", bare_kings, []), sf.VALUE_NONE)
        self.assertEqual(sf.has_insufficient_material("chess", bare_kings, []),
                         (True, True))

    def test_draw_odds_insufficient_material(self):
        # Black has draw odds in armageddon: Black is never materially
        # insufficient, while White still reports insufficient mating
        # material even though material counting makes stalemate decisive.
        for fen in (
            "k7/8/8/8/8/8/8/K7 w - - 0 1",
            "k7/8/8/8/8/8/8/K7 b - - 0 1",
            "k7/8/8/8/8/8/8/KN6 w - - 0 1",
            "k7/8/8/8/8/8/8/KB6 b - - 0 1",
            "kn6/8/8/8/8/8/8/K7 w - - 0 1",
        ):
            with self.subTest(fen=fen):
                self.assertEqual(sf.has_insufficient_material("armageddon", fen, []),
                                 (True, False))
        self.assertEqual(sf.has_insufficient_material(
            "armageddon", "k7/8/8/8/8/8/8/KR6 w - - 0 1", []), (False, False))
        self.assertEqual(sf.game_result(
            "armageddon", "k7/8/8/8/8/8/8/K7 w - - 0 1", []), sf.VALUE_NONE)

        sf.load_variant_config("[api-whitedrawodds:chess]\n"
                               "materialCounting = whitedrawodds\n")
        self.assertEqual(sf.has_insufficient_material(
            "api-whitedrawodds", "k7/8/8/8/8/8/8/K7 w - - 0 1", []), (False, True))
        self.assertEqual(sf.has_insufficient_material(
            "api-whitedrawodds", "kn6/8/8/8/8/8/8/K7 b - - 0 1", []), (False, True))

        # Non-draw-odds material counting keeps the conservative guard.
        sf.load_variant_config("[api-unweighted-count:chess]\n"
                               "materialCounting = unweighted\n")
        self.assertEqual(sf.has_insufficient_material(
            "api-unweighted-count", "k7/8/8/8/8/8/8/K7 w - - 0 1", []), (False, False))

    def test_two_leg_pieces_disable_insufficient_material_shortcut(self):
        sf.load_variant_config(
            "[lion-api-adjudication:chess]\n"
            "customPiece1 = h:0\n"
            "hookMoves = h:R-R\n"
            "castling = false\n"
        )
        fen = "7k/8/8/8/8/8/H7/K7 w - - 0 1"
        self.assertIn("a2a3b3", sf.legal_moves("lion-api-adjudication", fen, []))
        self.assertEqual(sf.has_insufficient_material("lion-api-adjudication", fen, []),
                         (False, False))
        self.assertEqual(sf.game_result("lion-api-adjudication", fen, []), sf.VALUE_NONE)
        self.assertEqual(sf.has_insufficient_material("chess", "7k/8/8/8/8/8/8/K7 w - - 0 1", []),
                         (True, True))

    def test_multiple_pseudo_royals_end_only_when_last_is_captured(self):
        sf.load_variant_config(
            "[multi-royal-capture:chess]\n"
            "customPiece1 = a:K\n"
            "allowChecks = true\n"
            "pseudoRoyalTypes = ka\n"
            "pseudoRoyalCount = 1\n"
            "pseudoRoyalValue = loss\n"
        )

        king_and_prince = "7k/8/8/8/8/8/r7/K6A b - - 0 1"
        prince_and_king = "7k/8/8/8/8/8/7r/K6A b - - 0 1"
        lone_king = "7k/8/8/8/8/8/r7/K7 b - - 0 1"
        self.assertEqual(sf.is_immediate_game_end("multi-royal-capture", king_and_prince,
                                                  ["a2a1"])[0], False)
        self.assertEqual(sf.is_immediate_game_end("multi-royal-capture", prince_and_king,
                                                  ["h2h1"])[0], False)
        self.assertEqual(sf.is_immediate_game_end("multi-royal-capture", lone_king,
                                                  ["a2a1"])[0], True)

        attacked_king = "1r5k/8/8/8/8/8/8/K7 w - - 0 1"
        self.assertIn("a1b1", sf.legal_moves("multi-royal-capture", attacked_king, []))

    def test_promotion_decline_persists_until_capture_or_zone_exit(self):
        sf.load_variant_config(
            "[promotion-decline:chess]\n"
            "customPiece1 = a:K\n"
            "promotionRegionWhite = *7 *8\n"
            "promotionRegionBlack = *2 *1\n"
            "promotionPieceTypes = q\n"
            "promotedPieceType = a:q\n"
            "promotionDeclineRule = true\n"
            "mandatoryPawnPromotion = false\n"
            "mandatoryPiecePromotion = false\n"
        )
        self.assertTrue(json.loads(sf.variant_info("promotion-decline"))["promotion"]["declineRule"])
        fen = "1r5k/8/A7/8/8/8/8/K7 w - - 0 1"
        self.assertIn("a6a7+", sf.legal_moves("promotion-decline", fen, []))

        after_declining = sf.legal_moves("promotion-decline", fen, ["a6a7", "h8g8"])
        self.assertIn("a7b7", after_declining)
        self.assertNotIn("a7b7+", after_declining)

        after_capture = sf.legal_moves("promotion-decline", fen, ["a6a7", "h8g8"])
        self.assertIn("a7b8+", after_capture)

        after_leaving_and_reentering = sf.legal_moves(
            "promotion-decline", fen, ["a6a7", "h8g8", "a7a6", "g8h8"])
        self.assertIn("a6a7+", after_leaving_and_reentering)

    def test_lion_hidden_protector_xray(self):
        sf.load_variant_config(
            "[lion-xray:chess]\n"
            "maxFile = h\n"
            "customPiece1 = l:KAD\n"
            "customPiece2 = m:K\n"
            "king = -\n"
            "commoner = k\n"
            "checking = false\n"
            "castling = false\n"
            "twoStepMoves = l:* m:*\n"
            "lionMoveTypes = l m\n"
            "lionCapturingRule = true\n"
            "lionInsignificantPieces = p\n"
        )
        # Cub b3 blocks rook a3 from lion d3; b3c3d3 (pawn, then lion)
        # vacates b3 and uncovers the x-ray: illegal.
        self.assertNotIn("b3c3d3",
                         sf.legal_moves("lion-xray", "8/8/8/8/8/rMpl4/8/8 w - - 0 1", []))
        # No rook: the same distant capture is legal.
        self.assertIn("b3c3d3",
                      sf.legal_moves("lion-xray", "8/8/8/8/8/1Mpl4/8/8 w - - 0 1", []))

    def test_two_leg_via_royal_ends_game(self):
        sf.load_variant_config(
            "[via-royal:chess]\n"
            "customPiece1 = l:KAD\n"
            "twoStepMoves = l:*\n"
            "allowChecks = true\n"
            "castling = false\n"
        )
        # White Lion b2 takes the Black king on c3 and returns (igui).
        # The royal falls on the bend square, not the destination.
        ended, _ = sf.is_immediate_game_end(
            "via-royal", "8/8/8/8/8/2k5/1L6/K7 w - - 0 1", ["b2c3b2"])
        self.assertTrue(ended)

    def test_promotion_deferred_fen_roundtrip(self):
        sf.load_variant_config(
            "[promotion-decline-fen:chess]\n"
            "customPiece1 = a:K\n"
            "promotionRegionWhite = *7 *8\n"
            "promotionRegionBlack = *2 *1\n"
            "promotionPieceTypes = q\n"
            "promotedPieceType = a:q\n"
            "promotionDeclineRule = true\n"
            "mandatoryPawnPromotion = false\n"
            "mandatoryPiecePromotion = false\n"
        )
        fen = "1r5k/8/A7/8/8/8/8/K7 w - - 0 1"
        moves = ["a6a7", "h8g8"]
        live = sorted(sf.legal_moves("promotion-decline-fen", fen, moves))
        # a7 already declined once: quiet re-entry offers no promotion.
        self.assertIn("a7b7", live)
        self.assertNotIn("a7b7+", live)
        mid = sf.get_fen("promotion-decline-fen", fen, moves)
        self.assertIn("D:", mid)
        reloaded = sorted(sf.legal_moves("promotion-decline-fen", mid, []))
        self.assertEqual(reloaded, live)

    def test_lion_trade_fen_roundtrip(self):
        sf.load_variant_config(
            "[lion-trade-fen:chess]\n"
            "maxFile = h\n"
            "customPiece1 = l:KAD\n"
            "king = -\n"
            "commoner = k\n"
            "checking = false\n"
            "castling = false\n"
            "twoStepMoves = l:*\n"
            "lionMoveTypes = l\n"
            "lionCapturingRule = true\n"
            "lionInsignificantPieces = p\n"
        )
        fen = "8/8/8/8/4l3/8/1L6/1r2R3 b - - 0 1"
        moves = ["b1b2"]
        live = sorted(sf.legal_moves("lion-trade-fen", fen, moves))
        # b1xL captured a Lion: e1e4 (non-Lion takes a different Lion) is barred.
        self.assertNotIn("e1e4", live)
        mid = sf.get_fen("lion-trade-fen", fen, moves)
        self.assertIn(" T:", mid)
        reloaded = sorted(sf.legal_moves("lion-trade-fen", mid, []))
        self.assertEqual(reloaded, live)
        self.assertNotIn("e1e4", reloaded)

    def test_two_leg_alias_preserves_royal_route_safety(self):
        sf.load_variant_config(
            "[api-royal-route:chess]\nking = k:0\n"
            "twoStepMoves = k:NW>NE,NE>NW\n"
            "royalPieceNoThroughCheck = true\ncastling = false\n"
        )
        fen = "k7/8/2b5/8/4K3/8/8/8 w - - 0 1"
        self.assertIn("e4f5e6", sf.legal_moves("api-royal-route", fen, []))
        self.assertEqual(sf.validate_position("api-royal-route", fen, ["e4f5e6"]), 1)
        self.assertNotEqual(sf.validate_position("api-royal-route", fen, ["e4d5e6"]), 1)

    def test_chu_review_regressions(self):
        if "chu_shogi" not in sf.variants():
            self.skipTest("Chu requires a very-large-board extension")
        variant = "chu_shogi"
        rows = sf.start_fen(variant).split()[0].split("/")
        self.assertEqual(rows[1], "l'1b1b'k'h'b'1b1l'")
        self.assertEqual(rows[10], "L'1B1B'H'K'B'1B1L'")
        bare = "11k/12/12/12/12/12/5j'6/12/12/12/12/K11 w - - 0 1"
        self.assertEqual(sf.legal_moves(variant, bare, []), [])
        self.assertTrue(sf.is_immediate_game_end(variant, bare, [])[0])
        fen = "11k/P11/12/12/12/7b4/12/12/12/12/12/11K w - - 0 1 D:a11"
        promoted = sf.get_fen(variant, fen, ["a11a12+"])
        self.assertNotIn(" D:", promoted)
        self.assertEqual(sf.validate_fen(promoted, variant), 1)
        for suffix in ["", " T:b2"]:
            self.assertEqual(sf.validate_fen(fen + suffix, variant), 1)
        for suffix in [" D:a11", " T:b2 D:a11", " T:", " T:a1,,b2", " T:m1", " T:a13"]:
            self.assertNotEqual(sf.validate_fen(fen + suffix, variant), 1)
        prince = "11k/12/12/12/12/12/12/12/12/12/12/Y11 w - - 0 1"
        self.assertEqual(sf.validate_fen(prince, variant), 1)
        self.assertNotEqual(sf.validate_fen("7k/8/8/8/8/8/8/8 w - - 0 1", "chess"), 1)

    def test_validation_and_fog_are_binding_values(self):
        fen = sf.start_fen("chess")
        self.assertEqual(sf.validate_fen(fen, "chess"), 1)
        self.assertEqual(sf.validate_position("chess", fen, []), 1)
        self.assertIsInstance(sf.get_fog_fen(fen, "chess"), str)

    def test_automove_requires_one_piece_per_side(self):
        fen = "4k3/8/8/8/8/8/SS6/4K3 w - - 0 1"
        self.assertEqual(sf.validate_fen(fen, "immortal-snail"), sf.FEN_INVALID_AUTOMOVE_COUNT)

    def test_automove_fen_restores_scheduled_turn(self):
        self.assertEqual(
            sf.start_fen("immortal-snail"),
            "rnbqkbnr/pppppppp/8/s7/S7/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        )
        moves = ["e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6"]
        fen = sf.get_fen("immortal-snail", "startpos", moves)
        self.assertEqual(sf.legal_moves("immortal-snail", fen, []), ["a4b5"])

    def test_automove_can_capture_own_king(self):
        fen = "4k3/8/8/8/8/3K4/4S3/8 w - - 0 4"
        self.assertEqual(sf.legal_moves("immortal-snail", fen, []), ["e2d3"])
        self.assertEqual(sf.game_result("immortal-snail", fen, ["e2d3"]), sf.VALUE_MATE)

    def test_evaluate_refreshes_psqt_and_nnue_across_variant_switches(self):
        shogi_fen = sf.start_fen("shogi")
        chess_fen = sf.start_fen("chess")
        nnue_path = ROOT_DIR / "src" / "nn-3475407dc199.nnue"
        try:
            sf.set_option("UCI_Variant", "chess")
            baseline_shogi = sf.evaluate("shogi", shogi_fen, [])
            sf.set_option("UCI_Variant", "shogi")
            after_option_shogi = sf.evaluate("shogi", shogi_fen, [])
            self.assertEqual(baseline_shogi, after_option_shogi)
            sf.set_option("UCI_Variant", "chess")
            after_chess_option_shogi = sf.evaluate("shogi", shogi_fen, [])
            self.assertEqual(baseline_shogi, after_chess_option_shogi)

            if nnue_path.exists():
                sf.set_option("UCI_Variant", "chess")
                sf.set_option("EvalFile", str(nnue_path))
                chess_nnue_eval = sf.evaluate("chess", chess_fen, [])
                self.assertEqual(sf.evaluate("shogi", shogi_fen, []), baseline_shogi)
                self.assertEqual(sf.evaluate("chess", chess_fen, []), chess_nnue_eval)
        finally:
            sf.set_option("EvalFile", "<empty>")
            sf.set_option("UCI_Variant", "chess")

if __name__ == "__main__":
    unittest.main()
