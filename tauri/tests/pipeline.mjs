import { createBatch } from "../src/lib/renderer/batch.ts";
// Only imported by the benchmark Vite transform. Uses pixi-live2d-display 0.4 internals.
let probe;
export function install(model, surface) {
  const internal = model.internalModel;
  const renderer = internal.renderer;
  const gl = surface.renderer.gl;
  const drawMesh = renderer.drawMesh.bind(renderer);
  const render = () => surface.renderer.render(model);
  let mode = "full", stats;
  function reset() {
    stats = { frames: 0, updates: 0, meshes: 0, calls: 0, update: 0, physics: 0,
      core: 0, draw: 0, total: 0, gaps: [], last: 0 };
  }
  reset();
  renderer.drawMesh = (...args) => {
    stats.calls++;
    return drawMesh(...args);
  };
  const batch = createBatch(renderer);
  const draw = internal.draw.bind(internal);
  internal.draw = (...args) => {
    const run = () => {
      const submit = renderer.drawMesh;
      renderer.drawMesh = (...mesh) => { stats.meshes++; submit.call(renderer, ...mesh); };
      try { draw(...args); } finally { renderer.drawMesh = submit; }
    };
    if (mode === "batch") batch(run);
    else run();
  };
  function time(object, key, name) {
    const run = object[key].bind(object);
    object[key] = (...args) => {
      if (name === "physics" && mode === "noPhysics") return;
      if (name === "update") stats.updates++;
      const start = performance.now();
      run(...args);
      stats[name] += performance.now() - start;
    };
  }
  time(internal, "update", "update");
  time(internal.coreModel, "update", "core");
  if (internal.physics) time(internal.physics, "evaluate", "physics");
  time(internal, "draw", "draw");

  function pixels(variant) {
    mode = variant;
    render(); // no model.update: same pose, no time advance
    const rgba = new Uint8Array(gl.drawingBufferWidth * gl.drawingBufferHeight * 4);
    gl.readPixels(0, 0, gl.drawingBufferWidth, gl.drawingBufferHeight, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
    const error = gl.getError();
    if (error !== gl.NO_ERROR || !rgba.some(v => v)) throw Error("像素读回失败 " + error + " " + variant);
    if (!surface.maskPixels) return { rgba };
    surface.capture();
    return { rgba, mask: surface.maskPixels() };
  }
  probe = {
    set(value) { mode = value; },
    reset,
    compare() {
      const previous = mode;
      const a = pixels("full");
      const control = surface.maskPixels && pixels("full");
      const b = pixels("batch");
      mode = previous;
      function diff(other) {
        let changed = 0, max = 0, alpha = 0, hits = 0, over4 = 0;
        for (let i = 0; i < a.rgba.length; i += 4) {
          let d = 0;
          for (let k = i; k < i+4; k++) d = Math.max(d, Math.abs(a.rgba[k]-other.rgba[k]));
          if (d) changed++;
          if (d > 4) over4++;
          max = Math.max(max, d);
          alpha = Math.max(alpha, Math.abs(a.rgba[i+3]-other.rgba[i+3]));
        }
        if (a.mask) for (let i = 3; i < a.mask.length; i += 4) {
          if ((a.mask[i] >= 20) !== (other.mask[i] >= 20)) hits++;
        }
        return { changed, max, alpha, hits, over4 };
      }
      return control ? { repeat: diff(control), batch: diff(b), aa: gl.getContextAttributes().antialias } : diff(b).changed;
    },
    result() {
      const { frames, updates, meshes, calls, gaps, last, ...times } = stats;
      if (!frames) throw Error("未采集到帧");
      gaps.sort((a,b) => a-b);
      return { frames, updates, meshes: meshes/frames, calls: calls/frames,
        gap95: gaps[Math.ceil(gaps.length * .95)-1], physicsEnabled: !!internal.physics,
        ms: Object.fromEntries(Object.entries(times).map(([k,v]) => [k, v/frames])) };
    },
    render() {
      const start = performance.now();
      if (stats.last) stats.gaps.push(start - stats.last);
      stats.last = start;
      stats.frames++;
      if (mode === "updateOnly") internal.update(model.deltaTime, model.elapsedTime);
      if (["paused", "updateOnly", "drawOnly"].includes(mode)) model.deltaTime = 0;
      if (mode !== "paused" && mode !== "updateOnly") render();
      stats.total += performance.now() - start;
    },
  };
  return probe;
}

const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
export async function run(player, outside, endpoint, models, pixelTest) {
  const report = data => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  try {
    if (!models.length) throw Error("缺少 Live2D 模型");
    for (const role of models) {
      if (pixelTest) {
        for (const aa of [true, false]) {
          // Re-selecting the same URL may share textures with the previous player.
          player.destroy();
          player = new player.constructor(player.host, player.failed);
          globalThis.testAA = aa;
          await player.select(role);
          await wait(900);
          const samples = [];
          for (let i = 0; i < 18; i++) {
            if (i === 6) player.current.play("click");
            if (i === 12) player.current.play("drag");
            await wait(180);
            samples.push(probe.compare());
          }
          await report({ phase: "pixels", role: role.id, aa, samples });
        }
        continue;
      }
      await player.select(role);
      const renderer = player.current;
      const draw = renderer.render.bind(renderer);
      let inside, hidden;
      renderer.render = async now => {
        await draw(now);
        if (!outside()) inside++;
        if (document.hidden) hidden++;
      };
      for (const [hz, modes] of [
        [20, ["full", "paused", "updateOnly", "drawOnly", "noPhysics", "batch", "full"]],
        [10, ["full", "batch", "full"]],
      ]) {
        renderer.frameInterval = () => 1000/hz;
        for (const mode of modes) {
          probe.set(mode);
          await wait(1500);
          const diffs = [];
          if (mode === "batch") {
            for (let i = 0; i < 4; i++) {
              diffs.push(probe.compare());
              await wait(170);
            }
            await wait(500);
          }
          const meta = { role: role.id, mode, hz, diffs };
          await report({ phase: "start", ...meta });
          probe.reset();
          inside = hidden = 0;
          const start = performance.now();
          await wait(7000);
          const result = probe.result();
          await report({ phase: "end", ...meta, ...result, inside, hidden,
            fps: result.frames * 1000 / (performance.now()-start) });
        }
      }
    }
    await report({ phase: "done" });
  } catch (error) {
    await report({ phase: "error", error: String(error) });
  }
}
