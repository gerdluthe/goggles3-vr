declare const VERSION: string;
import { device as contract } from "#core/contract.ts";
import { H, W, openGoggles, start, type Pipe, type Session } from "./stream.ts";

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
const lines: string[] = [];
const log = (s: string) => { lines.push(`${new Date().toLocaleTimeString("de-DE")}  ${s}`); if (lines.length > 300) lines.shift(); $("log").textContent = lines.join("\n"); $("log").scrollTop = 1e9; };
const set = (id: string, s: string, kind = "") => { $(id).textContent = s; $(id).className = kind; };

let ws: WebSocket | null = null, session: Session | null = null, busy = false, wantStop = false, got = 0, shownAt = 0, hadDriver = false;
const view = $<HTMLCanvasElement>("view").getContext("2d")!;
const say = (type: number, ...v: number[]) => {
  if (ws?.readyState !== WebSocket.OPEN) return;
  const b = new DataView(new ArrayBuffer(1 + 8 * v.length));
  b.setUint8(0, type); v.forEach((x, i) => b.setFloat64(1 + 8 * i, x, true)); ws.send(b.buffer);
};
function sync() {
  $<HTMLButtonElement>("go").hidden = !!session || busy; $<HTMLButtonElement>("stop").hidden = !session;
  $("center").hidden = !session;
}

// ---- SteamVR's side
function connect() {
  ws = new WebSocket(`ws://${location.host}/stream`);
  ws.binaryType = "arraybuffer";
  ws.onopen = () => { hadDriver = true; set("steam", "verbunden, warte auf Bilder"); log("SteamVR-Treiber verbunden"); if (!session && !wantStop) void auto(); };
  ws.onmessage = (e) => {
    if (typeof e.data === "string") {
      const m = JSON.parse(e.data) as { prediction: number; adapter: string };
      $<HTMLInputElement>("pred").value = String(m.prediction); $("predv").textContent = m.prediction + " ms"; log("Grafikkarte: " + m.adapter); return;
    }
    const d = e.data as ArrayBuffer, h = new DataView(d);
    if (d.byteLength !== 16 + W * H * 3 / 2 || h.getUint32(0, false) !== 0x47335646) return say(2);
    if (!got++) { set("steam", "liefert Bilder", "good"); log("Erstes Bild von SteamVR"); }
    const nv12 = new Uint8Array(d, 16);
    if (!document.hidden && performance.now() - shownAt > 250) {
      shownAt = performance.now();
      const f = new VideoFrame(nv12, { format: "NV12", codedWidth: W, codedHeight: H, timestamp: 0, colorSpace: { primaries: "bt709", transfer: "bt709", matrix: "bt709", fullRange: false } });
      view.drawImage(f, 0, 0, view.canvas.width, view.canvas.height); f.close();
    }
    if (!session || !session.frame(nv12)) say(2);          // the driver sends the next picture after this
  };
  ws.onclose = async () => {
    ws = null; got = 0;
    if (hadDriver) { hadDriver = false; log("SteamVR beendet"); set("steam", "nicht gestartet"); await session?.stop("SteamVR beendet"); setTimeout(() => { if (!ws) window.close(); }, 1500); }
    setTimeout(connect, 2000);
  };
}

// ---- the goggles' side
async function run(open: () => Promise<Pipe>) {
  if (busy || session) return;
  busy = true; wantStop = false; sync(); set("gog", "verbinde …");
  try {
    session = await start(open, {
      log, pose: (p) => say(1, p.yaw, p.pitch, p.roll, p.deviceUs), taken: () => say(2),
      stats: (s) => { $("stats").textContent = `${s.fps.toFixed(0)} Bilder/s · ${s.mbps.toFixed(0)} Mbit/s · Senden bis Anzeige ${s.delay === null ? "?" : s.delay.toFixed(0) + " ms"} · verworfen ${s.dropped}`; },
      stopped: (why) => { log("Brille: " + why); session = null; $("stats").textContent = ""; set("gog", why, why === "beendet" || why === "SteamVR beendet" ? "" : "bad"); sync(); },
    });
    set("gog", "läuft in 3D", "good");
  } catch (e) { log("Fehler: " + (e as Error).message); set("gog", (e as Error).message, "bad"); }
  busy = false; sync();
}
const use = (dev: USBDevice) => run(async () => {
  try { return await openGoggles(dev, log); } catch (e) {
    const m = (e as Error).message;
    throw new Error(/claim|in use|busy|access/i.test(m) ? `Die Brille ist belegt. tinkerglass-App und 3D-Test schließen. (${m})` : m);
  }
});
const known = async () => (await navigator.usb.getDevices()).find((d) => d.vendorId === contract.usb.vid);
async function auto() {
  const d = navigator.usb && await known();
  if (d) await use(d); else set("gog", "Bitte einmal „Brille verbinden“ klicken");
}
$("go").onclick = async () => {
  if (!navigator.usb) return set("gog", "Kein USB-Zugriff: bitte Chrome oder Edge verwenden.", "bad");
  let d = await known();
  if (!d) try { d = await navigator.usb.requestDevice({ filters: [{ vendorId: contract.usb.vid }] }); } catch { return set("gog", "keine Brille ausgewählt"); }
  await use(d);
};
$("stop").onclick = () => { wantStop = true; void session?.stop(); };
$("center").onclick = () => session?.recenter();
$("pred").oninput = () => { const v = +$<HTMLInputElement>("pred").value; $("predv").textContent = v + " ms"; say(3, v); };
$("copy").onclick = async () => {
  const s = [navigator.userAgent, "SteamVR: " + $("steam").textContent, "Brille: " + $("gog").textContent, $("stats").textContent, ...lines].join("\n");
  try { await navigator.clipboard.writeText(s); set("copied", "kopiert"); } catch { getSelection()?.selectAllChildren($("log")); }
};
navigator.usb?.addEventListener("connect", (e) => { if (e.device.vendorId === contract.usb.vid && ws && !wantStop) setTimeout(() => { if (!session) void auto(); }, 1500); });
addEventListener("pagehide", () => { void session?.stop(); });
(window as unknown as { test: unknown }).test = { run };
log("Goggles 3 VR " + VERSION); sync(); connect();
