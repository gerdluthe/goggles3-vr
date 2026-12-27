// The window speaks German and English; the browser's language decides until the user does.
export type Text = string | readonly [de: string, en: string];
const KEY = "lang";
const saved = (() => { try { return localStorage.getItem(KEY); } catch { return null; } })();
let lang: 0 | 1 = saved ? (saved === "en" ? 1 : 0) : navigator.language.toLowerCase().startsWith("de") ? 0 : 1;
export const isEnglish = () => lang === 1;
export const t = (x: Text) => (typeof x === "string" ? x : x[lang]);
export function setLanguage(english: boolean) { lang = english ? 1 : 0; try { localStorage.setItem(KEY, english ? "en" : "de"); } catch { /* not kept */ } }
/** An error whose message can still be shown in the other language. */
export class Fail extends Error { constructor(readonly text: Text) { super(t(text)); } }
export const textOf = (e: unknown): Text => (e instanceof Fail ? e.text : (e as Error).message);
