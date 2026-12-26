// node build-pages.mjs <checkout of tinkerglass at the commit in TINKERGLASS, after pnpm install>
// -> dist/index.html (the driver's window) and dist/Goggles3-3D-Test.html
import { build } from "esbuild";
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
const here = import.meta.dirname, tg = resolve(process.argv[2] ?? "tinkerglass"), { version } = JSON.parse(readFileSync(join(here, "package.json"), "utf8"));
mkdirSync(join(here, "dist"), { recursive: true });
for (const [dir, out] of [["page", "index.html"], ["3d-test", "Goggles3-3D-Test.html"]]) {
  const r = await build({
    entryPoints: [join(here, dir, "main.ts")], bundle: true, minify: true, format: "iife", target: "chrome120", write: false, legalComments: "inline",
    define: { VERSION: JSON.stringify(version) }, nodePaths: [join(here, "node_modules"), join(tg, "node_modules")],
    plugins: [{ name: "tinkerglass", setup(b) {
      b.onResolve({ filter: /^#core\// }, (a) => ({ path: join(tg, "host/core/src", a.path.slice(6)) }));
      b.onResolve({ filter: /^#mods\// }, (a) => ({ path: join(tg, "mods", a.path.slice(6)) }));
    } }],
  });
  const js = r.outputFiles[0].text.replaceAll("</script", "<\\/script");
  writeFileSync(join(here, "dist", out), readFileSync(join(here, dir, "index.html"), "utf8").replaceAll("%VERSION%", version).replace("/*BUNDLE*/", () => js));
  console.log("dist/" + out);
}
