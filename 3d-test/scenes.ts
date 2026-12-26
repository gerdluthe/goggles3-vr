// The three test pictures, drawn for both eyes into one 2560x720 canvas.
import * as THREE from "three";
import { H, W, type Pose } from "./stream.ts";

export const EYE = W / 2;
// the goggles' optics as eyepiece-pc gives them: 44 degrees diagonal per eye
const TAN = Math.tan((44 / 2) * Math.PI / 180), DIAG = Math.hypot(16, 9);
export const VFOV = 2 * Math.atan(TAN * 9 / DIAG) * 180 / Math.PI;
const F = (EYE / 2) / (TAN * 16 / DIAG);                     // focal length in pixels
export const IPD = 0.063;
/** Pixels an object at `m` metres sits apart in the two eyes, against infinity. */
export const disparity = (m: number) => F * IPD / m;

type Ctx = OffscreenCanvasRenderingContext2D;
const text = (c: Ctx, s: string, x: number, y: number, px: number, color = "#fff") => {
  c.font = `700 ${px}px system-ui, sans-serif`; c.textAlign = "center"; c.textBaseline = "middle";
  c.fillStyle = color; c.fillText(s, x, y);
};

/** 1: which eye sees what. */
export function drawEyes(c: Ctx, swap: boolean) {
  for (let e = 0; e < 2; e++) {
    const left = (e === 0) !== swap, x = e * EYE;
    c.fillStyle = left ? "#0b3a78" : "#7a1f1f"; c.fillRect(x, 0, EYE, H);
    c.strokeStyle = "#fff"; c.lineWidth = 6; c.strokeRect(x + 12, 12, EYE - 24, H - 24);
    text(c, left ? "LINKS" : "RECHTS", x + EYE / 2, left ? H * .32 : H * .68, 150);
    c.beginPath(); c.arc(x + EYE / 2, H / 2, 12, 0, 7); c.fillStyle = "#fff"; c.fill();
  }
}

/** 2: four discs of the same size; one is nearer, and only the shift between the eyes tells. */
export class DepthQuiz {
  near = 0; step = 0; right = 0; feedback = "";
  readonly levels = [30, 20, 14, 10, 7, 5, 4, 3];            // pixels of disparity, easy to hard
  constructor() { this.next(); }
  get done() { return this.step >= this.levels.length; }
  // every disc sits a little off its number, so one eye alone cannot tell which one was shifted
  private jitter = [0, 0, 0, 0];
  private next() { this.near = Math.floor(Math.random() * 4); this.jitter = this.jitter.map(() => (Math.random() - .5) * 60); }
  answer(i: number) {
    if (this.done) return;
    const ok = i === this.near;
    if (ok) this.right++;
    this.feedback = ok ? "Richtig" : `Falsch, es war ${this.near + 1}`;
    this.step++; this.next();
  }
  reset() { this.step = this.right = 0; this.feedback = ""; this.next(); }
  draw(c: Ctx, swap: boolean, flat: boolean) {
    for (let e = 0; e < 2; e++) {
      const x0 = e * EYE, sign = ((e === 0) !== swap) ? 1 : -1;   // nearer: left eye's picture moves right
      c.save(); c.beginPath(); c.rect(x0, 0, EYE, H); c.clip();
      c.fillStyle = "#16202a"; c.fillRect(x0, 0, EYE, H);
      c.fillStyle = "#24323f";                                      // texture to fuse on
      for (let i = 0; i < 260; i++) c.fillRect(x0 + (i * 197) % EYE, (i * 331) % H, 7, 7);
      if (this.done) {
        text(c, `${this.right} von ${this.levels.length} richtig`, x0 + EYE / 2, H / 2 - 30, 80);
        text(c, "R: noch einmal", x0 + EYE / 2, H / 2 + 60, 36, "#9fb3c4");
      } else {
        text(c, "Welche Scheibe ist näher? Taste 1 bis 4", x0 + EYE / 2, 110, 42);
        const d = flat ? 0 : this.levels[this.step] / 2 * sign;
        for (let i = 0; i < 4; i++) {
          const x = x0 + EYE / 2 + (i - 1.5) * 230 + this.jitter[i] + (i === this.near ? d : 0);
          c.beginPath(); c.arc(x, H / 2, 82, 0, 7); c.fillStyle = "#e3b341"; c.fill();
          c.lineWidth = 5; c.strokeStyle = "#fff2c4"; c.stroke();
          text(c, String(i + 1), x0 + EYE / 2 + (i - 1.5) * 230, H / 2 + 160, 48);
        }
        text(c, `${this.step + 1} / ${this.levels.length}   ${this.feedback}`, x0 + EYE / 2, H - 80, 36, "#9fb3c4");
      }
      c.restore();
    }
  }
}

/** 3: a helicopter hovering over a field; the head looks around. */
export class Field {
  readonly gl: THREE.WebGLRenderer;
  private scene = new THREE.Scene();
  private cam = new THREE.PerspectiveCamera(VFOV, EYE / H, 0.1, 600);
  private heli = new THREE.Group();
  private rotor = new THREE.Group();
  private tail = new THREE.Group();
  constructor() {
    this.gl = new THREE.WebGLRenderer({ antialias: true, canvas: new OffscreenCanvas(W, H) as unknown as HTMLCanvasElement });
    this.gl.setSize(W, H, false); this.gl.setScissorTest(true);
    const s = this.scene;
    s.background = new THREE.Color(0x9cc7e6); s.fog = new THREE.Fog(0x9cc7e6, 80, 400);
    s.add(new THREE.HemisphereLight(0xffffff, 0x4d6b3a, 2.2));
    const sun = new THREE.DirectionalLight(0xffffff, 2); sun.position.set(5, 9, 6); s.add(sun);
    const mat = (c: number) => new THREE.MeshStandardMaterial({ color: c, roughness: .6 });
    const add = (g: THREE.Object3D, geo: THREE.BufferGeometry, c: number, x = 0, y = 0, z = 0) => {
      const m = new THREE.Mesh(geo, mat(c)); m.position.set(x, y, z); g.add(m); return m;
    };
    add(s, new THREE.PlaneGeometry(800, 800), 0x5f8f3e).rotateX(-Math.PI / 2);
    const grid = new THREE.GridHelper(120, 120, 0x3e6428, 0x4c7a31); grid.position.y = .01; s.add(grid);
    for (const [i, d] of [3, 5, 8, 12, 20, 35].entries()) {       // poles with rising distance
      const x = (i % 2 ? 1 : -1) * d * .26;
      for (let k = 0; k < 4; k++) add(s, new THREE.CylinderGeometry(.03, .03, .5, 12), k % 2 ? 0xffffff : 0xd03a2b, x, .25 + k * .5, -d);
    }
    for (let i = 0; i < 40; i++) {
      const a = i / 40 * Math.PI * 2, r = 60 + (i * 37) % 50, h = 7 + (i * 13) % 6;
      add(s, new THREE.ConeGeometry(2.6, h, 7), 0x2f5a2b, Math.sin(a) * r, h / 2, Math.cos(a) * r);
    }
    // about a 700 size model: 1.3 m long, 1.6 m rotor, nose to -x
    const h = this.heli;
    const body = add(h, new THREE.SphereGeometry(.13, 24, 16), 0xe8452c, -.2, 0, 0); body.scale.set(2.1, 1, .8);
    add(h, new THREE.SphereGeometry(.09, 20, 14), 0x16222e, -.38, .035, 0).scale.set(1.4, .9, .85);
    add(h, new THREE.CylinderGeometry(.022, .03, .85, 12), 0xf2f2f2, .4, .03, 0).rotateZ(Math.PI / 2);
    add(h, new THREE.BoxGeometry(.1, .26, .012), 0xe8452c, .8, .08, 0);
    add(h, new THREE.CylinderGeometry(.012, .012, .2, 8), 0x888888, -.1, .2, 0);
    for (const z of [-.12, .12]) {
      add(h, new THREE.CylinderGeometry(.009, .009, .55, 8), 0x222222, -.15, -.22, z).rotateZ(Math.PI / 2);
      for (const x of [-.28, -.02]) add(h, new THREE.CylinderGeometry(.008, .008, .16, 6), 0x222222, x, -.15, z * .85);
    }
    this.rotor.position.set(-.1, .3, 0);
    add(this.rotor, new THREE.BoxGeometry(1.58, .008, .06), 0x1c1c1c);
    const disc = add(this.rotor, new THREE.CircleGeometry(.79, 48), 0x222222); disc.rotateX(-Math.PI / 2);
    Object.assign(disc.material, { transparent: true, opacity: .16, side: THREE.DoubleSide, depthWrite: false });
    this.tail.position.set(.82, .05, .04); add(this.tail, new THREE.BoxGeometry(.26, .025, .006), 0x1c1c1c);
    h.add(this.rotor, this.tail); s.add(h);
    this.cam.rotation.order = "YXZ";
  }
  draw(c: Ctx, t: number, pose: Pose, dist: number, swap: boolean, flat: boolean) {
    this.heli.position.set(Math.sin(t * .5) * .35, 1.75 + Math.sin(t * .8) * .12, -dist + Math.sin(t * .33) * .4);
    this.heli.rotation.set(Math.sin(t * .7) * .06, .5 + Math.sin(t * .22) * .9, Math.sin(t * .5 + 1) * .05);
    this.rotor.rotation.y = t * 23; this.tail.rotation.z = t * 41;
    const r = Math.PI / 180;
    this.cam.rotation.set(pose.pitch * r, -pose.yaw * r, -pose.roll * r);
    this.cam.updateMatrixWorld();
    const side = new THREE.Vector3(1, 0, 0).applyEuler(this.cam.rotation);
    for (let e = 0; e < 2; e++) {
      const s = flat ? 0 : (((e === 0) !== swap) ? -1 : 1) * IPD / 2;
      this.cam.position.set(0, 1.7, 0).addScaledVector(side, s);
      this.gl.setViewport(e * EYE, 0, EYE, H); this.gl.setScissor(e * EYE, 0, EYE, H);
      this.gl.render(this.scene, this.cam);
    }
    c.drawImage(this.gl.domElement, 0, 0);
  }
}
