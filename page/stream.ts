// SteamVR's side-by-side picture to the goggles' PC Display bridge. After tinkerglass 0.5.0-dev's
// mods/pcdisplay/web/stream.ts (AGPL-3.0-or-later), with LAYOUT.SBS and the driver's
// NV12 pictures instead of a screen capture. 2560x720: the left half goes to the left display, the right half to the right.
import { connectLink, Role, type ControlLink } from "#core/link.ts";
import { describe, pairName, refusal, select, type Candidate, type Want } from "#mods/pcdisplay/web/encoder.ts";
import { CAP, CODEC, CONFIGURE, CONTROL, EP_VERSION, LAYOUT, RecordReader, decode, encode, type Incoming } from "#mods/pcdisplay/web/wire.ts";

export const W = 2560, H = 720, FPS = 60;
const nowUs = () => Math.round(performance.now() * 1000);

export interface Pipe { send(b: Uint8Array): Promise<unknown>; recv(): Promise<Uint8Array>; close(): Promise<unknown> }
export interface Pose { yaw: number; pitch: number; roll: number; deviceUs: number }
export interface Stats { fps: number; mbps: number; delay: number | null; dropped: number; shown: number }
export interface Callbacks { log(s: string): void; pose(p: Pose): void; stats(s: Stats): void; taken(): void; stopped(why: string): void }
export interface Session { frame(nv12: Uint8Array): boolean; recenter(): void; stop(why?: string): Promise<void> }

const picture = (nv12: Uint8Array, timestamp: number) => new VideoFrame(nv12, {
  format: "NV12", codedWidth: W, codedHeight: H, timestamp,
  colorSpace: { primaries: "bt709", transfer: "bt709", matrix: "bt709", fullRange: false },
});

async function openEncoder(c: Candidate, out: { chunk?: (c: EncodedVideoChunk) => void; error?: (e: Error) => void }) {
  let first: (() => void) | undefined, failed: ((e: Error) => void) | undefined;
  const enc = new VideoEncoder({
    output: (ch) => { if (first) { first(); first = undefined; } else out.chunk?.(ch); },
    error: (e) => { if (failed) failed(e); else out.error?.(e); },
  });
  try {
    await new Promise<void>((ok, fail) => {
      first = ok; failed = fail;
      setTimeout(() => fail(new Error("keine Ausgabe nach 3 s")), 3000);
      enc.configure(c.config);
      const f = picture(new Uint8Array(W * H * 3 / 2).fill(128), 0);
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
export async function openGoggles(dev: USBDevice, log: (s: string) => void): Promise<Pipe> {
  let link: ControlLink;
  try {
    link = await connectLink(dev, Role.WEB_APP, "goggles3-vr");
  } catch (e) {
    if (!/did not answer|never completed/.test((e as Error).message)) throw e;
    log("Erster USB-Kanal antwortet nicht, versuche den zweiten");
    await dev.close().catch(() => {});
    link = await connectLink(dev, Role.WEB_APP, "goggles3-vr", { order: "last-first" });
  }
  // closing the device ends every transfer still waiting, so the next connection starts clean
  const drop = async () => { await link.close().catch(() => {}); await dev.close().catch(() => {}); };
  try {
    const { pid } = await link.launch({ entry: "pcdisplay", args: ["-1"], replace: true, readyTimeoutMs: 10000 });
    log(`PC Display auf der Brille gestartet (pid ${pid})`);
    const stream = await link.openStream("pcdisplay", pid);
    return {
      send: (b) => stream.send(b), recv: () => stream.recv(),
      close: async () => {
        await Promise.race([stream.close().catch(() => {}), new Promise((ok) => setTimeout(ok, 700))]);
        await drop();
      },
    };
  } catch (e) { await drop(); throw e; }
}

/** open: null = only try the encoder, nothing is sent. */
export async function start(open: (() => Promise<Pipe>) | null, cb: Callbacks): Promise<Session> {
  if (!("VideoEncoder" in window)) throw new Error("Dieser Browser hat keinen Video-Encoder. Bitte Chrome oder Edge am PC nehmen.");
  const want: Want = { codec: "auto", accel: "auto", fps: FPS, bitrate: 25e6, width: W, height: H };
  const sel = await select(want, async (c) => !!(await VideoEncoder.isConfigSupported(c)).supported);
  if (!sel.candidates.length) throw new Error(refusal(want, sel.refused));
  const out: { chunk?: (c: EncodedVideoChunk) => void; error?: (e: Error) => void } = {};
  let enc: VideoEncoder | undefined, cand: Candidate | undefined;
  for (const c of sel.candidates) {
    try { enc = await openEncoder(c, out); cand = c; break; } catch (e) { cb.log(`Encoder ${pairName(c.codec, c.accel)}: ${(e as Error).message}`); }
  }
  if (!enc || !cand) throw new Error("Kein Video-Encoder startet. Grafiktreiber und Browser aktualisieren.");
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
  async function stop(why = "beendet") {
    if (!running) return;
    running = false;
    clearInterval(pinger);
    try { encoder.close(); } catch { /* closed */ }
    if (pipe) {
      send(encode.control(CONTROL.QUIT));            // the bridge ends and puts the display back to 2D
      await wait(tail, 1000, undefined);
      try { await wait(pipe.close(), 4000, undefined); } catch { /* unplugged */ }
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
          else if (m.type === "log") cb.log("Brille: " + m.line);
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
      if (running) void stop("Verbindung zur Brille beendet");
    })();
    send(encode.ping(nowUs()));
    const fail = async (why: string) => { await stop(why); throw new Error(why); };
    const i = await wait(info, 5000, null);
    if (!i) return fail("PC Display auf der Brille antwortet nicht.");
    cb.log(`Brücke: Protokoll ${i.version}, Fähigkeiten 0x${i.flags.toString(16)}, Panel ${i.width}x${i.height}`);
    if (i.version !== EP_VERSION) return fail(`PC Display spricht Protokoll ${i.version}, dieser Test ${EP_VERSION}.`);
    if (!(i.flags & CAP.STEREO)) return fail("PC Display bietet gerade kein Stereo an. PC Display auf der Brille mit Back beenden und neu versuchen.");
    send(encode.configure("1", codec, LAYOUT.SBS));
    const s = await wait(ack, 5000, -1);
    if (s !== CONFIGURE.READY) return fail(s < 0 ? "Die Brille hat den Stereo-Modus nicht bestätigt." : `Die Brille hat den Stereo-Modus abgelehnt (Status ${s}).`);
    cb.log("Stereo-Modus von der Brille angenommen");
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
    /** false: busy, the picture was skipped */
    frame(nv12) {
      numbers();
      if (!running || encoder.encodeQueueSize > 1 || queued > 3) return false;
      const f = picture(nv12, nowUs());
      encoder.encode(f, { keyFrame: n++ % (2 * FPS) === 0 });
      f.close();
      return true;
    },
    recenter() { send(encode.control(CONTROL.RECENTER)); },
    stop,
  };
}
