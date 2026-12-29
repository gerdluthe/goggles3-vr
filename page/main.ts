declare const VERSION: string;
import { device as contract } from "#core/contract.ts";
import { Fail, isEnglish, setLanguage, t, textOf, type Text } from "./i18n.ts";
import { openGoggles, picture, start, type Format, type Pipe, type Session, type Stats } from "./stream.ts";

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
const lines: string[] = [];
const log = (s: Text) => { lines.push(`${new Date().toLocaleTimeString("de-DE")}  ${t(s)}`); if (lines.length > 300) lines.shift(); $("log").textContent = lines.join("\n"); $("log").scrollTop = 1e9; };
const shown: Record<string, Text> = {};                  // kept in both languages
const set = (id: string, s: Text, kind = "") => { shown[id] = s; $(id).textContent = t(s); $(id).className = kind; };
const ENDED: Text = ["SteamVR beendet", "SteamVR closed"], OFF: Text = ["nicht gestartet", "not running"], SWITCH: Text = ["Bild wird umgestellt …", "changing the picture …"];

// ---- the picture: the driver keeps mode, zoom and sharpness, this browser the quality
const FORMATS: Format[] = [{ w: 2560, h: 720, fps: 60, flat: false }, { w: 1920, h: 1080, fps: 60, flat: true }, { w: 1920, h: 1080, fps: 100, flat: true }];
const HELP_MODE: Text[] = [
  ["Echtes 3D. Die Brille kann das nur mit 1280 × 720 pro Auge.", "Real 3D. The goggles can only do that with 1280 × 720 per eye."],
  ["Volle Auflösung der Brille, beide Augen sehen dasselbe Bild. Gut für Helis ab etwa 10 m Abstand.", "The full resolution of the goggles; both eyes see the same picture. Good for helicopters from about 10 m away."],
  ["Wie „Scharf“, dazu 100 statt 60 Bilder pro Sekunde. Braucht mehr Leistung vom PC.", "Like “Sharp”, with 100 instead of 60 frames per second. Needs more power from the PC."],
];
let mode = 0, steamRate = 60, fineNow = true;
const quality = () => { try { const v = Number(localStorage.getItem("mbps")); if (v >= 10 && v <= 80) return v; } catch { /* not kept */ } return 25; };

let ws: WebSocket | null = null, session: Session | null = null, busy = false, wantStop = false, got = 0, shownAt = 0, hadDriver = false, hadGoggles = false;
const view = $<HTMLCanvasElement>("view").getContext("2d")!;
const say = (type: number, ...v: number[]) => {
  if (ws?.readyState !== WebSocket.OPEN) return;
  const b = new DataView(new ArrayBuffer(1 + 8 * v.length));
  b.setUint8(0, type); v.forEach((x, i) => b.setFloat64(1 + 8 * i, x, true)); ws.send(b.buffer);
};
function sync() {
  $<HTMLButtonElement>("go").hidden = !!session || busy; $<HTMLButtonElement>("stop").hidden = !session;
  $<HTMLFieldSetElement>("mode").disabled = !hadDriver || busy; for (const id of ["zoom", "sharp", "pred", "fine"]) $<HTMLInputElement>(id).disabled = !hadDriver;
  $("center").hidden = !session; $("menus").hidden = !hadDriver; if (session) hadGoggles = true;
}

// ---- SteamVR's side
function connect() {
  ws = new WebSocket(`ws://${location.host}/stream`);
  ws.binaryType = "arraybuffer";
  ws.onopen = () => { hadDriver = true; set("steam", ["verbunden, warte auf Bilder", "connected, waiting for pictures"]); log(["SteamVR-Treiber verbunden", "SteamVR driver connected"]); sync(); };
  ws.onmessage = (e) => {
    if (typeof e.data === "string") {
      const m = JSON.parse(e.data) as { note?: string; prediction: number; adapter: string; mode: number; zoom: number; rate: number; sharp: number; fine: number; fineNow: number };
      if (m.note) return log(m.note);
      $<HTMLInputElement>("pred").value = String(m.prediction); $<HTMLInputElement>("zoom").value = String(m.zoom); $<HTMLInputElement>("sharp").value = String(m.sharp); $<HTMLInputElement>("fine").checked = !!m.fine; fineNow = !!m.fineNow;
      mode = FORMATS[m.mode] ? m.mode : 0; steamRate = m.rate; labels(); log(["Grafikkarte: " + m.adapter, "Graphics card: " + m.adapter]);
      if (!wantStop) void auto();                          // now the mode is known
      return;
    }
    const d = e.data as ArrayBuffer, h = new DataView(d);
    const W = d.byteLength > 16 ? h.getUint16(8, true) : 0, H = W ? h.getUint16(10, true) : 0;
    if (!W || d.byteLength !== 16 + W * H * 3 / 2 || h.getUint32(0, false) !== 0x47335646) return say(2);
    if (!got++) { $("empty").hidden = true; set("steam", ["liefert Bilder", "delivers pictures"], "good"); log(["Erstes Bild von SteamVR", "First picture from SteamVR"]); }
    const nv12 = new Uint8Array(d, 16);
    if (!document.hidden && performance.now() - shownAt > 250) {
      shownAt = performance.now();
      const f = picture(nv12, 0, W, H), tall = Math.round(1280 * H / W);
      if (view.canvas.height !== tall) view.canvas.height = tall;
      view.drawImage(f, 0, 0, view.canvas.width, view.canvas.height); f.close();
    }
    if (!session || session.format.w !== W || !session.frame(nv12)) say(2);          // the driver sends the next picture after this
  };
  ws.onclose = async () => {
    ws = null; got = 0; $("empty").hidden = false; view.clearRect(0, 0, 1280, 720);
    if (hadDriver) { hadDriver = false; log(ENDED); set("steam", OFF); sync(); await session?.stop(ENDED); setTimeout(() => { if (!ws) window.close(); }, 1500); }
    setTimeout(connect, 2000);
  };
}

// ---- the goggles' side
const TRIES = 8, PAUSE = 2500;
const HELP: Text = ["Die Brille antwortet nicht. USB-Kabel an der Brille abziehen, 5 Sekunden warten und wieder anstecken. Hilft das nicht: Brille aus- und einschalten.",
  "The goggles do not answer. Unplug the USB cable at the goggles, wait 5 seconds and plug it in again. If that does not help, turn the goggles off and on."];
const sleep = (ms: number) => new Promise((ok) => setTimeout(ok, ms));
class Final extends Fail {}                              // trying again would not help

/** One attempt; true when the picture runs. */
async function run(open: () => Promise<Pipe>): Promise<Text | null> {
  let lost = false; const format = FORMATS[mode];
  try {
    const s = await start(open, format, quality() * 1e6, {
      log, pose: (p) => say(1, p.yaw, p.pitch, p.roll, p.deviceUs), taken: () => say(2),
      stats: (s) => { numbers = s; labels(); },
      stopped: (why) => {
        lost = true; log(["Brille: " + t(why), "Goggles: " + t(why)]); numbers = null; labels();
        const was = session; session = null; sync();
        if (!was) return;                                  // never ran: the caller has the error
        const meant = wantStop || why === ENDED || why === SWITCH;
        set("gog", meant ? why : ["Verbindung verloren, verbinde neu …", "connection lost, connecting again …"], meant ? "" : "bad");
        if (!meant) void auto();
      },
    });
    if (lost) return ["sofort wieder getrennt", "disconnected at once"];
    session = s; set("gog", format.flat ? ["läuft in Full HD", "running in Full HD"] : ["läuft in 3D", "running in 3D"], "good"); return null;
  } catch (e) {
    const m = textOf(e); log(["Fehler: " + t(m), "Error: " + t(m)]);
    if (e instanceof Final) throw e;
    return m;
  }
}
const known = async () => (await navigator.usb.getDevices()).find((d) => d.vendorId === contract.usb.vid);
/** Connect, again and again for a while: after a drop the goggles need a moment. */
async function connectGoggles() {
  if (busy || session) return;
  busy = true; wantStop = false; sync();
  let error: Text = "";
  try {
    for (let i = 1; i <= TRIES && !wantStop && ws; i++) {
      set("gog", i === 1 ? ["verbinde …", "connecting …"] : [`verbinde … (Versuch ${i} von ${TRIES})`, `connecting … (try ${i} of ${TRIES})`]);
      const dev = await known();                           // looked up anew: replugging makes a new one
      const r = dev ? await run(async () => {
        try { return await openGoggles(dev, log); } catch (e) {
          if (e instanceof Fail) throw e;
          const m = (e as Error).message;
          if (/control protocol/i.test(m)) throw new Final(m);
          if (/claim|in use|busy|access/i.test(m)) throw new Fail([`Die Brille ist belegt. tinkerglass-App und 3D-Test schließen. (${m})`, `The goggles are in use. Close the tinkerglass app and the 3D test. (${m})`]);
          throw e;
        }
      }) : ["Die Brille ist nicht angesteckt.", "The goggles are not plugged in."] as Text;
      if (r === null) { error = ""; return; }
      error = /did not answer|never completed|no tinkerglass link/.test(t(r)) ? HELP : r;
      if (i < TRIES) await sleep(PAUSE);
    }
  } catch (e) { error = textOf(e); } finally {
    busy = false; sync();
    if (error) set("gog", wantStop ? ["beendet", "stopped"] : error, wantStop ? "" : "bad");
  }
}
async function auto() {
  if (!navigator.usb || busy || session) return;
  if ((await navigator.usb.getDevices()).length || hadGoggles) await connectGoggles(); else set("gog", ["Bitte einmal „Brille verbinden“ klicken", "Please click “Connect goggles” once"]);
}
$("go").onclick = async () => {
  if (!navigator.usb) return set("gog", ["Kein USB-Zugriff: bitte Chrome oder Edge verwenden.", "No USB access: please use Chrome or Edge."], "bad");
  if (!await known()) try { await navigator.usb.requestDevice({ filters: [{ vendorId: contract.usb.vid }] }); } catch { return set("gog", ["keine Brille ausgewählt", "no goggles chosen"]); }
  hadGoggles = true;
  await connectGoggles();
};
$("stop").onclick = () => { wantStop = true; void session?.stop(); };
// 3 seconds to look at the entry again after the click
let countdown = 0;
$("select").onclick = async () => { if (countdown) return; for (countdown = 3; countdown; countdown--) { labels(); await sleep(1000); } labels(); say(4); };
$("menu").onclick = () => say(5);
$("center").onclick = () => session?.recenter();
const value = (id: string) => +$<HTMLInputElement>(id).value;
$("pred").oninput = () => { labels(); say(3, value("pred")); };
$("zoom").oninput = () => { labels(); say(7, value("zoom")); };
$("sharp").oninput = () => { labels(); say(8, value("sharp")); };
$("fine").onchange = () => { labels(); say(9, +$<HTMLInputElement>("fine").checked); };
$("rate").oninput = () => labels();
$("rate").onchange = () => { try { localStorage.setItem("mbps", String(value("rate"))); } catch { /* not kept */ } void session?.bitrate(value("rate") * 1e6); };
/** Asked in the page: the browser's own confirm() would stop the pictures, and the goggles give up after 5 s. */
const ask = () => new Promise<boolean>((ok) => {
  const d = $<HTMLDialogElement>("ask");
  d.returnValue = ""; d.onclose = () => ok(d.returnValue === "yes"); d.showModal();
});
/** Another picture size needs a new stream on the goggles. Leaving 3D the connection stays; on the way back the
 *  goggles' screens can stay black, so there everything is closed and given time, as when the program starts anew. */
const REST = 6;
$("mode").onchange = async () => {
  const next = Number(document.querySelector<HTMLInputElement>("[name=mode]:checked")!.value), old = session?.format;
  if (FORMATS[next].fps === 100 && !(await ask())) return labels();
  mode = next; back = !!old?.flat && !FORMATS[next].flat; say(6, mode); labels();
  const f = FORMATS[mode];
  if (!session || (session.format.w === f.w && session.format.fps === f.fps)) return;
  await session.stop(SWITCH, !back);
  if (back) {
    busy = true; sync();
    for (let i = REST; i && ws; i--) { set("gog", [`3D startet in ${i} s …`, `3D starts in ${i} s …`]); await sleep(1000); }
    // a fresh page with a fresh encoder; it connects by itself
    if (ws) { try { sessionStorage.setItem("back", "1"); } catch { /* no hint then */ } return location.reload(); }
    busy = false;
  }
  if (ws) await auto(); else sync();
};
let back = (() => { try { const b = sessionStorage.getItem("back"); sessionStorage.removeItem("back"); return !!b; } catch { return false; } })();                                          // 3D came after a flat mode
let numbers: Stats | null = null;
/** Everything on the page that depends on the language or on a value. */
function labels() {
  const s = numbers;
  $("stats").hidden = !s;
  if (s) [s.fps, s.mbps, s.delay, s.dropped].forEach((x, i) => { $("s" + (i + 1)).textContent = x === null ? "?" : x.toFixed(0); });
  for (const id of ["zoom", "sharp", "rate", "pred"]) { const e = $<HTMLInputElement>(id); e.style.setProperty("--p", (+e.value - +e.min) / (+e.max - +e.min) * 100 + "%"); }
  $("mode").setAttribute("aria-label", t(["Modus", "Mode"]));
  $("predv").textContent = value("pred") + " ms"; $("ratev").textContent = value("rate") + " Mbit/s"; $("sharpv").textContent = value("sharp") + " %";
  $("finenote").hidden = !hadDriver || $<HTMLInputElement>("fine").checked === fineNow; $("finenote").textContent = t(["Gilt, sobald du SteamVR und den Simulator neu gestartet hast.", "Takes effect once you have restarted SteamVR and the simulator."]);
  $("zoomv").textContent = (value("zoom") / 100).toFixed(2).replace(".", isEnglish() ? "." : ",") + " ×";
  document.querySelector<HTMLInputElement>(`[name=mode][value="${mode}"]`)!.checked = true; $("modehelp").textContent = t(HELP_MODE[mode]);
  const black: Text = ["Bleibt das Bild in der Brille schwarz? Dann SteamVR und den Simulator beenden und neu starten. Der Modus 3D bleibt gespeichert.", "Do the goggles stay black? Then close SteamVR and the simulator and start them again. The 3D mode is kept."];
  const note: Text = back && hadDriver ? black : !hadDriver || (mode === 2) === (steamRate === 100) ? "" : mode === 2
    ? ["Für 100 Hz bitte SteamVR und den Simulator einmal beenden und neu starten.", "For 100 Hz, close SteamVR and the simulator once and start them again."]
    : ["SteamVR läuft noch mit 100 Hz. Für ein gleichmäßiges Bild SteamVR und den Simulator einmal neu starten.", "SteamVR still runs at 100 Hz. For a smooth picture, restart SteamVR and the simulator once."];
  $("restart").textContent = t(note); $("restart").hidden = !note;
  $("select").textContent = t(countdown ? [`drückt in ${countdown} …`, `presses in ${countdown} …`] : ["Im Menü auswählen", "Select in menu"]);
  $("view").setAttribute("aria-label", t(["Vorschau des Brillenbilds", "Preview of the goggles' picture"]));
}
function language(english: boolean) {
  setLanguage(english);
  document.documentElement.lang = english ? "en" : "de";
  $("de").setAttribute("aria-pressed", String(!english)); $("en").setAttribute("aria-pressed", String(english));
  for (const e of document.querySelectorAll<HTMLElement>("[data-en]")) { e.dataset.de ??= e.innerHTML; e.innerHTML = english ? e.dataset.en! : e.dataset.de; }
  for (const id in shown) $(id).textContent = t(shown[id]);
  labels();
}
$("de").onclick = () => language(false); $("en").onclick = () => language(true);
$("copy").onclick = async () => {
  const s = [navigator.userAgent, "SteamVR: " + $("steam").textContent, "Goggles: " + $("gog").textContent, numbers ? `${numbers.fps.toFixed(0)} frames/s, ${numbers.mbps.toFixed(0)} Mbit/s, ${numbers.delay?.toFixed(0) ?? "?"} ms to the display, dropped ${numbers.dropped}` : "no stream", `mode ${mode}, SteamVR ${steamRate} Hz, zoom ${value("zoom")} %, sharpness ${value("sharp")} %, fine ${$<HTMLInputElement>("fine").checked} (now ${fineNow}), ${value("rate")} Mbit/s, prediction ${value("pred")} ms`, ...lines].join("\n");
  try { await navigator.clipboard.writeText(s); set("copied", ["kopiert", "copied"], "mute"); } catch { getSelection()?.selectAllChildren($("log")); }
};
navigator.usb?.addEventListener("connect", (e) => { if (e.device.vendorId === contract.usb.vid && ws && !wantStop) setTimeout(() => { if (!session) void auto(); }, 1500); });
addEventListener("pagehide", () => { void session?.stop(); });
log("Goggles 3 VR " + VERSION); $<HTMLInputElement>("rate").value = String(quality());
set("steam", OFF); set("gog", ["nicht verbunden", "not connected"]); language(isEnglish()); sync(); connect();
