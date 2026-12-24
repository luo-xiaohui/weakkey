// Version 3.1.1 refuses a whole history when it meets a mode it does not know. Affix rounds are therefore
// stored as custom text, which every version keeps out of the weak-key model, with a mark that brings the
// mode back. src/storage/stored_mode.hpp writes the same rows.
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);

export function toStored(session) {
  if (session.mode !== 'affix') return session;
  return { ...session, mode: 'custom', legacy: { ...(isObject(session.legacy) && session.legacy), weakkey: { mode: 'affix' } } };
}

export function fromStored(session) {
  if (session?.mode !== 'custom' || session.legacy?.weakkey?.mode !== 'affix') return session;
  const { legacy: { weakkey, ...others }, ...rest } = session;
  return { ...rest, mode: 'affix', ...(Object.keys(others).length && { legacy: others }) };
}
