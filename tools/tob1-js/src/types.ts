// Types for the build JSON inside a TOB1 code, from TorchOfBuilding's build-format.md (0.10.x, 2026-12-03).
// Every field is optional and every object accepts unknown fields: readers should ignore fields they do not know,
// and writers should keep them (build-format.md §14).

/** Any JSON object, with fields this file does not know. */
export interface Open {
  [key: string]: unknown;
}

// ---------- Traits (§4) ----------

export interface TraitNode extends Open {
  name: string;
  /** Effective trait level, looked up exactly in the trait's table. */
  level: number;
}

export interface Traits extends Open {
  /** Trait tree slug, from tlidb, e.g. "Licorice_Note". */
  tree?: string;
  /** Traits picked at levels 45, 60, 75 (Origin, Discipline, Progress); "" for none. */
  picks?: string[];
  /** Second trait at the same level; only Creative Genius (Escapist). */
  picks_b?: string[];
  /** What the engine reads: base, picks_b, picks, extra. Rewritten from `picks` by the app on open. */
  nodes?: TraitNode[];
}

// ---------- Skills (§5) ----------

export interface Support extends Open {
  name: string;
  level?: number;
  /** Noble/Magnificent: "2", "1" or "0" ("0" the best). */
  tier?: string;
  /** Noble/Magnificent: 1-5; required for the entry to count as one. */
  stars?: number;
  values?: number[];
  /** Noble/Magnificent: the rolled text, read by the engine. */
  lines?: string[];
  /** Activation Medium: one tier per line group, "3" to "0". */
  line_tiers?: string[];
  /** Activation Medium: "cooldown" (default) or "duration". */
  bonus?: "cooldown" | "duration" | (string & {});
}

export interface Skill extends Open {
  name: string;
  /** Gem level before "+X Skill Level"; default 20, the app allows 1-21 (granted skills may be higher). */
  level?: number;
  fixed_level?: boolean;
  /** Passives. */
  enabled?: boolean;
  /** The item that grants the skill. */
  granted_by?: string;
  /** Synthetic Troop Modules: affix names. */
  module_affixes?: string[];
  /** 5 slots; null is empty. */
  supports?: (Support | null)[];
}

export interface Skills extends Open {
  /** Name of the skill whose DPS is shown. */
  main?: string;
  /** 5 slots; null is empty. */
  active?: (Skill | null)[];
  /** 4 slots; null is empty. */
  passive?: (Skill | null)[];
}

// ---------- Gear (§6) ----------

export type GearSlot =
  | "Helmet"
  | "Chest"
  | "Gloves"
  | "Boots"
  | "Belt"
  | "Amulet"
  | "Ring 1"
  | "Ring 2"
  | "Main Hand"
  | "Off Hand";

export interface CraftAffix extends Open {
  family: string;
  tier?: string;
  upgrade?: unknown;
  values?: number[];
}

export interface Craft extends Open {
  kind?: string;
  base?: string;
  type?: string;
  ilvl?: number;
  corrosion?: unknown;
  base_affixes?: unknown;
  prefixes?: CraftAffix[];
  suffixes?: CraftAffix[];
  blending?: unknown;
  tower?: unknown;
  organ?: unknown;
  /** Legendaries (`kind: "legendary"`). */
  legendary?: { name?: string; lines?: string[]; choices?: unknown } & Open;
}

export interface Item extends Open {
  id: number;
  /**
   * In `items`, the worn position (`GearSlot`). In `inventory`, a category label: worn rings carry a bare "Ring",
   * so do not validate it against `GearSlot`.
   */
  slot: GearSlot | (string & {});
  /** The legendary's name or the base item's name. */
  name: string;
  /** Every modifier on the item, as in-game English lines. The engine reads these. */
  lines: string[];
  type?: string;
  energy?: unknown;
  /** Crafter data; the engine never reads it. */
  craft?: Craft;
}

// ---------- Talents and prisms (§7) ----------

export interface Prism extends Open {
  /** [column, row] */
  slot?: [number, number];
  /** "CxR" */
  area?: string;
  lines?: string[];
  slot2?: string;
  slot3?: string;
  core_add?: unknown;
  core_replace?: unknown;
  name?: string;
  /** 0-4 on memories, but a string such as "legendary" here. */
  rarity?: number | string;
}

export interface TalentPage extends Open {
  /** Board slug from talent_boards.json; "" for an empty page. */
  board: string;
  core?: string[];
  /** [column, row, points]: columns 0-6, rows 0-4. */
  nodes?: [number, number, number][];
  /** "main", "sub", "advanced", "advanced"; only a label. */
  slot?: string;
  prism?: Prism;
  /** An Inverse Image placed on the page. */
  inverse?: unknown;
}

// ---------- Pactspirits (§8) ----------

export interface Fate extends Open {
  name: string;
  values?: number[];
}

export interface Pactspirit extends Open {
  /** Required, or the editor skips the entry. */
  kind: "pact";
  name: string;
  /** 1-6 */
  level?: number;
  /** Chain steps that are on, 0-10. */
  active?: number;
  /** "0"-"5" inner (Micro) nodes, "6"-"8" middle (Medium) nodes. */
  fates?: Record<string, Fate>;
  undetermined?: { variant?: string; slots?: (Fate | null)[] } & Open;
  /** What the engine reads. Always write it. */
  lines?: string[];
}

// ---------- Divinity slates (§9) ----------

export interface Slate extends Open {
  kind?: "god" | "legendary" | "sparks" | "netherking" | (string & {});
  /** L, T, Box, S, 1x1, or a named shape; "Nether King" for kind netherking. */
  shape?: string;
  /** [column, row], top-left of the bounding box after flip and rotation; the Source for Nether King. Absent: in the inventory. */
  cell?: [number, number];
  /** Quarter turns clockwise, mod 4. */
  rotation?: number;
  /** Left-right mirror, applied before rotation. */
  flip?: boolean;
  god?: string;
  /** Legendary slates. */
  name?: string;
  mods?: unknown;
  fixed?: string[];
  branded?: string[];
  lines?: string[];
  /** Sparks: "Up", "Down", "Left", "Right", "All", "RiftLeft", "RiftRight", "Residence". */
  side?: string;
  /** Nether King: Judgment, Contamination or Banishment. */
  divinity?: "Judgment" | "Contamination" | "Banishment" | (string & {});
  /** Nether King, Banishment only. */
  effect?: string;
  core_talents?: unknown;
  core_count?: number;
  /** Worked out by the app: lines after board effects, preferred by the engine. */
  effective_lines?: string[];
  status?: unknown;
  inactive_lines?: string[];
  core_talent_effect?: unknown;
  unsettled?: boolean;
  uid?: number;
}

// ---------- Hero Memories (§10) ----------

export interface MemoryAffix extends Open {
  family: string;
  tier?: string;
  values?: number[];
}

export interface HeroMemory extends Open {
  /** "Origin", "Discipline", "Progress"; "Base" for a revival. Absent in `memory_inventory`. */
  slot?: "Origin" | "Discipline" | "Progress" | "Base" | (string & {});
  id?: number;
  name?: string;
  /** What the engine reads. Always write it. */
  lines?: string[];
  /** Trait level of a custom memory (no `memory`), 1-5. */
  trait_level_bonus?: number;
  memory?: {
    /** 0-4: Normal, Magic, Rare, Epic, Ultimate. */
    rarity?: number;
    level?: number;
    base?: number;
    fixed?: MemoryAffix[];
    random?: MemoryAffix[];
  } & Open;
  revival?: { text?: string; values?: number[] } & Open;
}

// ---------- Follower (§11) and config (§12) ----------

export interface FollowerSkill extends Open {
  name: string;
  supports?: unknown[];
}

export interface Follower extends Open {
  name?: string;
  innate?: FollowerSkill;
  skills?: FollowerSkill[];
  letter?: unknown;
  custom_lines?: string[];
  player_lines?: string[];
  ailments?: unknown;
  max_spell_burst?: number;
}

export interface Config extends Open {
  enemy?: {
    /** Default 30. */
    resistance?: number;
    /** Default 50. */
    armor_physical?: number;
    /** Default 30. */
    armor_non_physical?: number;
  } & Open;
  /** Lowercase condition names. */
  flags?: string[];
  flags_off?: string[];
  vars?: Record<string, number>;
}

// ---------- Loadouts (§13) ----------

export interface Loadout extends Open {
  name: string;
  /** A full copy of this loadout's own fields; absent on the active loadout. */
  parts?: Partial<Build>;
}

export interface Loadouts extends Open {
  /** Index of the active loadout, whose fields are the top-level ones. */
  active: number;
  list: Loadout[];
}

// ---------- The build (§3) ----------

/** A TorchOfBuilding build file, as carried by a TOB1 code. Unknown fields are allowed and should be kept. */
export interface Build extends Open {
  /** 1 in new builds; nothing checks it yet. */
  schema?: number;
  /** 1-100 */
  character_level?: number;
  /** "Title|Name", e.g. "Scent Weaver|Sage". */
  hero?: string;
  traits?: Traits;
  skills?: Skills;
  /** Worn gear: what the engine reads. */
  items?: Item[];
  /** Every item; with `equipped`, wins over `items` in the app. */
  inventory?: Item[];
  /** Worn slot -> inventory item id (0 for none). */
  equipped?: Partial<Record<GearSlot, number>> & Open;
  /** Always 4 pages, in role order. */
  talents?: TalentPage[];
  /** 3 entries. */
  pactspirits?: (Pactspirit | null)[];
  slates?: Slate[];
  /** Where each slate lies in this loadout; no published schema yet. */
  slate_board?: unknown;
  hero_memories?: HeroMemory[];
  memory_inventory?: HeroMemory[];
  memory_equipped?: Record<string, number>;
  prism_inventory?: Prism[];
  inverse_inventory?: unknown[];
  follower?: Follower;
  config?: Config;
  /** Free modifier lines on the character. */
  extra_lines?: string[];
  loadouts?: Loadouts;
  dummy_tests?: unknown[];
  /** Only in codes TorchOfBuilding makes (0.11.2 on): its DPS for each loadout then. */
  reported?: Reported;
  _comment?: string;
}

/** What TorchOfBuilding showed for a shared build when the code was made (docs/share-code-format.md). */
export interface Reported extends Open {
  /** The app version, e.g. "0.11.2-alpha". */
  app?: string;
  /** Index in `loadouts` of the loadout open then: the build's top-level fields. */
  active?: number;
  loadouts?: ReportedLoadout[];
}

export interface ReportedLoadout extends Open {
  name?: string;
  main_skill?: string;
  /** Full DPS: the main skill plus the skills ticked "Full DPS". Absent when there is no main skill or it failed. */
  dps?: number;
  /** The main skill alone. */
  main_skill_dps?: number;
  /** A stat summary (docs/share-code-format.md); absent with the numbers above. */
  summary?: ReportedSummary;
}

/** Percentages are 0-100. */
export interface ReportedSummary extends Open {
  character?: {
    level?: number;
    strength?: number;
    dexterity?: number;
    intelligence?: number;
    /** Movement Speed increase, %. */
    movement_speed?: number;
  };
  defence?: {
    life?: number;
    unsealed_life?: number;
    mana?: number;
    unsealed_mana?: number;
    energy_shield?: number;
    armor?: number;
    armor_reduction?: number;
    evasion?: number;
    evade_chance?: number;
    avoid_chance?: number;
    attack_block?: number;
    spell_block?: number;
    block_ratio?: number;
    resistances?: Partial<Record<"fire" | "cold" | "lightning" | "erosion", { value: number; total: number; max: number }>>;
    ehp_pool?: number;
    max_hit?: Partial<Record<"physical" | "fire" | "cold" | "lightning" | "erosion", number>>;
  };
  recovery?: {
    life_regen?: number;
    life_regain?: number;
    energy_shield_regain?: number;
  };
  offence?: {
    uses_per_second?: number;
    average_hit?: number;
    crit_chance?: number;
    crit_damage?: number;
  };
  /** The main skill and each skill ticked "Full DPS". */
  skills?: { name: string; dps: number; main: boolean }[];
}
