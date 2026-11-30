// A player's characters and Gold Held as the launcher or the game reads them from the save (docs/ONLINE.md, Characters):
// the game's own character identity hashed by the client, name, class, level, difficulty and each character's integrity
// flags. A snapshot of the client's saves, never proof of clean play.
import { CLASS_IDS } from './boss_telemetry.js';
import { DIFFICULTIES } from './difficulty.js';

export const SNAPSHOT_FORMAT = 2;
export const MAX_CHARACTERS = 64;
export const MAX_GOLD = 99_999_999;
export const MAX_LEVEL = 255;
export const NAME_CHARS = 16;
const ID = /^[0-9a-f]{32}$/;
export const LINEAGE_ID = /^l[0-9a-f]{32}$/;

class Refused extends Error {
  constructor(detail) {
    super(detail);
    this.code = 'bad_request';
  }
}

// 0..3 as the character integrity flags; anything absent or null is unknown, which is never clean.
function readIntegrity(value) {
  if (value === undefined || value === null) return null;
  if (!Number.isInteger(value) || value < 0 || value > 3) throw new Refused('integrity');
  return value;
}

function readCharacter(raw, format) {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) throw new Refused('character');
  if (typeof raw.id !== 'string' || !(format === SNAPSHOT_FORMAT ? LINEAGE_ID : ID).test(raw.id)) throw new Refused('id');
  const klass = CLASS_IDS.indexOf(raw.class);
  if (klass < 0) throw new Refused('class');
  if (!Number.isInteger(raw.level) || raw.level < 1 || raw.level > MAX_LEVEL) throw new Refused('level');
  const difficulty = raw.difficulty === undefined || raw.difficulty === null ? -1 : DIFFICULTIES.indexOf(raw.difficulty);
  if (raw.difficulty !== undefined && raw.difficulty !== null && difficulty < 0) throw new Refused('difficulty');
  if (typeof raw.name !== 'string') throw new Refused('name');
  const name = raw.name.replace(/[\u0000-\u001f\u007f]/g, '').trim();
  if (!name || Array.from(name).length > NAME_CHARS) throw new Refused('name');
  return { id: raw.id, name, class: klass, level: raw.level, difficulty, integrity: readIntegrity(raw.integrity) };
}

export function readSnapshot(msg) {
  if (msg.format !== 1 && msg.format !== SNAPSHOT_FORMAT) throw new Refused('format');
  if (!Array.isArray(msg.characters) || msg.characters.length > MAX_CHARACTERS) throw new Refused('characters');
  const byId = new Map();
  for (const c of msg.characters.map((raw) => readCharacter(raw, msg.format))) {
    const old = byId.get(c.id);
    if (!old) {
      byId.set(c.id, c);
      continue;
    }
    if (old.class !== c.class) throw new Refused('character');
    const flags = (old.integrity ?? 0) | (c.integrity ?? 0);
    const integrity = flags || (old.integrity === null || c.integrity === null ? null : 0);
    byId.set(c.id, { ...(c.level > old.level ? c : old), integrity });
  }
  let gold = null;
  if (msg.gold !== undefined && msg.gold !== null) {
    if (typeof msg.gold !== 'object' || Array.isArray(msg.gold)) throw new Refused('gold');
    if (!Number.isInteger(msg.gold.amount) || msg.gold.amount < 0 || msg.gold.amount > MAX_GOLD) throw new Refused('gold');
    gold = { amount: msg.gold.amount, integrity: readIntegrity(msg.gold.integrity) };
  }
  return { format: msg.format, characters: [...byId.values()], gold };
}
