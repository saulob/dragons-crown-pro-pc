// A player's shared trophy collection (docs/ONLINE.md, Trophies): the set's trophy ids as a 128-bit mask in 32 hex digits,
// the grades the client knows and when each trophy was earned. What the client reports; never proof of clean play.
export const COLLECTION_FORMAT = 1;
export const MAX_TROPHIES = 128;
export const MASK_HEX = 32;
const HEX = /^[0-9a-f]{32}$/;

class Refused extends Error {
  constructor(detail) {
    super(detail);
    this.code = 'bad_request';
  }
}

export function maskIds(mask) {
  const ids = [];
  for (let digit = 0; digit < MASK_HEX; digit++) {
    const nibble = parseInt(mask[MASK_HEX - 1 - digit], 16);
    for (let bit = 0; bit < 4; bit++) if (nibble & (1 << bit)) ids.push(digit * 4 + bit);
  }
  return ids;
}

export function idsMask(ids) {
  const digits = new Array(MASK_HEX).fill(0);
  for (const id of ids) digits[MASK_HEX - 1 - (id >> 2)] |= 1 << (id & 3);
  return digits.map((d) => d.toString(16)).join('');
}

export function unionMask(a, b) {
  return idsMask([...new Set([...maskIds(a), ...maskIds(b)])]);
}

// One `leaderboards.collection` body, checked field by field.
export function readCollection(msg) {
  if (msg.format !== COLLECTION_FORMAT) throw new Refused('format');
  if (!Number.isInteger(msg.total) || msg.total < 1 || msg.total > MAX_TROPHIES) throw new Refused('total');
  if (typeof msg.mask !== 'string' || !HEX.test(msg.mask)) throw new Refused('mask');
  const ids = maskIds(msg.mask);
  if (ids.some((id) => id >= msg.total)) throw new Refused('trophy');
  const pairs = (list, check) => {
    if (list === undefined) return [];
    if (!Array.isArray(list) || list.length > MAX_TROPHIES) throw new Refused('list');
    return list.map((p) => {
      if (!Array.isArray(p) || p.length !== 2 || !Number.isInteger(p[0]) || p[0] < 0 || p[0] >= msg.total || !check(p[1])) {
        throw new Refused('entry');
      }
      return p;
    });
  };
  const grades = pairs(msg.grades, (g) => Number.isInteger(g) && g >= 1 && g <= 4);
  const times = pairs(msg.times, (t) => Number.isSafeInteger(t) && t >= 0);
  if (msg.integrity !== undefined && msg.integrity !== null && !(Number.isInteger(msg.integrity) && msg.integrity >= 0
    && msg.integrity <= 3)) throw new Refused('integrity');
  return { total: msg.total, mask: idsMask(ids), ids, grades, times: times.filter(([id]) => ids.includes(id)),
    integrity: Number.isInteger(msg.integrity) ? msg.integrity : null };
}
