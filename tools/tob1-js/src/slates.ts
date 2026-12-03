// Divinity slate placement as TorchOfBuilding does it (its slate-placement.md). Coordinates are
// [column, row], 0-based, column 0 on the left and row 0 at the top (rows grow downward), as in the build JSON.
import type { Slate } from "./types.js";

/** A board cell: [column, row]. */
export type Cell = [column: number, row: number];

/** A slate's placement in the build JSON. */
export interface Placement {
  shape: ShapeName;
  rotation: number;
  flip: boolean;
  cell: Cell;
}

/** Board size: 6 columns × 6 rows, of which rows of 2, 4, 6, 6, 4, 2 cells (centred) are usable. */
export const BOARD_SIZE = 6;

/** Base cells of each shape, [column, row], before flip and rotation. */
export const SHAPES = {
  L: [
    [0, 0],
    [0, 1],
    [0, 2],
    [1, 2],
  ],
  T: [
    [0, 0],
    [1, 0],
    [2, 0],
    [1, 1],
  ],
  Box: [
    [0, 0],
    [1, 0],
    [0, 1],
    [1, 1],
  ],
  S: [
    [1, 0],
    [2, 0],
    [0, 1],
    [1, 1],
  ],
  "1x1": [[0, 0]],
  "Fallen Starlight": [
    [0, 0],
    [0, 1],
  ],
  "A Corner of Divinity": [
    [0, 0],
    [0, 1],
    [1, 1],
  ],
  "Space Rift": [
    [0, 0],
    [0, 1],
    [0, 2],
    [0, 3],
    [0, 4],
    [0, 5],
  ],
  "Pedigree of Gods": [
    [0, 0],
    [1, 0],
    [0, 1],
    [1, 1],
    [2, 1],
    [1, 2],
    [2, 2],
  ],
  "Residence of Stars": [
    [2, 0],
    [0, 1],
    [1, 1],
    [2, 1],
    [1, 2],
    [2, 2],
    [3, 2],
    [1, 3],
  ],
} as const satisfies Record<string, readonly (readonly [number, number])[]>;

export type ShapeName = keyof typeof SHAPES;
export const SHAPE_NAMES = Object.keys(SHAPES) as ShapeName[];
/** The shapes a god slate can have, in TorchOfBuilding's search order. A mirrored L is `L` flipped, Z is `S` flipped. */
export const GOD_SHAPES: readonly ShapeName[] = ["L", "T", "Box", "S"];

export const isShapeName = (s: unknown): s is ShapeName =>
  typeof s === "string" && Object.prototype.hasOwnProperty.call(SHAPES, s);

const turns = (t: number): number => ((Math.trunc(t) % 4) + 4) % 4;
// A quarter turn clockwise on screen (rows grow downward): (c, r) -> (−r, c).
const turn = ([c, r]: readonly [number, number]): Cell => [-r || 0, c];

/**
 * The board cells of a shape placed with `cell` as the top-left corner of its bounding box after `flip` (a
 * left-right mirror, applied first) and `rotation` quarter turns clockwise. `undefined` for an unknown shape.
 * Cells may fall off the board: check them with `onBoard`.
 */
export function shapeCells(
  shape: string,
  rotation: number,
  cell: readonly [number, number],
  flip = false,
): Cell[] | undefined {
  if (!isShapeName(shape)) return undefined;
  let pts: Cell[] = SHAPES[shape].map(([c, r]): Cell => [flip ? -c || 0 : c, r]);
  for (let k = 0; k < turns(rotation); k++) pts = pts.map(turn);
  const c0 = Math.min(...pts.map((p) => p[0]));
  const r0 = Math.min(...pts.map((p) => p[1]));
  return pts.map(([c, r]): Cell => [c - c0 + cell[0], r - r0 + cell[1]]);
}

/** True when [column, row] is a usable cell of the board (rows of 2, 4, 6, 6, 4, 2 cells, centred). */
export function onBoard(column: number, row: number): boolean {
  if (!Number.isInteger(column) || !Number.isInteger(row)) return false;
  if (row < 0 || row > 5 || column < 0 || column > 5) return false;
  const inset = row === 0 || row === 5 ? 2 : row === 1 || row === 4 ? 1 : 0;
  return column >= inset && column <= 5 - inset;
}

const cellKey = (cells: readonly (readonly [number, number])[]): string =>
  cells
    .map((c) => `${c[0]},${c[1]}`)
    .sort()
    .join(";");

/**
 * TorchOfBuilding's placement of `shape` that covers exactly `cells`, searching rotation 0-3 and, for each,
 * flip false then true (several placements can cover the same cells; this order gives TorchOfBuilding's).
 * `undefined` when the shape cannot cover those cells.
 */
export function placementOf(
  shape: string,
  cells: readonly (readonly [number, number])[],
): Placement | undefined {
  if (!isShapeName(shape) || cells.length === 0) return undefined;
  const want = cellKey(cells);
  const cell: Cell = [Math.min(...cells.map((c) => c[0])), Math.min(...cells.map((c) => c[1]))];
  for (let rotation = 0; rotation < 4; rotation++)
    for (const flip of [false, true])
      if (cellKey(shapeCells(shape, rotation, cell, flip) ?? []) === want)
        return { shape, rotation, flip, cell };
  return undefined;
}

// ---------------- Nether King's Divinity ----------------

export type NetherKingDivinity = "Judgment" | "Banishment" | "Contamination";
export const NETHER_KING_DIVINITIES: readonly NetherKingDivinity[] = [
  "Judgment",
  "Banishment",
  "Contamination",
];

/** Offspring 1 and 2 from the Source at turn 0, and the turn-0 anchor (Contamination has none: it never turns). */
export const NETHER_KING: Record<
  NetherKingDivinity,
  { offsets: readonly [Cell, Cell]; anchor: Cell | null }
> = {
  Judgment: {
    offsets: [
      [0, -3],
      [3, -3],
    ],
    anchor: [1, 4],
  },
  Banishment: {
    offsets: [
      [1, -1],
      [2, -2],
    ],
    anchor: [3, 5],
  },
  Contamination: {
    offsets: [
      [0, 1],
      [0, -1],
    ],
    anchor: null,
  },
};

/** Game item BaseId of each Nether King slate. */
export const NETHER_KING_BASE_IDS: Record<number, NetherKingDivinity> = {
  394004: "Judgment",
  394005: "Contamination",
  394006: "Banishment",
};

const isDivinity = (d: unknown): d is NetherKingDivinity =>
  d === "Judgment" || d === "Banishment" || d === "Contamination";

// An anchor turned about the board centre: (c, r) -> (5 − r, c) per turn.
const turnAnchor = ([c, r]: readonly [number, number]): Cell => [5 - r, c];

/** The 4 anchor cells of a divinity, for turns 0 to 3 (empty for Contamination). */
export function netherKingAnchors(divinity: NetherKingDivinity): Cell[] {
  let a = NETHER_KING[divinity]?.anchor;
  if (!a) return [];
  const out: Cell[] = [];
  for (let t = 0; t < 4; t++, a = turnAnchor(a)) out.push([a[0], a[1]]);
  return out;
}

/**
 * The `rotation` of a Nether King whose Source is on `source`: the turn of the anchor it sits on, or `current`
 * when it is on no anchor (it keeps its last turn). Always 0 for Contamination.
 */
export function netherKingRotation(
  divinity: NetherKingDivinity,
  source: readonly [number, number],
  current = 0,
): number {
  if (!isDivinity(divinity) || NETHER_KING[divinity].anchor === null) return 0;
  const t = netherKingAnchors(divinity).findIndex((a) => a[0] === source[0] && a[1] === source[1]);
  return t >= 0 ? t : current;
}

/**
 * A Nether King's cells: the Source, then one Offspring per Brand after the first (2 at most), each offset turned
 * `rotation` times clockwise. `brands` defaults to 3 (all cells).
 */
export function netherKingCells(
  divinity: NetherKingDivinity,
  source: readonly [number, number],
  rotation = 0,
  brands = 3,
): Cell[] {
  if (!isDivinity(divinity)) return [[source[0], source[1]]];
  const nk = NETHER_KING[divinity];
  const t = nk.anchor !== null ? turns(rotation) : 0;
  const out: Cell[] = [[source[0], source[1]]];
  for (const o of nk.offsets.slice(0, Math.max(0, Math.min(2, brands - 1)))) {
    let p: Cell = o;
    for (let k = 0; k < t; k++) p = turn(p);
    out.push([source[0] + p[0], source[1] + p[1]]);
  }
  return out;
}

/**
 * The cells of a slate from the build JSON, or `undefined` when it is not placed (no `cell`) or its shape is
 * unknown. Nether King slates use `divinity` (default Judgment), `rotation` and the `branded` count. As
 * TorchOfBuilding reads them: a Space Rift is always at rotation 0, whatever is stored, and `shape: "Z"` is `S`
 * with `flip` toggled.
 */
export function slateCells(slate: Slate): Cell[] | undefined {
  const cell = slate.cell;
  if (!Array.isArray(cell) || cell.length < 2) return undefined;
  const at: Cell = [Number(cell[0]), Number(cell[1])];
  if (slate.kind === "netherking") {
    const d = isDivinity(slate.divinity) ? slate.divinity : "Judgment";
    const brands = Array.isArray(slate.branded) ? slate.branded.length : 0;
    return netherKingCells(d, at, Number(slate.rotation ?? 0), brands);
  }
  let shape = String(slate.shape ?? "");
  let flip = slate.flip === true;
  if (shape === "Z") {
    shape = "S";
    flip = !flip;
  }
  const rotation = shape === "Space Rift" ? 0 : Number(slate.rotation ?? 0);
  return shapeCells(shape, rotation, at, flip);
}

// ---------------- Game log ----------------

/**
 * The game's slate shapes (by ShapeId / 10, Residence of Stars by its whole id), cells [x, y] around the anchor,
 * and the shape TorchOfBuilding uses for each.
 */
export const GAME_SHAPES: Record<number, { cells: readonly Cell[]; shapes: readonly ShapeName[] }> = {
  101: { cells: [[0, 0], [-1, 0], [-1, -1], [0, 1]], shapes: GOD_SHAPES },
  102: { cells: [[0, 0], [0, 1], [1, 0], [1, -1]], shapes: GOD_SHAPES },
  103: { cells: [[0, 0], [1, 0], [2, 0], [0, -1]], shapes: GOD_SHAPES },
  104: { cells: [[0, 0], [-1, 0], [-2, 0], [0, -1]], shapes: GOD_SHAPES },
  105: { cells: [[0, 0], [1, 0], [0, 1], [1, 1]], shapes: GOD_SHAPES },
  106: { cells: [[0, 0], [-1, 0], [1, 0], [0, 1]], shapes: GOD_SHAPES },
  201: { cells: [[0, 0]], shapes: ["1x1"] },
  202: { cells: [[0, 0], [0, -1]], shapes: ["Fallen Starlight"] },
  203: { cells: [[0, 0], [1, 0], [0, -1]], shapes: ["A Corner of Divinity"] },
  208: { cells: [[0, -3], [0, -2], [0, -1], [0, 0], [0, 1], [0, 2]], shapes: ["Space Rift"] },
  2100: {
    cells: [[1, -2], [1, -1], [0, -1], [-1, -1], [2, 0], [1, 0], [0, 0], [0, 1]],
    shapes: ["Residence of Stars"],
  },
  2101: {
    cells: [[-1, -2], [-1, -1], [0, -1], [1, -1], [-2, 0], [-1, 0], [0, 0], [0, 1]],
    shapes: ["Residence of Stars"],
  },
  209: {
    cells: [[-1, -1], [-1, 0], [0, -1], [0, 0], [0, 1], [1, 0], [1, 1]],
    shapes: ["Pedigree of Gods"],
  },
};

const gameShape = (shapeId: number) => GAME_SHAPES[shapeId] ?? GAME_SHAPES[Math.floor(shapeId / 10)];

/** The board cell of a game log `Index`: column = Index / 10 − 1, row = Index % 10 − 1 (11 is [0, 0]). */
export function gameIndexCell(index: number): Cell {
  return [Math.floor(index / 10) - 1, (index % 10) - 1];
}

/**
 * The cells a game log slate covers: the game shape (`ShapeId`) turned `direction` times, (x, y) -> (−y, x),
 * around the `Index` cell. `undefined` for an unknown shape id.
 */
export function gameCells(index: number, shapeId: number, direction: number): Cell[] | undefined {
  const g = gameShape(shapeId);
  if (g === undefined) return undefined;
  const [col, row] = gameIndexCell(index);
  return g.cells.map((p) => {
    let q: Cell = p;
    for (let k = 0; k < turns(direction); k++) q = turn(q);
    return [col + q[0], row + q[1]];
  });
}

/**
 * TorchOfBuilding's `{shape, rotation, flip, cell}` for a slate read from the game log's Divinity page
 * (`Index`, item `ShapeId`, `Direction`). `undefined` for an unknown shape id.
 * Nether King slates have no ShapeId: their `Index` is the Source cell (`gameIndexCell`) and their
 * rotation comes from `netherKingRotation`.
 */
export function fromGameLog(index: number, shapeId: number, direction: number): Placement | undefined {
  const g = gameShape(shapeId);
  const cells = gameCells(index, shapeId, direction);
  if (g === undefined || cells === undefined) return undefined;
  for (const shape of g.shapes) {
    const p = placementOf(shape, cells);
    if (p !== undefined) return p;
  }
  return undefined;
}
