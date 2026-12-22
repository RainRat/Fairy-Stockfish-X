"use strict";

let chai;
let pgnDir;
let srcDir;
let WHITE;
let BLACK;
let ffish;

require('./fetch-shim.js').setupFetchShim();

before(async () => {
  chai = require('chai');
  pgnDir = __dirname + '/../pgn/';
  srcDir = __dirname + '/../../src/';
  WHITE = true;
  BLACK = false;
  const ffishModule = require('./ffish.js');
  const createModule = typeof ffishModule === 'function' ? ffishModule : ffishModule.default;
  if (typeof createModule === 'function') {
    ffish = await createModule({});
    return;
  }
  ffish = await new Promise((resolve) => {
    if (ffishModule && typeof ffishModule.Board === 'function') {
      resolve(ffishModule);
      return;
    }
    if (ffishModule && typeof ffishModule === 'object') {
      const previous = ffishModule.onRuntimeInitialized;
      ffishModule.onRuntimeInitialized = () => {
        if (typeof previous === 'function') previous();
        resolve(ffishModule);
      };
      return;
    }
    resolve(ffishModule);
  });
});

describe('ffish.variantInfo(uciVariant)', function () {
  it('returns resolved variant rules as versioned JSON', () => {
    const info = JSON.parse(ffish.variantInfo('chess'));
    chai.expect(info.schemaVersion).to.equal(2);
    chai.expect(info.name).to.equal('chess');
    chai.expect(info.board.width).to.equal(8);
    chai.expect(info.board.height).to.equal(8);
    chai.expect(info.board.startFen).to.equal('rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1');
    chai.expect(info.pieces.map(piece => piece.fen.white)).to.deep.equal(['P', 'N', 'B', 'R', 'Q', 'K']);
    chai.expect(info.gameEnd.kingType).to.equal('king');
    chai.expect(info.gameEnd.nFoldValueByColor).to.deep.equal({white: 'draw', black: 'draw'});
    chai.expect(info.gameEnd.stalemateValueByColor).to.deep.equal({white: 'draw', black: 'draw'});
    chai.expect(info.gameEnd.checkmateValueByColor).to.deep.equal({white: 'loss', black: 'loss'});
    chai.expect(info.extinction.valueByColor).to.deep.equal({white: 'none', black: 'none'});
    chai.expect(info.royalPieceTypes).to.deep.equal(['king']);
    chai.expect(info.castling.wins.white.kingSide).to.equal(false);
    chai.expect(info.protocol.pieceToCharTable).to.be.a('string');
    chai.expect(info.promotion).to.not.have.property('pieceTypesByFile');
    chai.expect(info.promotion).to.not.have.property('pieceTypesByRank');
    chai.expect(info.promotion.promotedPieceTypes).to.deep.equal({});
    chai.expect(info.promotion.captureDemotedPieceTypes).to.deep.equal({});

    ffish.loadVariantConfig('[js-connectn:chess]\nmaterialCounting = connectn\n');
    chai.expect(JSON.parse(ffish.variantInfo('js-connectn')).gameEnd.materialCounting).to.equal('connectn');

    const janggiInfo = JSON.parse(ffish.variantInfo('janggi'));
    chai.expect(janggiInfo.board.diagonalLines).to.include('e2');
    chai.expect(janggiInfo.movement.soldierPromotionRank).to.equal(1);

    ffish.loadVariantConfig('[variantinfocustomroyal:chess]\nking = k:KN\n');
    const customInfo = JSON.parse(ffish.variantInfo('variantinfocustomroyal'));
    const king = customInfo.pieces.find(piece => piece.type === 'king');
    chai.expect(king.customBetza).to.equal('KN');

    ffish.loadVariantConfig('[js-symbol-piece-region:chess]\ncustomPiece1 = z!:K\npromotionRegion = Z(a7);\n');
    const symbolRegion = JSON.parse(ffish.variantInfo('js-symbol-piece-region'));
    chai.expect(symbolRegion.promotion.regionsByPiece.white.byPiece.custom1)
      .to.deep.equal(['a7']);

    ffish.loadVariantConfig(
      '[js-result-colors:chess]\n' +
      'extinctionValue = loss\n' +
      'extinctionValueWhite = win\n' +
      'extinctionPieceTypes = q\n' +
      'nFoldValue = loss\n' +
      'nFoldValueWhite = draw\n' +
      'stalemateValueWhite = loss\n' +
      'checkmateValueWhite = win\n'
    );
    const resultColors = JSON.parse(ffish.variantInfo('js-result-colors'));
    chai.expect(resultColors.extinction.valueByColor).to.deep.equal({white: 'win', black: 'loss'});
    chai.expect(resultColors.gameEnd.nFoldValueByColor).to.deep.equal({white: 'draw', black: 'loss'});
    chai.expect(resultColors.gameEnd.stalemateValueByColor).to.deep.equal({white: 'loss', black: 'draw'});
    chai.expect(resultColors.gameEnd.checkmateValueByColor).to.deep.equal({white: 'win', black: 'loss'});

    chai.expect(ffish.variantInfo('does-not-exist')).to.equal('');
  });
});

describe('ffish.loadVariantConfig(config)', function () {
  it("it loads a custom variant configuration from a string", () => {
    const fs = require('fs');
    const configFilePath = srcDir + 'variants.ini';
    const data = fs.readFileSync(configFilePath, 'utf8');
    ffish.loadVariantConfig(data)
    const board = new ffish.Board("tictactoe");
    chai.expect(board.fen()).to.equal("3/3/3 w - - 0 1");
    board.delete();
  });
  it("it reports how many variants were added; redefinitions are skipped", () => {
    const added = ffish.loadVariantConfig("[js-load-count:chess]\nstartFen = 8/8/8/8/8/8/8/4K2k w - - 0 1\n");
    chai.expect(added).to.equal(1);
    const reloaded = ffish.loadVariantConfig("[js-load-count:chess]\nstartFen = 8/8/8/8/8/8/8/4K2k w - - 0 1\n");
    chai.expect(reloaded).to.equal(0);
    const board = new ffish.Board("js-load-count");
    chai.expect(board.fen()).to.equal("8/8/8/8/8/8/8/4K2k w - - 0 1");
    board.delete();
  });
});

describe('Board()', function () {
  it("it creates a chess board from the default position", () => {
    const board = new ffish.Board();
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    chai.expect(board.is960()).to.equal(false);
    board.delete();
  });
});

describe('Board(uciVariant) ', function () {
  it("it creates a board object from a given UCI-variant", () => {
    const board = new ffish.Board("chess");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    chai.expect(board.is960()).to.equal(false);
    board.delete();
  });
});

describe('Board(uciVariant) with large board', function () {
  it("it creates a large-board object from a given UCI-variant", () => {
    const board = new ffish.Board("xiangqi");
    chai.expect(board.fen()).to.equal("rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w - - 0 1");
    chai.expect(board.is960()).to.equal(false);
    board.delete();
  });
});

describe('Board(uciVariant, fen) ', function () {
  it("it creates a board object for a given UCI-variant with a given FEN", () => {
    const board = new ffish.Board("crazyhouse", "rnbqkb1r/pp3ppp/5p2/2pp4/8/5N2/PPPP1PPP/RNBQKB1R/Np w KQkq - 0 5");
    chai.expect(board.fen()).to.equal("rnbqkb1r/pp3ppp/5p2/2pp4/8/5N2/PPPP1PPP/RNBQKB1R[Np] w KQkq - 0 5");
    chai.expect(board.is960()).to.equal(false);
    board.delete();
  });
});

describe('Board(uciVariant, fen, is960)', function () {
  it("it creates a board object for a given UCI-variant with a given FEN and is960 identifier", () => {
    const board = new ffish.Board("chess", "rnknb1rq/pp2ppbp/3p2p1/2p5/4PP2/2N1N1P1/PPPP3P/R1K1BBRQ b KQkq - 1 5", true);
    chai.expect(board.fen()).to.equal("rnknb1rq/pp2ppbp/3p2p1/2p5/4PP2/2N1N1P1/PPPP3P/R1K1BBRQ b GAga - 1 5");
    chai.expect(board.is960()).to.equal(true);
    board.delete();
  });
});

describe('board.legalMoves()', function () {
  it("it returns all legal moves in uci notation as a concatenated string", () => {
    const crazyhouseBoard = new ffish.Board("crazyhouse", "r1b3nr/pppp1kpp/2n5/2b1p3/4P3/2N5/PPPP1PPP/R1B1K1NR/QPbq w KQ - 0 7");
    const expectedMovesCrazyhouse = 'a2a3 b2b3 d2d3 f2f3 g2g3 h2h3 a2a4 b2b4 d2d4 f2f4 g2g4 h2h4 c3b1 c3d1 c3e2 c3a4 c3b5 c3d5' +
        ' g1e2 g1f3 g1h3 a1b1 P@e2 P@a3 P@b3 P@d3 P@e3 P@f3 P@g3 P@h3 P@a4 P@b4 P@c4 P@d4 P@f4 P@g4 P@h4 P@a5 P@b5' +
        ' P@d5 P@f5 P@g5 P@h5 P@a6 P@b6 P@d6 P@e6 P@f6 P@g6 P@h6 P@e7 Q@b1 Q@d1 Q@f1 Q@e2 Q@a3 Q@b3 Q@d3 Q@e3 Q@f3 ' +
        'Q@g3 Q@h3 Q@a4 Q@b4 Q@c4 Q@d4 Q@f4 Q@g4 Q@h4 Q@a5 Q@b5 Q@d5 Q@f5 Q@g5 Q@h5 Q@a6 Q@b6 Q@d6 Q@e6 Q@f6 Q@g6' +
        ' Q@h6 Q@e7 Q@b8 Q@d8 Q@e8 Q@f8 e1d1 e1f1 e1e2';
    chai.expect(crazyhouseBoard.legalMoves().split(' ').sort().join()).to.equal(expectedMovesCrazyhouse.split(' ').sort().join());
    crazyhouseBoard.delete();
    // test atomic(960) castling rights
    const atomicBoard = new ffish.Board("atomic", "b1rkr1q1/pp3p2/n1p4p/6p1/1P2P1PP/8/PbR2P1Q/BN1KRN1B b Eec - 0 10", true);
    const expectedMovesAtomic = 'c6c5 h6h5 b7b6 f7f6 b7b5 f7f5 g5h4 a6b4 a6c5 a6c7 a6b8 b2a1 b2c1 b2a3 b2c3 b2d4 b2e5 b2f6 b2g7' +
                                ' b2h8 c8c7 c8b8 e8e4 e8e5 e8e6 e8e7 e8f8 g8g6 g8g7 g8h7 g8f8 g8h8 d8c8 d8d7 d8e7';
    chai.expect(atomicBoard.legalMoves().split(' ').sort().join()).to.equal(expectedMovesAtomic.split(' ').sort().join());
    atomicBoard.delete();
  });
});

describe('board.legalMovesSan()', function () {
  it("it returns all legal moves in SAN notation as a concatenated string", () => {
    const board = new ffish.Board("crazyhouse", "r1b3nr/pppp1kpp/2n5/2b1p3/4P3/2N5/PPPP1PPP/R1B1K1NR/QPbq w KQ - 0 7");
    const expectedMoves = 'a3 b3 d3 f3 g3 h3 a4 b4 d4 f4 g4 h4 Nb1 Nd1 Nce2 Na4 Nb5 Nd5 Nge2 Nf3 Nh3 Rb1 P@e2 P@a3' +
        ' P@b3 P@d3 P@e3 P@f3 P@g3 P@h3 P@a4 P@b4 P@c4 P@d4 P@f4 P@g4 P@h4 P@a5 P@b5 P@d5 P@f5 P@g5 P@h5 P@a6 P@b6' +
        ' P@d6 P@e6+ P@f6 P@g6+ P@h6 P@e7 Q@b1 Q@d1 Q@f1 Q@e2 Q@a3 Q@b3+ Q@d3 Q@e3 Q@f3+ Q@g3 Q@h3 Q@a4 Q@b4 Q@c4+' +
        ' Q@d4 Q@f4+ Q@g4 Q@h4 Q@a5 Q@b5 Q@d5+ Q@f5+ Q@g5 Q@h5+ Q@a6 Q@b6 Q@d6 Q@e6+ Q@f6+ Q@g6+ Q@h6 Q@e7+ Q@b8' +
        ' Q@d8 Q@e8+ Q@f8+ Kd1 Kf1 Ke2';
    chai.expect(board.legalMovesSan().split(' ').sort().join()).to.equal(expectedMoves.split(' ').sort().join());
    board.delete();
  });
});

describe('board.numberLegalMoves()', function () {
  it("it returns all legal moves in uci notation as a concatenated string", () => {
    const board = new ffish.Board("crazyhouse", "r1b3nr/pppp1kpp/2n5/2b1p3/4P3/2N5/PPPP1PPP/R1B1K1NR/QPbq w KQ - 0 7");
    chai.expect(board.numberLegalMoves()).to.equal(90);
    board.delete();
    const yariboard = new ffish.Board("yarishogi");
    chai.expect(yariboard.numberLegalMoves()).to.equal(20);
    yariboard.delete();
  });
});

describe('board.push(uciMove)', function () {
  it("it pushes a move in uci notation to the board", () => {
    let board = new ffish.Board();
    board.push("e2e4");
    board.push("e7e5");
    board.push("g1f3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    chai.expect(board.push("q2q7")).to.equal(false);
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });
  it("pushMoves stops at the first invalid move keeping the prefix", () => {
    let board = new ffish.Board();
    board.pushMoves("e2e4 bogus g1f3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1");
    board.delete();
  });
});

describe('board.pushSan(sanMove)', function () {
  it("it pushes a move in san notation to the board", () => {
    let board = new ffish.Board();
    board.pushSan("e4");
    board.pushSan("e5");
    board.pushSan("Nf3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    chai.expect(board.pushSan("Nf3")).to.equal(false);
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });
});

describe('board.pushSan(sanMove, notation)', function () {
  it("it pushes a move in san notation to the board", () => {
    let board = new ffish.Board();
    board.pushSan("e4", ffish.Notation.SAN);
    board.pushSan("e5", ffish.Notation.SAN);
    board.pushSan("Nf3", ffish.Notation.SAN);
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });
});

describe('board.pop()', function () {
  it("it undos the last move", () => {
    let board = new ffish.Board();
    board.push("e2e4");
    board.push("e7e5");
    board.pop();
    board.push("e7e5");
    board.push("g1f3");
    board.push("b8c6");
    board.push("f1b5");
    board.pop();
    board.pop();
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });
});

describe('board.pop() with promotion + zero-range blast', function () {
  it("it restores state after a promotion capture where the capturer self-destructs", () => {
    const custom = `
[promokami:chess]
blastOnCapture = true
blastOrthogonals = false
blastDiagonals = false
`;
    ffish.loadVariantConfig(custom);

    const startFen = "4kr2/4P3/8/8/8/8/8/4K3 w - - 0 1";
    const board = new ffish.Board("promokami", startFen);
    chai.expect(board.push("e7f8q")).to.equal(true);
    board.pop();
    chai.expect(board.fen()).to.equal(startFen);
    board.delete();
  });
});

describe('board.reset()', function () {
  it("it resets the board to its starting position", () => {
    let board = new ffish.Board();
    board.pushSan("e4");
    board.pushSan("e5");
    board.pushSan("Nf3");
    board.reset();
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    board.delete();
  });
});

describe('board.is960()', function () {
  it("it returns true if the board was created with is960 identifier", () => {
    let board = new ffish.Board();
    try {
      chai.expect(board.is960()).to.equal(false);
      const board2 = new ffish.Board("chess", "rnknb1rq/pp2ppbp/3p2p1/2p5/4PP2/2N1N1P1/PPPP3P/R1K1BBRQ b KQkq - 1 5", true);
      try {
        chai.expect(board2.is960()).to.equal(true);
      } finally {
        board2.delete();
      }
    } finally {
      board.delete();
    }
  });
});

describe('board.fen()', function () {
  it("it returns the current position in fen format", () => {
    let board = new ffish.Board();
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    board.delete();
  });
});

describe('board.fen(showPromoted)', function () {
  it("it returns the current position in fen format. showPromoted makes promoted pieces always followed by the symbol ~ regardless of variant.", () => {
    let board = new ffish.Board("makruk", "8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 18 50");
    try {
      chai.expect(board.fen(true)).to.equal("8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 18 50");
      chai.expect(board.fen(false)).to.equal("8/6ks/3M2r1/2K1M3/8/3R4/8/8 w - 128 18 50");
    } finally {
      board.delete();
    }
  });
});

describe('board.fen(showPromoted, countStarted)', function () {
  it("it returns the current position in fen format. showPromoted makes promoted pieces always followed by the symbol ~ regardless of variant. countStarted overwrites the start of makruk's board honor counting.", () => {
    let board = new ffish.Board("makruk", "8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 18 50");
    try {
      chai.expect(board.fen(true, 0)).to.equal("8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 18 50");
      chai.expect(board.fen(true, -1)).to.equal("8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 0 50");
      chai.expect(board.fen(true, 89)).to.equal("8/6ks/3M~2r1/2K1M3/8/3R4/8/8 w - 128 10 50");
    } finally {
      board.delete();
    }
  });
});

describe('board.setFen(fen)', function () {
  it("it sets a custom position via fen", () => {
    let board = new ffish.Board();
    board.setFen("r1bqkbnr/ppp2ppp/2np4/1B6/3NP3/8/PPP2PPP/RNBQK2R b KQkq - 0 5");
    chai.expect(board.fen()).to.equal("r1bqkbnr/ppp2ppp/2np4/1B6/3NP3/8/PPP2PPP/RNBQK2R b KQkq - 0 5");
    board.delete();
  });

  it("rejects invalid FEN without changing the board", () => {
    let board = new ffish.Board();
    const originalFen = board.fen();
    chai.expect(() => board.setFen("not-a-fen")).to.throw();
    chai.expect(board.fen()).to.equal(originalFen);
    board.delete();
  });

  it("keeps the instance usable after errors from locked APIs", () => {
    for (let i = 0; i < 2; ++i) {
      chai.expect(() => new ffish.Board("missing-variant")).to.throw();
      chai.expect(() => new ffish.Board("chess", "not-a-fen")).to.throw();
      chai.expect(() => ffish.setOption("missing-option", "value")).to.throw();
      chai.expect(() => ffish.startingFen("missing-variant")).to.throw();
      chai.expect(() => ffish.capturesToHand("missing-variant")).to.throw();
      chai.expect(() => ffish.validateFen("bad-fen", "missing-variant")).to.throw();
      chai.expect(ffish.variants()).to.include("chess");
    }
    const board = new ffish.Board();
    chai.expect(board.legalMoves()).to.include("e2e4");
    board.delete();
  });

  it("restores an automatic turn from the FEN move number", () => {
    const board = new ffish.Board("immortal-snail");
    board.pushMoves("e2e4 e7e5 g1f3 b8c6 f1c4 g8f6");
    const loaded = new ffish.Board("immortal-snail", board.fen());
    chai.expect(board.legalMoves()).to.equal("a4b5");
    chai.expect(loaded.legalMoves()).to.equal("a4b5");
    loaded.delete();
    board.delete();
  });

  it("ends the game when a forced snail captures its own king", () => {
    const board = new ffish.Board("immortal-snail", "4k3/8/8/8/8/3K4/4S3/8 w - - 0 4");
    chai.expect(board.legalMoves()).to.equal("e2d3");
    chai.expect(board.push("e2d3")).to.equal(true);
    chai.expect(board.result()).to.equal("0-1");
    board.delete();
  });
});

describe('board.sanMove(uciMove)', function () {
  it("it converts an uci move into san", () => {
    const board = new ffish.Board();
    const san = board.sanMove("g1f3");
    chai.expect(san).to.equal("Nf3");
    board.delete();
  });
});

describe('board.sanMove(ffish.Notation)', function () {
  it("it converts an uci move into san using a given notation", () => {
    const board = new ffish.Board();
    chai.expect(board.sanMove("g1f3", ffish.Notation.DEFAULT)).to.equal("Nf3");
    chai.expect(board.sanMove("g1f3", ffish.Notation.SAN)).to.equal("Nf3");
    chai.expect(board.sanMove("g1f3", ffish.Notation.LAN)).to.equal("Ng1-f3");
    chai.expect(board.sanMove("g1f3", ffish.Notation.SHOGI_HOSKING)).to.equal("N36");
    chai.expect(board.sanMove("g1f3", ffish.Notation.SHOGI_HODGES)).to.equal("N-3f");
    chai.expect(board.sanMove("g1f3", ffish.Notation.SHOGI_HODGES_NUMBER)).to.equal("N-36");
    chai.expect(["N87-66", "N07-66"]).to.include(board.sanMove("g1f3", ffish.Notation.JANGGI));
    chai.expect(board.sanMove("g1f3", ffish.Notation.XIANGQI_WXF)).to.equal("N2+3");
    board.delete();
  });

  it("falls back to algebraic coordinates for Thai notation on large boards", function () {
    if (!ffish.info().includes(" VLB ") && !ffish.info().includes(" HB "))
      this.skip();
    const fen = "15k/14R1/" + "16/".repeat(13) + "K15 w - - 0 1";
    ffish.loadVariantConfig(
      "[api-thai-large:chess]\nmaxFile = p\nmaxRank = 16\n" +
      "castling = false\nallowChecks = true\nstartFen = " + fen + "\n"
    );
    const board = new ffish.Board("api-thai-large", fen);
    chai.expect(board.sanMove("o15o16", ffish.Notation.THAI_SAN)).to.match(/o16/);
    chai.expect(board.sanMove("o15o16", ffish.Notation.THAI_LAN)).to.match(/o16/);
    board.delete();
  });
});

describe('board.variationSan(uciMoves)', function () {
  it("it converts a list of uci moves into san notation. The board will not changed by this method.", () => {
    let board = new ffish.Board();
    board.push("e2e4")
    const sanMoves = board.variationSan("e7e5 g1f3 b8c6 f1c4");
    chai.expect(sanMoves).to.equal("1...e5 2. Nf3 Nc6 3. Bc4");
    const sanMovesInvalid = board.variationSan("e7e5 g1f3 b8c6 f1c7");
    chai.expect(sanMovesInvalid).to.equal("");
    board.delete();
  });
});

describe('board.variationSan(uciMoves, notation)', function () {
  it("it converts a list of uci moves into san notation given a notation format", () => {
    let board = new ffish.Board();
    board.push("e2e4")
    const sanMoves = board.variationSan("e7e5 g1f3 b8c6 f1c4", ffish.Notation.LAN);
    chai.expect(sanMoves).to.equal("1...e7-e5 2. Ng1-f3 Nb8-c6 3. Bf1-c4");
    board.delete();
  });
});

describe('board.variationSan(uciMoves, notation, moveNumbers)', function () {
  it("it converts a list of uci moves into san notation given a notation format and optionally disabling move numbers", () => {
    let board = new ffish.Board();
    board.push("e2e4")
    const sanMoves = board.variationSan("e7e5 g1f3 b8c6 f1c4", ffish.Notation.SAN, false);
    chai.expect(sanMoves).to.equal("e5 Nf3 Nc6 Bc4");
    board.delete();
  });
});

describe('board.turn()', function () {
  it("it returns the side to move", () => {
    let board = new ffish.Board();
    chai.expect(board.turn()).to.equal(true);
    board.push("e2e4");
    chai.expect(board.turn()).to.equal(false);
    board.delete();
  });
});

describe('board.fullmoveNumber()', function () {
  it("it returns the move number starting with 1 and is increment after each move of the 2nd player", () => {
    let board = new ffish.Board();
    chai.expect(board.fullmoveNumber()).to.equal(1);
    board.push("e2e4");
    chai.expect(board.fullmoveNumber()).to.equal(1);
    board.push("e7e5");
    board.push("g1f3");
    board.push("g8f6");
    board.push("f3e5");
    chai.expect(board.fullmoveNumber()).to.equal(3);
    board.delete();
  });
});

describe('board.halfmoveClock()', function () {
  it("it returns the halfmoveClock / 50-move-rule-counter", () => {
    let board = new ffish.Board();
    chai.expect(board.halfmoveClock()).to.equal(0);
    board.push("e2e4");
    board.push("e7e5");
    chai.expect(board.halfmoveClock()).to.equal(0);
    board.push("g1f3");
    board.push("g8f6");
    chai.expect(board.halfmoveClock()).to.equal(2);
    board.push("f3e5");
    chai.expect(board.halfmoveClock()).to.equal(0);
    board.delete();
  });
});

describe('board.gamePly()', function () {
  it("it returns the current game ply", () => {
    let board = new ffish.Board();
    chai.expect(board.gamePly()).to.equal(0);
    board.push("e2e4");
    chai.expect(board.gamePly()).to.equal(1);
    board.push("e7e5");
    board.push("g1f3");
    board.push("g8f6");
    board.push("f3e5");
    chai.expect(board.gamePly()).to.equal(5);
    board.delete();
  });
});

describe('board.hasInsufficientMaterial(side)', function () {
  it("it returns if the given side has insufficient mating material", () => {
    let board = new ffish.Board();
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(false);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(false);
    board.setFen("8/5k2/8/8/8/2K5/6R1/8 w - - 0 1");
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(false);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(true);
    board.setFen("8/5k2/8/8/8/2K5/6q1/8 w - - 0 1");
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(true);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(false);
    board.setFen("8/5k2/8/8/8/2K5/6B1/8 w - - 0 1");
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(true);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(true);
    board.delete();
  });

  it("it considers draw odds in material counting", () => {
    let board = new ffish.Board("armageddon", "k7/8/8/8/8/8/8/K7 w - - 0 1");
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(true);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(false);
    chai.expect(board.isInsufficientMaterial()).to.equal(false);
    chai.expect(board.result()).to.equal("*");
    board.setFen("k7/8/8/8/8/8/8/KN6 w - - 0 1");
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(true);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(false);
    board.delete();
  });
});

describe('board.isInsufficientMaterial()', function () {
  it("it returns if the game is drawn due to insufficient material", () => {
    let board = new ffish.Board();
    chai.expect(board.isInsufficientMaterial()).to.equal(false);
    board.setFen("8/5k2/8/8/8/2K5/6R1/8 w - - 0 1");
    chai.expect(board.isInsufficientMaterial()).to.equal(false);
    board.setFen("8/5k2/8/8/8/2K5/6q1/8 w - - 0 1");
    chai.expect(board.isInsufficientMaterial()).to.equal(false);
    board.setFen("8/5k2/8/8/8/2K5/6B1/8 w - - 0 1");
    chai.expect(board.isInsufficientMaterial()).to.equal(true);
    board.delete();
  });
});

describe('board.isGameOver()', function () {
  it("it checks if the game is over", () => {
    // No legal moves
    let board = new ffish.Board();
    chai.expect(board.isGameOver()).to.equal(false);
    board.setFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4");
    board.pushSan("Qxf7#");
    chai.expect(board.isGameOver()).to.equal(true);

    // Insufficient material
    board.setFen("3Rk3/8/8/8/8/8/2N5/3K4 b - - 0 1");
    chai.expect(board.isGameOver()).to.equal(false);
    board.pushSan("Kxd8");
    chai.expect(board.isGameOver()).to.equal(true);

    // Optional draw claimed
    board.reset();
    board.pushSanMoves("Nf3 Nc6 Ng1 Nb8 Nf3 Nc6 Ng1");
    chai.expect(board.isGameOver(false)).to.equal(false);
    chai.expect(board.isGameOver(true)).to.equal(false);
    board.pushSan("Nb8");
    chai.expect(board.isGameOver(false)).to.equal(false);
    chai.expect(board.isGameOver(true)).to.equal(true);

    // Immediate variant endings count even when moves remain
    board.delete();
    board = new ffish.Board("atomic");
    board.pushMoves("e2e4 e7e5 d1h5 a7a6");
    chai.expect(board.isGameOver()).to.equal(false);
    board.push("h5f7");
    chai.expect(board.result()).to.equal("1-0");
    chai.expect(board.isGameOver()).to.equal(true);
    board.delete();
  });
});

describe('board.result()', function () {
  it('gives stalemate precedence over an optional move-count draw', () => {
    ffish.loadVariantConfig('[js-stalemate-claim-precedence:chess]\nstalemateValue = loss\n');
    const board = new ffish.Board('js-stalemate-claim-precedence', '7k/5Q2/6K1/8/8/8/8/8 b - - 100 51');
    chai.expect(board.numberLegalMoves()).to.equal(0);
    chai.expect(board.result(true)).to.equal('1-0');
    board.delete();
  });

  it("it returns a string representing the winner of the game", () => {
    // Scholar's mate (win for white)
    let board = new ffish.Board();
    chai.expect(board.result()).to.equal("*");
    board.pushSanMoves("e4 e5 Bc4 Nc6 Qh5 Nf6");
    chai.expect(board.result()).to.equal("*");
    board.pushSan("Qxf7#");
    chai.expect(board.result()).to.equal("1-0");

    // Fool's mate (win for black)
    board.reset();
    board.pushSanMoves("f3 e5 g4");
    chai.expect(board.result()).to.equal("*");
    board.pushSan("Qh4#");
    chai.expect(board.result()).to.equal("0-1");

    // Stalemate
    board.setFen("2Q2bnr/4p1pq/5pkr/7p/7P/4P3/PPPP1PP1/RNB1KBNR w KQ - 1 10");
    chai.expect(board.result()).to.equal("*");
    board.pushSan("Qe6");
    chai.expect(board.result()).to.equal("1/2-1/2");

    // Draw claimed by n-fold repetition
    board.reset();
    board.pushSanMoves("Nf3 Nc6 Ng1 Nb8 Nf3 Nc6 Ng1");
    chai.expect(board.result(false)).to.equal("*");
    chai.expect(board.result(true)).to.equal("*");
    board.pushSan("Nb8");
    chai.expect(board.result(false)).to.equal("*");
    chai.expect(board.result(true)).to.equal("1/2-1/2");

    // Draw claimed by n-move rule
    board.setFen("rnbqkbn1/ppppppp1/6r1/7p/2R4P/8/PPPPPPP1/RNBQKBN1 b Qq - 99 51");
    chai.expect(board.result(false)).to.equal("*");
    chai.expect(board.result(true)).to.equal("*");
    board.pushSan("Rh6");
    chai.expect(board.result(false)).to.equal("*");
    chai.expect(board.result(true)).to.equal("1/2-1/2");

    // Insufficient material
    board.setFen("3Rk3/8/8/8/8/8/2N5/3K4 b - - 0 1");
    chai.expect(board.result()).to.equal("*");
    board.pushSan("Kxd8");
    chai.expect(board.result()).to.equal("1/2-1/2");

    // No-royal variants must not inherit chess's insufficient-material draw.
    ffish.loadVariantConfig(
      '[js-no-royal-result:chess]\n'
      + 'king = -\ncastling = false\npass = true\nnMoveRule = 0\n'
      + 'startFen = 8/8/8/8/8/8/8/8 w - - 0 1\n'
    );
    board.delete();
    board = new ffish.Board('js-no-royal-result');
    chai.expect(board.legalMoves()).to.equal('0000');
    chai.expect(board.hasInsufficientMaterial(true)).to.equal(true);
    chai.expect(board.hasInsufficientMaterial(false)).to.equal(true);
    chai.expect(board.isInsufficientMaterial()).to.equal(false);
    chai.expect(board.isGameOver(false)).to.equal(false);
    chai.expect(board.result(false)).to.equal('*');
    chai.expect(board.result(true)).to.equal('*');

    // Stalemate with material counting - black draw odds (armageddon)
    board.delete();
    board = new ffish.Board("armageddon");
    board.setFen("2Q2bnr/4p1pq/5pkr/7p/7P/4P3/PPPP1PP1/RNB1KBNR w KQ - 1 10");
    chai.expect(board.result()).to.equal("*");
    board.pushSan("Qe6");
    chai.expect(board.result()).to.equal("0-1");

    // Atomic chess exploded king (variant ending)
    board.delete();
    board = new ffish.Board("atomic");
    board.pushMoves("e2e4 e7e5 d1h5 a7a6");
    chai.expect(board.result()).to.equal("*");
    board.push("h5f7");
    chai.expect(board.result()).to.equal("1-0");

    // Exploded king AND insufficient material - exploded king takes priority
    board.setFen("3qk3/8/8/8/8/8/8/3QK3 w - - 0 1");
    chai.expect(board.result()).to.equal("*");
    board.push("d1d8");
    chai.expect(board.result()).to.equal("1-0");

    // Enclosing-drop placement games must not be drawn just because no mating material exists.
    const fs = require('fs');
    ffish.loadVariantConfig(fs.readFileSync(srcDir + 'variants.ini', 'utf8'));
    board.delete();
    board = new ffish.Board("snort");
    chai.expect(board.numberLegalMoves()).to.be.greaterThan(0);
    chai.expect(board.result()).to.equal("*");
    board.delete();
  })
})

describe('board.checkedPieces()', function () {
  it("it returns the squares of all checked royal pieces in a concatenated string", () => {
    let board = new ffish.Board();
    chai.expect(board.checkedPieces()).to.equal("");
    board.setFen("rnbqkb1r/pppp1Bpp/5n2/4p3/4P3/8/PPPP1PPP/RNBQK1NR b KQkq - 0 3");
    chai.expect(board.checkedPieces()).to.equal("e8");
    board.setFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4");
    board.pushSan("Qxf7#");
    chai.expect(board.checkedPieces()).to.equal("e8");
    board.delete();

    board = new ffish.Board("atomic");
    chai.expect(board.checkedPieces()).to.equal("");
    board.setFen("rnbqkbnr/ppp1pppp/8/1B1p4/4P3/8/PPPP1PPP/RNBQK1NR b KQkq - 3 2");
    chai.expect(board.checkedPieces()).to.equal("e8");
    board.setFen("rnbqkbnr/ppp2ppp/8/8/8/8/PPP2PPP/RNBQKBNR w KQkq - 0 4");
    board.pushSan("Qd7#");
    chai.expect(board.checkedPieces()).to.equal("e8");
    board.setFen("8/8/kK6/8/8/8/Q7/8 b - - 0 1")
    chai.expect(board.checkedPieces()).to.equal("");
    board.delete();

    board = new ffish.Board("spartan");
    chai.expect(board.checkedPieces()).to.equal("");
    board.setFen("lgkcckw1/hhhhhhhh/1N3lN1/8/8/8/PPPPPPPP/R1BQKB1R b KQ - 11 6");
    chai.expect(board.checkedPieces().split(' ').sort().join()).to.equal("c8,f8");
    chai.expect(board.isCheck()).to.equal(true);
    board.setFen("lgkcckwl/hhhhhhhh/6N1/8/8/8/PPPPPPPP/RNBQKB1R b KQ - 5 3")
    chai.expect(board.checkedPieces()).to.equal("");
    board.delete();

    board = new ffish.Board("shako");
    board.setFen("10/5r4/2p3pBk1/1p6Pr/p3p5/9e/1PP2P4/P2P2PP2/ER3K2R1/8C1 w K - 7 38")
    board.pushMoves("f2h2");
    chai.expect(board.checkedPieces()).to.equal("i8");
    board.delete();

    board = new ffish.Board("janggi");
    board.setFen("4ka3/4a4/9/4R4/2B6/9/9/5K3/4p4/3r5 b - - 0 113")
    board.pushMoves("e2f2");
    chai.expect(board.checkedPieces()).to.equal("f3");
    board.delete();
  })
})

describe('board.evasionCheckedPieces() / board.isRealCheck()', function () {
  it("they expose strict king-evasion check state", () => {
    let fs = require('fs');
    ffish.loadVariantConfig(fs.readFileSync(srcDir + 'variants.ini', 'utf8'));

    let board = new ffish.Board("anti-king-2");
    board.setFen("7a/8/8/3Ak3/8/8/8/K6R w - - 0 1");
    chai.expect(board.checkedPieces()).to.equal("d5");
    chai.expect(board.isCheck()).to.equal(true);
    chai.expect(board.evasionCheckedPieces()).to.equal("");
    chai.expect(board.isRealCheck()).to.equal(false);
    board.delete();
  })
})

describe('board.isCheck()', function () {
  it("it checks if a player is in check", () => {
    let board = new ffish.Board();
    chai.expect(board.isCheck()).to.equal(false);
    board.setFen("rnbqkb1r/pppp1Bpp/5n2/4p3/4P3/8/PPPP1PPP/RNBQK1NR b KQkq - 0 3");
    chai.expect(board.isCheck()).to.equal(true);
    board.setFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4");
    board.pushSan("Qxf7#");
    chai.expect(board.isCheck()).to.equal(true);
    board.delete();

    board = new ffish.Board("atomic");
    chai.expect(board.isCheck()).to.equal(false);
    board.setFen("rnbqkbnr/ppp1pppp/8/1B1p4/4P3/8/PPPP1PPP/RNBQK1NR b KQkq - 3 2");
    chai.expect(board.isCheck()).to.equal(true);
    board.setFen("rnbqkbnr/ppp2ppp/8/8/8/8/PPP2PPP/RNBQKBNR w KQkq - 0 4");
    board.pushSan("Qd7#");
    chai.expect(board.isCheck()).to.equal(true);
    board.setFen("8/8/kK6/8/8/8/Q7/8 b - - 0 1")
    chai.expect(board.isCheck()).to.equal(false);
    board.delete();

    board = new ffish.Board("spartan");
    board.setFen("lgkcckw1/hhhhhhhh/1N3lN1/8/8/8/PPPPPPPP/R1BQKB1R b KQ - 11 6");
    chai.expect(board.isCheck()).to.equal(true);
    board.setFen("lgkcckwl/hhhhhhhh/6N1/8/8/8/PPPPPPPP/RNBQKB1R b KQ - 5 3")
    chai.expect(board.isCheck()).to.equal(false);
    board.setFen("lgkcckwl/hhhhhhhh/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1")
    chai.expect(board.isCheck()).to.equal(false);
    board.delete();

    board = new ffish.Board("shako");
    board.setFen("10/5r4/2p3pBk1/1p6Pr/p3p5/9e/1PP2P4/P2P2PP2/ER3K2R1/8C1 w K - 7 38")
    board.pushMoves("f2h2");
    chai.expect(board.isCheck()).to.equal(true);
    board.delete();

    board = new ffish.Board("janggi");
    board.setFen("4ka3/4a4/9/4R4/2B6/9/9/5K3/4p4/3r5 b - - 0 113")
    board.pushMoves("e2f2");
    chai.expect(board.isCheck()).to.equal(true);
    board.delete();
  })
})

describe('board.isBikjang()', function () {
  it("it checks if a player is in bikjang (only relevant for janggi)", () => {
    let board = new ffish.Board("janggi");
    chai.expect(board.isBikjang()).to.equal(false);
    board.setFen("rnba1abnr/4k4/1c5c1/p1p3p1p/9/9/P1P3P1P/1C5C1/4K4/RNBA1ABNR w - - 0 1");
    chai.expect(board.isBikjang()).to.equal(true);
    board.delete();
  });
});

describe('board.isCapture(move)', function() {
  it("it checks if a move is a capture", () => {
    let board = new ffish.Board();
    chai.expect(board.isCapture("e2e4")).to.equal(false);
    board.pushMoves("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5");
    chai.expect(board.isCapture("e1g1")).to.equal(false);
    board.reset();
    board.pushMoves("e2e4 g8f6 e4e5 d7d5");
    chai.expect(board.isCapture("e5f6")).to.equal(true);
    chai.expect(board.isCapture("e5d6")).to.equal(true);
    board.delete();

    board = new ffish.Board("chess", "bqrbkrnn/pppppppp/8/8/8/8/PPPPPPPP/BQRBKRNN w CFcf - 0 1", true);
    board.pushMoves("g1f3 h8g6");
    chai.expect(board.isCapture("e1f1")).to.equal(false);
    board.delete();

    board = new ffish.Board("sittuyin", "8/2k5/8/4P3/4P1N1/5K2/8/8[] w - - 0 1");
    chai.expect(board.isCapture("e5e5f")).to.equal(false);
    chai.expect(() => board.isCapture("badmove")).to.throw("Invalid move 'badmove'");
    board.delete();
  });
});

describe('board.moveStack()', function () {
  it("it returns the move stack in UCI notation", () => {
    let board = new ffish.Board();
    chai.expect(board.isBikjang()).to.equal(false);
    board.push("e2e4");
    board.push("e7e5");
    board.push("g1f3");
    chai.expect(board.moveStack()).to.equal("e2e4 e7e5 g1f3");
    board.setFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4");
    board.pushSan("Qxf7#");
    chai.expect(board.moveStack()).to.equal("h5f7");
    board.delete();
  });
});

describe('board.pushMoves(uciMoves)', function () {
  it("it pushes multiple uci moves on the board, passed as a string with ' ' as delimiter", () => {
    let board = new ffish.Board();
    board.pushMoves("e2e4 e7e5 g1f3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });

  it("it stops processing at first invalid uci move", () => {
    let board = new ffish.Board();
    board.pushMoves("e2e4 badmove g1f3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1");
    board.delete();
  });
});

describe('board.pushSanMoves(sanMoves)', function () {
  it("it pushes multiple san moves on the board, passed as a string with ' ' as delimiter", () => {
    let board = new ffish.Board();
    board.pushSanMoves("e4 e5 Nf3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });

  it("it stops processing at first invalid san move", () => {
    let board = new ffish.Board();
    board.pushSanMoves("e4 ?? Nf3");
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1");
    board.delete();
  });
});

describe('board.pushSanMoves(sanMoves, notation)', function () {
  it("it pushes multiple san moves on the board, passed as a string with ' ' as delimiter", () => {
    let board = new ffish.Board();
    board.pushSanMoves("e4 e5 Nf3", ffish.Notation.SAN);
    chai.expect(board.fen()).to.equal("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
    board.delete();
  });
});

describe('board.pocket(turn)', function () {
  it("it returns the pocket for the given player as a string with no delimiter. All pieces are returned in lower case.", () => {
    let board = new ffish.Board("crazyhouse", "rnb1kbnr/ppp1pppp/8/8/8/5q2/PPPP1PPP/RNBQKB1R/Pnp w KQkq - 0 4");
    chai.expect(board.pocket(WHITE)).to.equal("p");
    chai.expect(board.pocket(BLACK)).to.equal("np");
    board.delete();
    let board2 = new ffish.Board("crazyhouse", "rnb1kbnr/ppp1pppp/8/8/8/5q2/PPPP1PPP/RNBQKB1R[Pnp] w KQkq - 0 4");
    chai.expect(board2.pocket(WHITE)).to.equal("p");
    chai.expect(board2.pocket(BLACK)).to.equal("np");
    board2.delete();
  });
});

describe('board.toString()', function () {
  it("it returns a compact string representation of the board.", () => {
    const board = new ffish.Board("chess", "rnb1kbnr/ppp1pppp/8/3q4/8/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3");
    chai.expect(board.toString()).to.equal("r n b . k b n r\n" +
                                           "p p p . p p p p\n" +
                                           ". . . . . . . .\n" +
                                           ". . . q . . . .\n" +
                                           ". . . . . . . .\n" +
                                           ". . . . . . . .\n" +
                                           "P P P P . P P P\n" +
                                           "R N B Q K B N R");
    board.delete();
    const board2 = new ffish.Board("xiangqi");
    chai.expect(board2.toString()).to.equal("r n b a k a b n r\n" +
                                            ". . . . . . . . .\n" +
                                            ". c . . . . . c .\n" +
                                            "p . p . p . p . p\n" +
                                            ". . . . . . . . .\n" +
                                            ". . . . . . . . .\n" +
                                            "P . P . P . P . P\n" +
                                            ". C . . . . . C .\n" +
                                            ". . . . . . . . .\n" +
                                            "R N B A K A B N R");
    board2.delete();
  });
});

describe('board.toVerboseString()', function () {
  it("it returns a verbose string representation of the board.", () => {
    const board = new ffish.Board("chess", "rnb1kbnr/ppp1pppp/8/3q4/8/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3");
    const verbose = board.toVerboseString();
    chai.expect(verbose).to.include("Fen: rnb1kbnr/ppp1pppp/8/3q4/8/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3");
    chai.expect(verbose).to.include("Sfen: rnb1kbnr/ppp1pppp/8/3q4/8/8/PPPP1PPP/RNBQKBNR b - 5");
    chai.expect(verbose).to.match(/Key: [0-9A-F]{16}\nCheckers: \nChased: $/);
    board.delete();
    const board2 = new ffish.Board("xiangqi");
    const verbose2 = board2.toVerboseString();
    chai.expect(verbose2).to.include("Fen: rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w - - 0 1");
    chai.expect(verbose2).to.include("Sfen: rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR b - 1");
    chai.expect(verbose2).to.match(/Key: [0-9A-F]{16}\nCheckers: \nChased: $/);
    board2.delete();
  });
});

describe('board.variant()', function () {
  it("it returns the uci-variant of the board.", () => {
    const board = new ffish.Board("chess");
    chai.expect(board.variant()).to.equal("chess");
    board.delete();
    const board2 = new ffish.Board("");
    chai.expect(board2.variant()).to.equal("chess");
    board2.delete();
    const board3 = new ffish.Board("standard");
    chai.expect(board3.variant()).to.equal("chess");
    board3.delete();
    const board4 = new ffish.Board("Standard");
    chai.expect(board4.variant()).to.equal("chess");
    board4.delete();
    const board5 = new ffish.Board("atomic");
    chai.expect(board5.variant()).to.equal("atomic");
    board5.delete();
    chai.expect(() => new ffish.Board("not-a-variant")).to.throw("No such variant 'not-a-variant'");
  });
});

describe('ffish.info()', function () {
  it("it returns the version of the Fairy-Stockfish binary", () => {
    chai.expect(ffish.info()).to.be.a('string');
  });
});

describe('ffish.setOption(name, value)', function () {
  it("it sets a string uci option value pair", () => {
    ffish.setOption("VariantPath", "variants.ini");
    chai.expect(() => ffish.setOption("DefinitelyNotAnOption", "x")).to.throw("No such option 'DefinitelyNotAnOption'");
    chai.expect(true).to.equal(true);
  });
});

describe('ffish.setOptionInt(name, value)', function () {
  it("it sets an int uci option value pair", () => {
    ffish.setOptionInt("Threads", 4);
    chai.expect(true).to.equal(true);
  });
});

describe('ffish.setOptionBool(name, value)', function () {
  it("it sets a boolean uci option value pair", () => {
    ffish.setOptionBool("Ponder", true);
    chai.expect(true).to.equal(true);
  });
});

describe('ffish.capturesToHand(uciVariant)', function () {
    it("it checks if the given uci-variant rules contain capturesToHand", () => {
      chai.expect(ffish.capturesToHand("seirawan")).to.equal(false);
      chai.expect(ffish.capturesToHand("shouse")).to.equal(true);
    });
});

describe('ffish.startingFen(uciVariant)', function () {
    it("it returns the starting fen for the given uci-variant.", () => {
      chai.expect(ffish.startingFen("chess")).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
      chai.expect(() => ffish.startingFen("not-a-variant")).to.throw("No such variant 'not-a-variant'");
    });
});

describe('ffish.validateFen(fen)', function () {
    it("it validates a given chess fen and returns +1 if fen is valid. Otherwise an error code will be returned.", () => {
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1")).to.equal(1);
      chai.expect(ffish.validateFen("6k1/R7/2p4p/2P2p1P/PPb2Bp1/2P1K1P1/5r2/8 b - - 4 39")).to.equal(1);
    });
});

describe('ffish.validateFen(fen, uciVariant)', function () {
    const FEN_INVALID_CHAR = -10;

    it("rejects multiple auto movers on one side", () => {
      chai.expect(ffish.validateFen("4k3/8/8/8/8/8/SS6/4K3 w - - 0 1", "immortal-snail")).to.equal(-18);
    });

    it("it validates a given fen and returns +1 if fen is valid. Otherwise an error code will be returned.", () => {
      // check if starting fens are valid for all variants
      const variants = ffish.variants().split(" ")
      for (let idx = 0; idx < variants.length; ++idx) {
        const variant = variants[idx];
        const startFen = ffish.startingFen(variant);
        chai.expect(ffish.validateFen(startFen, variant)).to.equal(1, "Invalid start FEN for " + variant);
        // check if the FEN is still valid if board.fen() is returned
        const board = new ffish.Board(variant);
        chai.expect(ffish.validateFen(board.fen(), variant)).to.equal(1, "Invalid board.fen() for " + variant + ": " + board.fen());
        board.delete();
      }
      // alternative or skipped pocket formulation
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR/RB w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(1);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR/ w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(1);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(1);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[-] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(1);

      // error id checks
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[]wKQkq-3+301", "3check-crazyhouse")).to.equal(FEN_INVALID_CHAR);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-6);
      chai.expect(ffish.validateFen("rnbqkbnr/ppppXppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(FEN_INVALID_CHAR);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppKpp/8/8/8/8/PPPPPPPP/RNBQ1BNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-9);
      chai.expect(ffish.validateFen("rnbqkbnr/ppppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-8);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-8);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[77] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-7);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] o KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-6);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w K6kq - 3+3 0 1", "3check-crazyhouse")).to.equal(-5);
      chai.expect(ffish.validateFen("rnbq1bnr/pppkpppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-5);
      chai.expect(ffish.validateFen("rnbqkbn1/pppppppr/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-5);
      chai.expect(ffish.validateFen("rnbkqbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR/RB w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-5);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq ss 3+3 0 1", "3check-crazyhouse")).to.equal(-4);
      chai.expect(ffish.validateFen("rnbqkknr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 1", "3check-crazyhouse")).to.equal(-3);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 x 1", "3check-crazyhouse")).to.equal(-2);
      chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[] w KQkq - 3+3 0 -13", "3check-crazyhouse")).to.equal(-1);
      chai.expect(ffish.validateFen("", "chess")).to.equal(0);
      chai.expect(() => ffish.validateFen(ffish.startingFen("chess"), "not-a-variant")).to.throw("No such variant 'not-a-variant'");
      chai.expect(
        ffish.validateFen(
          "rnbqhb1r/ppppk1pp/5p2/4N2Q/4n3/8/PPPP1PPP/RNBEKB1R[He] w BCFabcdfh - 2 6",
          "seirawan",
          false
        )
      ).to.equal(1);
    });
});

describe('ffish.validateFen(fen, uciVariant, chess960)', function () {
  it("it validates a given X-FEN and returns +1 if fen is valid. Otherwise an error code will be returned.", () => {
    chai.expect(ffish.validateFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w AHah - 0 1", "chess", true)).to.equal(1);
    chai.expect(ffish.validateFen("nrbqbkrn/pppppppp/8/8/8/8/PPPPPPPP/NRBQBKRN w BGbg - 0 1", "chess", true)).to.equal(1);
  });
});

describe('ffish.validatePosition(fen, uciVariant, uciMoves, chess960)', function () {
  it("it validates a FEN together with a UCI move list.", () => {
    chai.expect(ffish.validatePosition(
      "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
      "chess",
      "e2e4 e7e5 g1f3",
      false
    )).to.equal(1);
    chai.expect(ffish.validatePosition("startpos", "chess", "e2e4 e7e5 g1f3", false)).to.equal(1);
    chai.expect(ffish.validatePosition(
      "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
      "chess",
      "e2e5",
      false
    )).to.equal(-16);
    chai.expect(ffish.validatePosition("8/8/8/8/8/8/8/8 w - - 0 1", "chess", "", false)).to.not.equal(1);
  });
});

describe('ffish.readGamePGN(pgn)', function () {
  it("it accepts CRLF, blank header lines, tabs, and attached comments", () => {
     const game = ffish.readGamePGN(
       '[Variant "chess"]\r\n\r\n[White "A"]\r\n[Black "B"]\r\n\r\n1.\te4{opening} e5\t2.Nf3 *'
     );
     chai.expect(game.headers('White')).to.equal('A');
     chai.expect(game.headers('Black')).to.equal('B');
     chai.expect(game.mainlineMoves()).to.equal('e2e4 e7e5 g1f3');
     game.delete();
  });

  it("it advances past unmatched closers and adjacent annotations", () => {
     const game = ffish.readGamePGN('1. e4}$1\te5(1... c5 ; ignore ) bogus\n)2.Nf3*');
     chai.expect(game.mainlineMoves()).to.equal('e2e4 e7e5 g1f3');
     game.delete();
  });

  it("it keeps results touching a variation and following games", () => {
     for (const result of ['1-0', '0-1', '1/2-1/2']) {
       const game = ffish.readGamePGN(
         `1.e4 e5(1...c5)${result}\n\n[Event "Next"]\n\n1.d4 *`
       );
       chai.expect(game.mainlineMoves()).to.equal('e2e4 e7e5');
       game.delete();
     }
     const second = ffish.readGamePGN(
       '[Event "One"]\n\n1.c4(1.d4)1/2-1/2\n\n[Event "Two"]\n\n1.Nf3 *\n'
     );
     chai.expect(second.headers('Event')).to.equal('One');
     chai.expect(second.mainlineMoves()).to.equal('c2c4');
     second.delete();
  });

  it("it treats semicolon text as a line comment", () => {
     const game = ffish.readGamePGN(
       '[Variant "chess"]\n\n1. e4 ; ignore this rest of the line\n1... e5 *'
     );
     chai.expect(game.mainlineMoves()).to.equal('e2e4 e7e5');
     game.delete();
  });

  it("it reads a pgn string and returns a game object", () => {
     const fs = require('fs');
     const pgnFiles = ['deep_blue_kasparov_1997.pgn', 'lichess_pgn_2018.12.21_JannLee_vs_CrazyAra.j9eQS4TF.pgn', 'c60_ruy_lopez.pgn', 'pychess-variants_zJxHRVm1.pgn', 'Syrov - Dgebuadze.pgn', 'pychess-variants_YHEWvfWF.pgn'];

     const expectedFens = ["1r6/5kp1/RqQb1p1p/1p1PpP2/1Pp1B3/2P4P/6P1/5K2 b - - 14 45",
                           "3r2kr/2pb1Q2/4ppp1/3pN2p/1P1P4/3PbP2/P1P3PP/6NK[PPqrrbbnn] b - - 0 37",
                           "r1bqkbnr/pppp1ppp/2n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R b KQkq - 3 3",
                           "r1bQkb1r/ppp1pppp/2P5/2n2q2/8/2N2N2/PPP2PPP/R1BEKB1R[Hh] b KQCFkqcf - 0 8",
                           "5rk1/4p3/2p3rR/2p1P3/2Pp1B2/1P1P2P1/2N1n3/6K1 w - - 1 44",
                           "r1q3r1/pp3p2/2kN1bp1/8/3P1H2/6P1/PPP2BKP/R2E1R2[h] b acg - 0 20"];

     for (let idx = 0; idx < pgnFiles.length; ++idx) {
       const pgnFilePath = pgnDir + pgnFiles[idx];
       const data = fs.readFileSync(pgnFilePath, 'utf8');
       const game = ffish.readGamePGN(data);

       const is960 = game.headers('Variant').endsWith('960');
       const variant = game.headers('Variant').toLowerCase().replace('960', '');
       const fen = game.headers('FEN');
       const board = new ffish.Board(variant, fen, is960);
       const mainlineMoves = game.mainlineMoves().split(" ");
       for (let idx2 = 0; idx2 < mainlineMoves.length; ++idx2) {
           board.push(mainlineMoves[idx2]);
           chai.expect(ffish.validateFen(board.fen(), variant, is960)).to.equal(1);
       }
       chai.expect(board.fen()).to.equal(expectedFens[idx]);
       board.delete();
       game.delete();
     }
  });

});

describe('game.headerKeys()', function () {
  it("it returns all available header keys of the loaded game", () => {
     const fs = require('fs');
     const pgnFile = 'lichess_pgn_2018.12.21_JannLee_vs_CrazyAra.j9eQS4TF.pgn';
     const pgnFilePath = pgnDir + pgnFile;
     const data = fs.readFileSync(pgnFilePath, 'utf8');
     const game = ffish.readGamePGN(data);
     chai.expect(game.headerKeys()).to.equal('Annotator Termination Variant ECO WhiteTitle BlackRatingDiff UTCTime Result WhiteElo Black UTCDate TimeControl BlackElo Event WhiteRatingDiff BlackTitle White Date Opening Site');
     game.delete();
  });
});


describe('game.headers(key)', function () {
  it("it returns the value for a given header key of a loaded game", () => {
     const fs = require('fs');
     const pgnFile = 'pychess-variants_zJxHRVm1.pgn';
     const pgnFilePath = pgnDir + pgnFile;
     const data = fs.readFileSync(pgnFilePath, 'utf8');
     const game = ffish.readGamePGN(data);
     chai.expect(game.headers("White")).to.equal("catask");
     chai.expect(game.headers("Black")).to.equal("Fairy-Stockfish");
     chai.expect(game.headers("Variant")).to.equal("Seirawan");
     chai.expect(game.headers("FEN")).to.equal("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR[HEhe] w KQBCDFGkqbcdfg - 0 1");

     game.delete();
  });
});

describe('game.mainlineMoves()', function () {
  it("it returns the mainline of the loaded game in UCI notation", () => {
     const fs = require('fs');
     const pgnFile = 'lichess_pgn_2018.12.21_JannLee_vs_CrazyAra.j9eQS4TF.pgn';
     const pgnFilePath = pgnDir + pgnFile;
     const data = fs.readFileSync(pgnFilePath, 'utf8');
     const game = ffish.readGamePGN(data);
     chai.expect(game.mainlineMoves()).to.equal('e2e4 b8c6 b1c3 g8f6 d2d4 d7d5 e4e5 f6e4 f1b5 a7a6 b5c6 b7c6 g1e2 c8f5 e1g1 e7e6 f2f3 e4c3 b2c3 h7h5 N@e3 N@h4 N@a5 B@d7 e3f5 h4f5 B@b7 N@e3 a5c6 e3d1 c6d8 a8d8 f1d1 Q@b5 b7a6 b5a6 P@d3 N@e3 c1e3 f5e3 P@d6 e3d1 a1d1 B@e3 g1h1 f8d6 e5d6 a6d6 B@b4 d6b4 c3b4 P@f2 Q@f1 R@g1 f1g1 f2g1q d1g1 P@f2 N@g6 f2g1q e2g1 Q@e7 Q@d6 f7g6 d6e7 e8e7 R@f7 e7f7 N@e5 f7g8 N@f6 g7f6 Q@f7');
     game.delete();
  });
});

describe('ffish.variants()', function () {
  it("it returns all currently available variants", () => {
    chai.expect(ffish.variants().includes("chess")).to.equal(true);
    chai.expect(ffish.variants().includes("crazyhouse")).to.equal(true);
    chai.expect(ffish.variants().includes("dragon")).to.equal(true);
    chai.expect(ffish.variants().includes("janggi")).to.equal(true);
    if (process.env.FSX_REQUIRE_VLB === '1') {
      const variants = ffish.variants().split(' ');
      for (const variant of ['chu_shogi', 'dai_shogi']) {
        chai.expect(variants, `required VLB variant ${variant}`).to.include(variant);
      }
    }
  });
});

describe('Chu Shogi rules on very-large-board builds', function () {
  it('validates and replays saved Chu history and captured kings', function () {
    if (!ffish.variants().split(' ').includes('chu_shogi')) this.skip();
    const variant = 'chu_shogi';
    const start = new ffish.Board(variant);
    try {
      const rows = start.fen().split(' ')[0].split('/');
      chai.expect(rows[1]).to.equal("l'1b1b'k'h'b'1b1l'");
      chai.expect(rows[10]).to.equal("L'1B1B'H'K'B'1B1L'");
    } finally { start.delete(); }
    const fen = '11k/P11/12/12/12/7b4/12/12/12/12/12/11K w - - 0 1 D:a11';
    chai.expect(ffish.validateFen(fen, variant, false)).to.equal(1);
    chai.expect(ffish.validateFen(fen + ' T:b2', variant, false)).to.equal(1);
    const board = new ffish.Board(variant, fen);
    try {
      chai.expect(board.push('a11a12+')).to.equal(true);
      chai.expect(board.fen()).not.to.include(' D:');
      chai.expect(ffish.validateFen(board.fen(), variant, false)).to.equal(1);
    } finally { board.delete(); }
    const prince = '11k/12/12/12/12/12/12/12/12/12/12/Y11 w - - 0 1';
    chai.expect(ffish.validateFen(prince, variant, false)).to.equal(1);
    const bare = new ffish.Board(variant, "11k/12/12/12/12/12/5j'6/12/12/12/12/K11 w - - 0 1");
    try { chai.expect(bare.result()).to.equal('0-1'); }
    finally { bare.delete(); }
  });

  it('adjudicates attacking cycles and the fourth mutual-jitto occurrence', function () {
    if (!ffish.variants().split(' ').includes('chu_shogi')) this.skip();
    const cases = [
      ['11k/12/12/12/pp10/12/12/12/12/12/R11/11K b - - 0 1',
       ['l12k12', 'a2b2', 'k12l12', 'b2a2'], '0-1'],
      ['5k6/11r/12/12/p11/12/12/11P/12/12/R11/5K6 b - - 0 1',
       ['l11l10', 'a2a3', 'l10l11', 'a3a2'], '1-0'],
      ["5k6/11j'/12/12/12/12/12/12/12/12/J'11/5K6 b - - 0 1",
       ['l11l12l11', 'a2a3a2'], '1-0'],
    ];
    for (const [fen, cycle, expected] of cases) {
      const board = new ffish.Board('chu_shogi', fen);
      try {
        for (let repeat = 0; repeat < 3; ++repeat) {
          chai.expect(board.result()).to.equal('*');
          for (const move of cycle) chai.expect(board.push(move), move).to.equal(true);
        }
        chai.expect(board.result()).to.equal(expected);
      } finally {
        board.delete();
      }
    }
  });
});

describe('two-leg route parsing', function () {
  it('rejects an explicit royal route through check', function () {
    ffish.loadVariantConfig('[js-royal-route:chess]\nking = k:0\n'
      + 'twoStepMoves = k:NW>NE,NE>NW\nroyalPieceNoThroughCheck = true\ncastling = false\n');
    const board = new ffish.Board('js-royal-route', 'k7/8/2b5/8/4K3/8/8/8 w - - 0 1');
    try {
      chai.expect(board.push('e4d5e6')).to.equal(false);
      chai.expect(board.push('e4f5e6')).to.equal(true);
    } finally { board.delete(); }
  });
});

describe('compiled board capacity', function () {
  it('checks the banner, maximum coordinates, move/undo and oversized rejection', function () {
    const info = ffish.info();
    const family = info.includes(' HB ') ? 'huge' : info.includes(' VLB ') ? 'very-large'
      : info.includes(' LB ') ? 'large' : 'normal';
    if (process.env.FSX_TEST_BOARD_FAMILY)
      chai.expect(family).to.equal(process.env.FSX_TEST_BOARD_FAMILY);
    const [width, height] = {normal: [8, 8], large: [12, 10], 'very-large': [16, 16], huge: [22, 22]}[family];
    const fen = `${width - 1}k/${width - 2}R1/` + `${width}/`.repeat(height - 3)
      + `K${width - 1} w - - 0 1`;
    ffish.loadVariantConfig(`[js-capacity:chess]\nmaxFile = ${width}\nmaxRank = ${height}\n`
      + 'castling = false\nallowChecks = true\nstartFen = ' + fen + '\n');
    const board = new ffish.Board('js-capacity');
    try {
      chai.expect(ffish.validateFen(fen, 'js-capacity', false)).to.equal(1);
      const file = String.fromCharCode(97 + width - 2);
      const move = `${file}${height - 1}${file}${height}`;
      chai.expect(board.legalMoves().split(' ')).to.include(move);
      chai.expect(board.push(move)).to.equal(true);
      chai.expect(board.fen()).to.equal(`${width - 2}Rk/` + `${width}/`.repeat(height - 2)
        + `K${width - 1} b - - 1 1`);
      board.pop();
      chai.expect(board.fen()).to.equal(fen);
      chai.expect(JSON.parse(ffish.variantInfo('js-capacity')).board.width).to.equal(width);
    } finally { board.delete(); }
    for (const [w, h] of [[width + 1, height], [width, height + 1]]) {
      ffish.loadVariantConfig(`[js-oversized:chess]\nmaxFile = ${w}\nmaxRank = ${h}\n`);
      chai.expect(ffish.variants().split(' ')).not.to.include('js-oversized');
      chai.expect(ffish.variantInfo('js-oversized')).to.equal('');
    }
  });
});

describe('Huge-board placement variants', function () {
  before(function () {
    if (!ffish.info().includes(' HB ')) {
      if (process.env.FSX_REQUIRE_HUGE === '1') throw new Error('Expected a Huge boards module');
      this.skip();
    }
  });

  function fen(pieces, turn = 'w', points = '', size = 19) {
    const rows = [];
    for (let y = size - 1; y >= 0; --y) {
      let row = '', empty = 0;
      for (let x = 0; x < size; ++x) {
        const piece = pieces[`${x},${y}`];
        if (piece) { row += (empty || '') + piece; empty = 0; }
        else ++empty;
      }
      rows.push(row + (empty || ''));
    }
    return rows.join('/') + ` ${turn} - - 0 1` + points;
  }

  it('loads all seven definitions and restores boundary drops', function () {
    for (const [variant, size, passes] of [['gomoku-19x19', 19, false], ['hex-19x19', 19, false],
      ['hex-22x22', 22, false], ['go19', 19, true], ['capture-go19', 19, false],
      ['nogo19', 19, false], ['suicide-go19', 19, true]]) {
      const info = JSON.parse(ffish.variantInfo(variant));
      chai.expect(info.board.width, variant).to.equal(size);
      chai.expect(info.board.height, variant).to.equal(size);
      chai.expect(ffish.validateFen(info.board.startFen, variant, false), variant).to.equal(1);
      const board = new ffish.Board(variant);
      try {
        const start = board.fen();
        chai.expect(board.legalMoves().split(' ').length, variant).to.equal(size * size + Number(passes));
        const move = `P@${String.fromCharCode(96 + size)}${size}`;
        chai.expect(board.push(move), variant).to.equal(true);
        chai.expect(board.fen(), variant).not.to.equal(start);
        board.pop();
        chai.expect(board.fen(), variant).to.equal(start);
      } finally { board.delete(); }
    }
  });

  it('plays Pente with its center opening, pair captures and five-in-a-row win', function () {
    const pente = new ffish.Board('pente');
    try {
      const start = pente.fen();
      chai.expect(start.split(' ')[0]).to.equal(fen({'9,9': 'p'}).split(' ')[0]);
      chai.expect(start.split(' ')[1]).to.equal('w');
      chai.expect(pente.legalMoves().split(' ').length).to.equal(360);
      chai.expect(pente.legalMoves().split(' ')).not.to.include('P@j10');
    } finally { pente.delete(); }

    const capture = new ffish.Board('pente', fen({'2,9': 'p', '3,9': 'p', '4,9': 'P'}, 'w', ' {0 0}'));
    try {
      chai.expect(capture.push('P@b10')).to.equal(true);
      chai.expect(capture.fen().split(' ')[0]).to.equal(fen({'1,9': 'P', '4,9': 'P'}).split(' ')[0]);
      chai.expect(capture.fen()).to.match(/\{2 0\}$/);
      chai.expect(capture.result()).to.equal('*');
    } finally { capture.delete(); }

    const five = {};
    for (let x = 0; x < 4; ++x) five[`${x},0`] = 'P';
    const line = new ffish.Board('pente', fen(five));
    try {
      chai.expect(line.push('P@e1')).to.equal(true);
      chai.expect(line.result()).to.equal('1-0');
      line.pop();
      chai.expect(line.result()).to.equal('*');
    } finally { line.delete(); }
  });

  it('adjudicates high-rank Gomoku and Hex connections', function () {
    for (const [variant, first, size, turn] of [['gomoku-19x19', 14, 19, 'w'],
      ['hex-19x19', 0, 19, 'w'], ['hex-19x19', 0, 19, 'b'],
      ['hex-22x22', 0, 22, 'w'], ['hex-22x22', 0, 22, 'b']]) {
      const pieces = {};
      for (let i = first; i < size - 1; ++i)
        pieces[turn === 'w' ? `${i},${size - 1}` : `${size - 1},${i}`] = turn === 'w' ? 'P' : 'p';
      const board = new ffish.Board(variant, fen(pieces, turn, '', size));
      try {
        chai.expect(board.result()).to.equal('*');
        chai.expect(board.push(`P@${String.fromCharCode(96 + size)}${size}`)).to.equal(true);
        chai.expect(board.result()).to.equal(turn === 'w' ? '1-0' : '0-1');
        board.pop();
        chai.expect(board.result()).to.equal('*');
      } finally { board.delete(); }
    }
  });

  it('applies high-corner captures and suicide policies', function () {
    const corner = {'18,18': 'p', '17,18': 'P'};
    const capture = new ffish.Board('capture-go19', fen(corner, 'w', ' {0 0}'));
    const nogo = new ffish.Board('nogo19', fen(corner));
    const surround = {'17,18': 'p', '18,17': 'p'};
    const go = new ffish.Board('go19', fen(surround));
    const suicide = new ffish.Board('suicide-go19', fen(surround));
    try {
      const initial = capture.fen();
      chai.expect(capture.push('P@s18')).to.equal(true);
      chai.expect(capture.result()).to.equal('1-0');
      capture.pop();
      chai.expect(capture.fen()).to.equal(initial);
      chai.expect(capture.result()).to.equal('*');
      chai.expect(nogo.legalMoves().split(' ')).not.to.include('P@s18');
      chai.expect(go.legalMoves().split(' ')).not.to.include('P@s19');
      const before = suicide.fen();
      chai.expect(suicide.push('P@s19')).to.equal(true);
      chai.expect(suicide.fen().split(' ')[0]).to.equal(before.split(' ')[0]);
      suicide.pop();
      chai.expect(suicide.fen()).to.equal(before);
    } finally { capture.delete(); nogo.delete(); go.delete(); suicide.delete(); }
  });

  it('retains the documented Go two-pass draw', function () {
    const board = new ffish.Board('go19');
    try {
      chai.expect(board.result()).to.equal('*');
      chai.expect(board.push('0000')).to.equal(true);
      chai.expect(board.result()).to.equal('*');
      chai.expect(board.push('0000')).to.equal(true);
      chai.expect(board.result()).to.equal('1/2-1/2');
      board.pop();
      chai.expect(board.result()).to.equal('*');
    } finally { board.delete(); }
    const almostFull = {};
    for (let x = 0; x < 19; ++x)
      for (let y = 0; y < 19; ++y)
        if (x !== 18 || y !== 18) almostFull[`${x},${y}`] = 'P';
    const nogo = new ffish.Board('nogo19', fen(almostFull, 'b'));
    try {
      chai.expect(nogo.legalMoves()).to.equal('');
      chai.expect(nogo.result()).to.equal('1-0');
    } finally { nogo.delete(); }
  });
});

describe('cross-board global table stability', function () {
  it('keeps per-variant tables correct across interleaved boards', function () {
    // Boards share global piece/attack tables; using a board must refresh
    // them for its own variant, or a later board silently corrupts earlier
    // ones (custom knight moves vanished after a plain chess board existed).
    ffish.loadVariantConfig('[js-crossknight:chess]\ncustomPiece1 = n:K\n');
    const fen = '4k3/8/8/8/8/1N6/8/4K3 w - - 0 1';
    const custom = new ffish.Board('js-crossknight', fen);
    try {
      const before = custom.legalMoves();
      chai.expect(before.split(' ')).to.include('b3c4');
      chai.expect(before.split(' ')).to.not.include('b3a5');
      const chess = new ffish.Board('chess', fen);
      try {
        chai.expect(chess.legalMoves().split(' ')).to.include('b3a5');
        chai.expect(chess.legalMoves().split(' ')).to.not.include('b3c4');
        chai.expect(custom.legalMoves()).to.equal(before);
      } finally { chess.delete(); }
    } finally { custom.delete(); }
  });
});
