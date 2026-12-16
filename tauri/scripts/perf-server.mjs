// Only this local benchmark server injects the probe. Never include it in dist.
import { createServer, build, preview } from "vite";
import { randomUUID } from "node:crypto";

const sizes = process.argv.includes("--sizes");
const overhead = process.argv.includes("--overhead");
const transition = process.argv.includes("--transition");
const pixels = process.argv.includes("--pixels");
const pipeline = pixels || process.argv.includes("--pipeline");
const suite = process.argv.includes("--idle") ? "idle" : process.argv.includes("--controls") ? "controls" : "default";
const only = process.argv.find(arg => arg.startsWith("--model="))?.slice(8);
const endpoint = "/__perf_" + randomUUID();
const config = {
  logLevel: "warn",
  server: { host: "localhost", strictPort: true, hmr: false },
  plugins: [{
    name: "lingban-performance",
    enforce: "pre",
    transform(code, id) {
      if (sizes && id.endsWith("/src/lib/renderer/live2d.ts")) {
        return code.replace("const idle = frameInterval(performance.now()) > 50;", "const idle = globalThis.testIdle;");
      }
      if (overhead && id.endsWith("/src/lib/renderer/live2d.ts")) {
        return code.replace("if (idle) batch(", "if (globalThis.allowBatch) batch(")
          .replace("if (originalTicker &&", "if (false &&");
      }
      if (overhead && id.endsWith("/src/lib/renderer/webgl.ts")) {
        return code.replace("capture() {", "capture() { globalThis.testInteraction = renderer.plugins.interaction;");
      }
      if ((pixels || transition) && id.endsWith("/src/lib/renderer/webgl.ts")) {
        if (!code.includes("antialias: true") || !code.includes("capture() {")) throw Error("找不到像素测试入口");
        return code.replace("antialias: true", "antialias: globalThis.testAA ?? true")
          .replace("capture() {", "maskPixels: () => alpha.getImageData(0,0,mask.width,mask.height).data, capture() {");
      }
      if (transition && id.endsWith("/src/lib/renderer/live2d.ts")) {
        return 'import { observe } from "/tests/transition.mjs";\n' + code
          .replace("const activity = new Live2DActivity();", "const activity = new Live2DActivity(); observe(model, surface);");
      }
      if (pipeline && id.endsWith("/src/lib/renderer/live2d.ts")) {
        if (!code.includes("let last = performance.now();") || !code.includes("surface.renderer.render(model);"))
          throw Error("找不到 Live2D 分析入口");
        return 'import { install } from "/tests/pipeline.mjs";\n' + code
          .replace("if (internal instanceof Cubism4InternalModel)", "if (false)")
          .replace("let last = performance.now();", "const probe = install(model, surface); let last = performance.now();")
          .replace("surface.renderer.render(model);", "probe.render();");
      }
      if (suite !== "default" && id.endsWith("/src/lib/renderer/live2d.ts")) {
        if (!code.includes("if (activity.shouldCapture())")) throw Error("找不到透明掩码采集点");
        return code.replace("const idle = frameInterval", "const idle = !globalThis.fixedRate && frameInterval")
          .replace("if (activity.shouldCapture())", "if (activity.shouldCapture() || globalThis.forceMask)");
      }
      if (!id.endsWith("/src/pet/Pet.svelte")) return;
      const start = "void load().catch(fail);";
      if (!code.includes(start)) throw Error("找不到桌宠启动入口");
      if (sizes) return code.replace(start, `
        import("/tests/sizes.ts").then(({ run }) => run(player, () => outside, ${JSON.stringify(endpoint)}));`);
      if (process.argv.includes("--soak")) return code.replace(start, `
        import("/tests/soak.mjs").then(({ run }) => run(player, ${JSON.stringify(endpoint)}, characters));`);
      if (overhead) return code
        .replace("async function checkCursor() {", "async function checkCursor() { if (globalThis.stopCursor) return;")
        .replace(start, `import("/tests/overhead.mjs").then(({ run }) =>
          run(player, () => outside, checkCursor, ${JSON.stringify(endpoint)},
            characters.find(c => c.kind === "live2d" && (!${JSON.stringify(only)} || c.id === ${JSON.stringify(only)})), ${process.argv.includes("--ticker")}));`);
      if (transition) return code.replace("void checkCursor().catch(fail);", "")
        .replace(start, `import("/tests/transition.mjs").then(({ run }) =>
          run(player, ${JSON.stringify(endpoint)}, characters.filter(c => c.kind === "live2d")));`);
      if (pipeline) return code.replace(start, `
        import("/tests/pipeline.mjs").then(({ run }) =>
          run(player, () => outside, ${JSON.stringify(endpoint)}, characters.filter(c => c.kind === "live2d"), ${pixels}));
      `);
      return code.replace(start, `
        import("/tests/performance.ts").then(({ run }) =>
          run(player, () => outside, ${JSON.stringify(endpoint)}, ${JSON.stringify(suite)}, ${JSON.stringify(only)}));
      `);
    },
    configureServer: receive,
    configurePreviewServer: receive,
  }],
};
function receive(vite) {
  vite.middlewares.use(endpoint, (req, res) => {
    if (req.method !== "POST") { res.writeHead(405).end(); return; }
    let data = "";
    req.on("data", chunk => { data += chunk; if (data.length > 32768) req.destroy(); });
    req.on("end", () => {
      console.log("PERF " + data);
      res.end();
    });
  });
}
if (process.argv.includes("--release")) {
  if (!process.env.LINGBAN_PERF_TEMP) throw Error("请从 perf-macos.py 启动");
  config.build = { outDir: process.env.LINGBAN_PERF_TEMP + "/web" };
  config.preview = { host: "localhost", port: 1420, strictPort: true };
  await build(config);
  await preview(config);
} else {
  const server = await createServer(config);
  await server.listen();
}
console.log("READY");
