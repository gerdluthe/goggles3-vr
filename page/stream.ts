// SteamVR's side-by-side picture to the goggles' PC Display bridge. After tinkerglass 0.5.0-dev's
// mods/pcdisplay/web/stream.ts (AGPL-3.0-or-later), with LAYOUT.SBS and the driver's
// NV12 pictures instead of a screen capture. 3D is 2560x720: the left half goes to the left display, the right half to
// the right. Flat is one picture of 1920x1080 for both: the goggles have no scaler, and their 3D mode ends at 720 lines.
import { Fail, textOf, t, type Text } from "./i18n.ts";
import { connectLink, Role, type ControlLink } from "#core/link.ts";
import { describe, pairName, refusal, select, type Candidate, type Want } from "#mods/pcdisplay/web/encoder.ts";
import { CAP, CODEC, CONFIGURE, CONTROL, EP_VERSION, LAYOUT, RecordReader, decode, encode, type Incoming } from "#mods/pcdisplay/web/wire.ts";

export interface Format { w: number; h: number; fps: number; flat: boolean }
const nowUs = () => Math.round(performance.now() * 1000);

export interface Pipe { send(b: Uint8Array): Promise<unknown>; recv(): Promise<Uint8Array>; close(keep: boolean): Promise<unknown> }
export interface Pose { yaw: number; pitch: number; roll: number; deviceUs: number }
export interface Stats { fps: number; mbps: number; delay: number | null; dropped: number; shown: number }
export interface Callbacks { log(s: Text): void; pose(p: Pose): void; stats(s: Stats): void; taken(): void; stopped(why: Text): void }
export interface Session { readonly format: Format; frame(nv12: Uint8Array): boolean; bitrate(bps: number): Promise<void>; recenter(): void; stop(why?: Text, keep?: boolean): Promise<void> }

export const picture = (nv12: Uint8Array, timestamp: number, W: number, H: number) => new VideoFrame(nv12, {
  format: "NV12", codedWidth: W, codedHeight: H, timestamp,
  colorSpace: { primaries: "bt709", transfer: "bt709", matrix: "bt709", fullRange: false },
});

async function openEncoder(c: Candidate, W: number, H: number, out: { chunk?: (c: EncodedVideoChunk) => void; error?: (e: Error) => void }) {
  let first: (() => void) | undefined, failed: ((e: Error) => void) | undefined;
  const enc = new VideoEncoder({
    output: (ch) => { if (first) { first(); first = undefined; } else out.chunk?.(ch); },
    error: (e) => { if (failed) failed(e); else out.error?.(e); },
  });
  try {
    await new Promise<void>((ok, fail) => {
      first = ok; failed = fail;
      setTimeout(() => fail(new Fail(["keine Ausgabe nach 3 s", "no output within 3 s"])), 3000);
      enc.configure(c.config);
      const f = picture(new Uint8Array(W * H * 3 / 2).fill(128), 0, W, H);
      enc.encode(f, { keyFrame: true });
      f.close();
    });
    failed = undefined;
    return enc;
  } catch (e) {
    failed = first = undefined;
    try { enc.close(); } catch { /* closed by the error */ }
    throw e;
  }
}

/** Start the bridge on the goggles and open its stream (control protocol 2, tinkerglass 0.5.0-dev).
 *  The goggles have two link interfaces. After a broken connection one of them can take a Hello
 *  and stay silent: then the other is tried. */
let kept: { dev: USBDevice; link: ControlLink } | null = null;      // between two picture modes: the connection stays, only the stream changes
export async function openGoggles(dev: USBDevice, log: (s: Text) => void): Promise<Pipe> {
  let link: ControlLink;
  const old = kept; kept = null;
  if (old && old.dev !== dev) await old.link.close().catch(() => {});
  try {
    link = old?.dev === dev ? old.link : await connectLink(dev, Role.WEB_APP, "goggles3-vr");
  } catch (e) {
    if (!/did not answer|never completed/.test((e as Error).message)) throw e;
    log(["Erster USB-Kanal antwortet nicht, versuche den zweiten", "The first USB channel does not answer, trying the second"]);
    await dev.close().catch(() => {});
    link = await connectLink(dev, Role.WEB_APP, "goggles3-vr", { order: "last-first" });
  }
  // closing the device ends every transfer still waiting, so the next connection starts clean
  const drop = async () => { await link.close().catch(() => {}); await dev.close().catch(() => {}); };
  try {
    const { pid } = await link.launch({ entry: "pcdisplay", args: ["-1"], replace: true, readyTimeoutMs: 10000 });
    log([`PC Display auf der Brille gestartet (pid ${pid})`, `PC Display started on the goggles (pid ${pid})`]);
    const stream = await link.openStream("pcdisplay", pid);
    return {
      send: (b) => stream.send(b), recv: () => stream.recv(),
      close: async (keep) => {
        await Promise.race([stream.close().catch(() => {}), new Promise((ok) => setTimeout(ok, 700))]);
        if (keep) kept = { dev, link }; else await drop();
      },
    };
  } catch (e) { await drop(); throw e; }
}

/** open: null = only try the encoder, nothing is sent. */
export async function start(open: (() => Promise<Pipe>) | null, format: Format, bitrate: number, cb: Callbacks): Promise<Session> {
  const { w: W, h: H, fps: FPS } = format;
  if (!("VideoEncoder" in window)) throw new Fail(["Dieser Browser hat keinen Video-Encoder. Bitte Chrome oder Edge am PC nehmen.", "This browser has no video encoder. Please use Chrome or Edge on the PC."]);
  const want: Want = { codec: "auto", accel: "auto", fps: FPS, bitrate, width: W, height: H };
  const sel = await select(want, async (c) => !!(await VideoEncoder.isConfigSupported(c)).supported);
  if (!sel.candidates.length) throw new Error(refusal(want, sel.refused));
  const out: { chunk?: (c: EncodedVideoChunk) => void; error?: (e: Error) => void } = {};
  let enc: VideoEncoder | undefined, cand: Candidate | undefined;
  for (const c of sel.candidates) {
    try { enc = await openEncoder(c, W, H, out); cand = c; break; } catch (e) { cb.log(`Encoder ${pairName(c.codec, c.accel)}: ${t(textOf(e))}`); }
  }
  if (!enc || !cand) throw new Fail(["Kein Video-Encoder startet. Grafiktreiber und Browser aktualisieren.", "No video encoder starts. Update the graphics driver and the browser."]);
  const encoder = enc, codec = cand.codec === "hevc" ? CODEC.HEVC : CODEC.H264;
  cb.log(`Encoder: ${describe(cand, want)}, ${W}x${H}, ${FPS} fps`);

  let pipe: Pipe | null = null;
  try { pipe = open ? await open() : null; } catch (e) { encoder.close(); throw e; }

  let running = true, n = 0, sent = 0, bytes = 0, shown = 0, dropped = 0, offset: number | null = null, rttBest = Infinity;
  let delays: number[] = [], queued = 0;
  let tail: Promise<unknown> = Promise.resolve();
  const send = (b: Uint8Array) => {
    if (!pipe) return;
    const p = pipe;
    queued++;
    tail = tail.then(() => p.send(b)).finally(() => { queued--; }).catch((e) => { if (running) void stop("USB: " + (e as Error).message); });
  };
  const wait = <T>(p: Promise<T>, ms: number, other: T) => Promise.race([p, new Promise<T>((ok) => setTimeout(() => ok(other), ms))]);
  let pinger: ReturnType<typeof setInterval> | undefined;
  async function stop(why: Text = ["beendet", "stopped"], keep = false) {
    if (!running) return;
    running = false;
    clearInterval(pinger);
    try { encoder.close(); } catch { /* closed */ }
    if (pipe) {
      send(encode.control(CONTROL.QUIT));            // the bridge ends and puts the display back to 2D
      await wait(tail, 1000, undefined);
      try { await wait(pipe.close(keep), 4000, undefined); } catch { /* unplugged */ }
    }
    cb.stopped(why);
  }

  if (pipe) {
    const p = pipe;
    let onInfo!: (m: Extract<Incoming, { type: "info" }>["info"] | null) => void, onAck!: (s: number) => void;
    const info = new Promise<Extract<Incoming, { type: "info" }>["info"] | null>((ok) => { onInfo = ok; });
    const ack = new Promise<number>((ok) => { onAck = ok; });
    void (async () => {
      const records = new RecordReader();
      try {
        for (;;) for (const r of records.push(await p.recv())) {
          const m = decode(r);
          if (m.type === "info") onInfo(m.info);
          else if (m.type === "configure_ack") onAck(m.status);
          else if (m.type === "log") cb.log(["Brille: " + m.line, "Goggles: " + m.line]);
          else if (m.type === "pose") cb.pose(m.pose);
          else if (m.type === "pong") {
            const rtt = nowUs() - m.pcUs;
            if (rtt < rttBest) { rttBest = rtt; offset = m.deviceUs - (m.pcUs + rtt / 2); }
          } else if (m.type === "frame") {
            shown++; dropped = m.frame.dropped;
            if (offset !== null) delays.push((m.frame.shownUs - offset - m.frame.ptsUs) / 1000);
          }
        }
      } catch { /* closed */ }
      if (running) void stop(["Verbindung zur Brille beendet", "The connection to the goggles ended"]);
    })();
    send(encode.ping(nowUs()));
    const fail = async (why: Text) => { await stop(why); throw new Fail(why); };
    const i = await wait(info, 5000, null);
    if (!i) return fail(["PC Display auf der Brille antwortet nicht.", "PC Display on the goggles does not answer."]);
    cb.log([`Brücke: Protokoll ${i.version}, Fähigkeiten 0x${i.flags.toString(16)}, Panel ${i.width}x${i.height}`, `Bridge: protocol ${i.version}, capabilities 0x${i.flags.toString(16)}, panel ${i.width}x${i.height}`]);
    if (i.version !== EP_VERSION) return fail([`PC Display spricht Protokoll ${i.version}, dieses Fenster ${EP_VERSION}.`, `PC Display speaks protocol ${i.version}, this window ${EP_VERSION}.`]);
    if (format.flat && (i.width !== W || i.height !== H)) return fail([`Die Brille meldet ${i.width}x${i.height} statt ${W}x${H}.`, `The goggles report ${i.width}x${i.height} instead of ${W}x${H}.`]);
    if (!format.flat && !(i.flags & CAP.STEREO)) return fail(["PC Display bietet gerade kein 3D an. PC Display auf der Brille mit Back beenden und neu versuchen.", "PC Display offers no 3D right now. Close PC Display on the goggles with Back and try again."]);
    send(encode.configure("1", codec, (format.flat ? LAYOUT.MONO : LAYOUT.SBS) as typeof LAYOUT.MONO));
    const s = await wait(ack, 5000, -1);
    if (s !== CONFIGURE.READY) return fail(s < 0 ? ["Die Brille hat den Bildmodus nicht bestätigt.", "The goggles did not confirm the picture mode."] : [`Die Brille hat den Bildmodus abgelehnt (Status ${s}).`, `The goggles refused the picture mode (status ${s}).`]);
    cb.log(["Bildmodus von der Brille angenommen", "The goggles accepted the picture mode"]);
    send(encode.control(CONTROL.HEADTRACK, true));
  }

  out.chunk = (c) => {
    const au = new Uint8Array(c.byteLength);
    c.copyTo(au);
    send(encode.video(nowUs(), codec, c.type === "key", au));
    sent++; bytes += au.length;
    cb.taken();
  };
  out.error = (e) => { if (running) void stop("Encoder: " + e.message); };
  // SteamVR may deliver nothing for a while (a scene loads); the goggles give up after 5 s of silence
  if (pipe) pinger = setInterval(() => { if (queued < 4) send(encode.ping(nowUs())); }, 1000);
  let config = cand.config, key = false;
  let last = performance.now(), sentLast = 0, bytesLast = 0;
  const numbers = () => {
    const t = performance.now();
    if (t - last < 2000) return;
    const dt = (t - last) / 1000;
    delays.sort((a, b) => a - b);
    cb.stats({ fps: (sent - sentLast) / dt, mbps: (bytes - bytesLast) * 8e-6 / dt, delay: delays.length ? delays[delays.length >> 1] : null, dropped, shown });
    last = t; sentLast = sent; bytesLast = bytes; delays = [];
  };

  return {
    format,
    /** Also while the picture runs; the encoder keeps its old rate if it cannot. */
    async bitrate(bps) {
      const next = { ...config, bitrate: bps };
      if (!running || bps === config.bitrate) return;
      if (!(await VideoEncoder.isConfigSupported(next)).supported) return cb.log([`Der Encoder lehnt ${bps / 1e6} Mbit/s ab`, `The encoder refuses ${bps / 1e6} Mbit/s`]);
      if (!running) return;
      encoder.configure(next); config = next; key = true;
      cb.log([`Qualität: ${bps / 1e6} Mbit/s`, `Quality: ${bps / 1e6} Mbit/s`]);
    },
    /** false: busy, the picture was skipped */
    frame(nv12) {
      numbers();
      if (!running || encoder.encodeQueueSize > 1 || queued > 3) return false;
      const f = picture(nv12, nowUs(), W, H);
      encoder.encode(f, { keyFrame: n++ % (2 * FPS) === 0 || key }); key = false;
      f.close();
      return true;
    },
    recenter() { send(encode.control(CONTROL.RECENTER)); },
    stop,
  };
}
