import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { describe, it } from "node:test";
import {
  GAME_SHAPES,
  NETHER_KING_BASE_IDS,
  SHAPE_NAMES,
  fromGameLog,
  gameCells,
  gameIndexCell,
  netherKingAnchors,
  netherKingCells,
  netherKingRotation,
  onBoard,
  placementOf,
  shapeCells,
  slateCells,
} from "../dist/index.js";

const conf = JSON.parse(readFileSync(new URL("../conformance/slates.json", import.meta.url), "utf8"));

// Cells compared as sets.
const sorted = (cells) => [...cells].map(([c, r]) => [c, r]).sort((a, b) => a[1] - b[1] || a[0] - b[0]);
const sameCells = (a, b, msg) => assert.deepEqual(sorted(a), sorted(b), msg);

describe("conformance: slates", () => {
  it("knows the usable board cells", () => {
    const usable = [];
    for (let r = -1; r <= 6; r++) for (let c = -1; c <= 6; c++) if (onBoard(c, r)) usable.push([c, r]);
    sameCells(usable, conf.board.usableCells);
    assert.equal(onBoard(2.5, 2), false);
  });

  it("has the same base shapes", () => {
    assert.deepEqual(SHAPE_NAMES, Object.keys(conf.shapes));
    for (const name of SHAPE_NAMES) sameCells(shapeCells(name, 0, [0, 0], false), conf.shapes[name], name);
  });

  for (const s of conf.shapeCells)
    it(`places ${s.shape} rotation ${s.rotation} flip ${s.flip} at [${s.cell}]`, () => {
      sameCells(shapeCells(s.shape, s.rotation, s.cell, s.flip), s.cells);
      sameCells(slateCells({ kind: "god", shape: s.shape, rotation: s.rotation, flip: s.flip, cell: s.cell }), s.cells);
    });

  for (const s of conf.slateCells)
    it(`reads ${JSON.stringify(s.slate)}: ${s.note}`, () => {
      sameCells(slateCells(s.slate), s.cells);
    });

  it("turns Nether King anchors about the board centre", () => {
    for (const [d, anchors] of Object.entries(conf.netherKing.anchors)) assert.deepEqual(netherKingAnchors(d), anchors, d);
  });

  for (const n of conf.netherKing.cases)
    it(`places ${n.divinity} with ${n.brands} brands from [${n.source}] at turn ${n.rotation}`, () => {
      sameCells(netherKingCells(n.divinity, n.source, n.rotation, n.brands), n.cells);
      const slate = { kind: "netherking", shape: "Nether King", divinity: n.divinity, cell: n.source, rotation: n.rotation, branded: Array(n.brands).fill("x") };
      sameCells(slateCells(slate), n.cells);
    });

  for (const n of conf.netherKing.rotation)
    it(`gives ${n.divinity} at [${n.source}] (was ${n.current}) rotation ${n.rotation}`, () => {
      assert.equal(netherKingRotation(n.divinity, n.source, n.current), n.rotation);
    });

  it("maps the Nether King base ids", () => {
    assert.deepEqual(Object.fromEntries(Object.entries(NETHER_KING_BASE_IDS)), conf.netherKing.baseIds);
  });

  for (const g of conf.gameLog)
    it(`reads game log Index ${g.index}, ShapeId ${g.shapeId}, Direction ${g.direction} (${g.source})`, () => {
      sameCells(gameCells(g.index, g.shapeId, g.direction), g.cells);
      assert.deepEqual(fromGameLog(g.index, g.shapeId, g.direction), g.placement);
      sameCells(shapeCells(g.placement.shape, g.placement.rotation, g.placement.cell, g.placement.flip), g.cells);
    });
});

describe("slate placement", () => {
  it("finds back every placement of every shape (same cells, TorchOfBuilding's search order)", () => {
    for (const shape of SHAPE_NAMES)
      for (let rotation = 0; rotation < 4; rotation++)
        for (const flip of [false, true]) {
          const cells = shapeCells(shape, rotation, [1, 1], flip);
          const p = placementOf(shape, cells);
          assert.ok(p, `${shape} ${rotation} ${flip}`);
          sameCells(shapeCells(p.shape, p.rotation, p.cell, p.flip), cells);
          assert.ok(p.rotation < rotation || (p.rotation === rotation && (!p.flip || flip)), `${shape} ${rotation} ${flip}: first match`);
        }
  });

  it("treats rotation mod 4, negative turns included", () => {
    sameCells(shapeCells("L", 5, [2, 1]), shapeCells("L", 1, [2, 1]));
    sameCells(shapeCells("L", -1, [2, 1]), shapeCells("L", 3, [2, 1]));
  });

  it("returns undefined for unknown shapes and unplaced slates", () => {
    assert.equal(shapeCells("Hexagon", 0, [0, 0]), undefined);
    assert.equal(placementOf("Hexagon", [[0, 0]]), undefined);
    assert.equal(placementOf("L", [[0, 0]]), undefined);
    assert.equal(slateCells({ kind: "god", shape: "L" }), undefined);
    assert.equal(fromGameLog(33, 9990, 0), undefined);
    assert.equal(gameCells(33, 9990, 0), undefined);
  });

  it("reads the game log Index", () => {
    assert.deepEqual(gameIndexCell(11), [0, 0]);
    assert.deepEqual(gameIndexCell(34), [2, 3]);
    assert.deepEqual(gameIndexCell(66), [5, 5]);
  });

  it("looks Residence of Stars up by its whole id and other shapes by ShapeId / 10", () => {
    assert.ok(GAME_SHAPES[2100] && GAME_SHAPES[2101]);
    sameCells(gameCells(34, 1031, 0), gameCells(34, 1030, 0));
    assert.notDeepEqual(sorted(gameCells(34, 2100, 0)), sorted(gameCells(34, 2101, 0)));
  });
});
