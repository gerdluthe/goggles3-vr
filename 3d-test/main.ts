declare const VERSION: string;
import { device as contract } from "#core/contract.ts";
import { DepthQuiz, Field, drawEyes } from "./scenes.ts";
import { FPS, H, W, openGoggles, start, type Pipe, type Pose, type Session } from "./stream.ts";

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
const canvas = new OffscreenCanvas(W, H), ctx = canvas.getContext("2d", { alpha: false })!;
const view = $<HTMLCanvasElement>("view").getContext("2d")!;
const lines: string[] = [];
const log = (s: string) => {
  lines.push(`${new Date().toLocaleTimeString("de-DE")}  ${s}`);
  $("log").textContent = lines.slice(-300).join("\n"); $("log").scrollTop = 1e9;
};
const state = (s: string, kind = "") => { $("state").textContent = s; $("state").className = kind; };

let scene = 1, dist = 4, swap = false, flat = false, session: Session | null = null, busy = false;
let pose: Pose = { yaw: 0, pitch: 0, roll: 0 };
const quiz = new DepthQuiz();
let field: Field | null = null;
try { field = new Field(); } catch (e) { log("3D-Szene nicht verfügbar: " + (e as Error).message); }

function sync() {
  for (const b of document.querySelectorAll<HTMLButtonElement>("[data-scene]")) b.setAttribute("aria-pressed", String(+b.dataset.scene! === scene));
  for (const b of document.querySelectorAll<HTMLButtonElement>("[data-dist]")) b.setAttribute("aria-pressed", String(+b.dataset.dist! === dist));
  $("flat").setAttribute("aria-pressed", String(flat)); $("swap").setAttribute("aria-pressed", String(swap));
  $("dists").hidden = scene !== 3; $("quiz").hidden = scene !== 2;
  for (const i of [1, 2, 3]) $("help" + i).hidden = scene !== i;
  $<HTMLButtonElement>("go").disabled = busy || !!session; $<HTMLButtonElement>("dry").disabled = busy || !!session;
  $<HTMLButtonElement>("stop").disabled = !session;
}
function answer(i: number) { quiz.answer(i); if (quiz.done) log(`Tiefentest: ${quiz.right} von ${quiz.levels.length} richtig${flat ? " (3D aus)" : ""}`); }
function toggle(what: "flat" | "swap") { if (what === "flat") flat = !flat; else { swap = !swap; log("Augen " + (swap ? "getauscht" : "normal")); } sync(); }

let next = 0;
function tick(t: number) {
  requestAnimationFrame(tick);
  if (t < next - 1) return;
  next = Math.max(next + 1000 / FPS, t);
  if (scene === 1) drawEyes(ctx, swap);
  else if (scene === 2) quiz.draw(ctx, swap, flat);
  else if (field) field.draw(ctx, t / 1000, pose, dist, swap, flat);
  session?.frame(canvas);
  view.drawImage(canvas, 0, 0, view.canvas.width, view.canvas.height);
}

async function run(open: (() => Promise<Pipe>) | null) {
  if (busy || session) return;
  busy = true; sync();
  try {
    state("Verbinde …");
    session = await start(open, {
      log, pose: (p) => { pose = p; },
      stats: (s) => { $("stats").textContent = `${s.fps.toFixed(0)} Bilder/s · ${s.mbps.toFixed(1)} Mbit/s` + (open ? ` · Verzögerung ${s.delay === null ? "?" : s.delay.toFixed(0) + " ms"} · angezeigt ${s.shown} · verworfen ${s.dropped}` : ""); },
      stopped: (why) => { log("Ende: " + why); session = null; pose = { yaw: 0, pitch: 0, roll: 0 }; state(why === "beendet" ? "Beendet" : why, why === "beendet" ? "" : "bad"); sync(); },
    });
    state(open ? "Läuft: Brille aufsetzen" : "Encoder läuft, nichts wird gesendet", "good");
  } catch (e) {
    log("Fehler: " + (e as Error).message); state((e as Error).message, "bad");
  }
  busy = false; sync();
}

$("go").onclick = async () => {
  if (!navigator.usb) return state("Kein USB-Zugriff: bitte Chrome oder Edge am PC verwenden.", "bad");
  let dev: USBDevice;
  try { dev = await navigator.usb.requestDevice({ filters: [{ vendorId: contract.usb.vid }] }); } catch { return state("Keine Brille ausgewählt."); }
  await run(async () => {
    if (!dev.opened) await dev.open();
    if (!dev.configuration) await dev.selectConfiguration(1);
    try { return await openGoggles(dev, log); } catch (e) {
      const m = (e as Error).message;
      throw new Error(/claim|in use|access|busy/i.test(m) ? `Die Brille ist belegt. tinkerglass-App in allen Tabs schließen. (${m})` : m);
    }
  });
};
$("dry").onclick = () => run(null);
$("stop").onclick = () => session?.stop();
$("center").onclick = () => session?.recenter();
$("copy").onclick = async () => {
  const s = [navigator.userAgent, $("state").textContent, $("stats").textContent, ...lines].join("\n");
  try { await navigator.clipboard.writeText(s); state("Protokoll kopiert"); } catch { getSelection()?.selectAllChildren($("log")); }
};
$("flat").onclick = () => toggle("flat"); $("swap").onclick = () => toggle("swap");
for (const b of document.querySelectorAll<HTMLButtonElement>("[data-scene]")) b.onclick = () => { scene = +b.dataset.scene!; sync(); };
for (const b of document.querySelectorAll<HTMLButtonElement>("[data-dist]")) b.onclick = () => { dist = +b.dataset.dist!; sync(); };
for (const b of document.querySelectorAll<HTMLButtonElement>("[data-answer]")) b.onclick = () => answer(+b.dataset.answer!);
$("again").onclick = () => quiz.reset();
addEventListener("keydown", (e) => {
  if (e.ctrlKey || e.altKey || e.metaKey) return;
  const k = e.key.toLowerCase(), move = { arrowleft: -1, arrowright: 1 }[k];
  if (move) { scene = (scene + move + 2) % 3 + 1; sync(); }
  else if (k === "m") toggle("flat"); else if (k === "s") toggle("swap"); else if (k === "c") session?.recenter();
  else if (k === "r") quiz.reset(); else if (scene === 2 && /^[1-4]$/.test(k)) answer(+k - 1);
  else if (scene === 3 && (k === "+" || k === "-")) { const d = [3, 4, 8, 15]; dist = d[Math.min(3, Math.max(0, d.indexOf(dist) + (k === "+" ? 1 : -1)))]; sync(); }
  else return;
  e.preventDefault();
});
document.addEventListener("visibilitychange", () => { if (document.hidden && session) log("Achtung: Tab verdeckt, das Bild steht"); });
addEventListener("pagehide", () => { void session?.stop(); });
// for the automatic test: a pipe of its own instead of USB
(window as unknown as { test: unknown }).test = { run, quiz };
log("3D-Test " + VERSION); sync(); requestAnimationFrame(tick);
