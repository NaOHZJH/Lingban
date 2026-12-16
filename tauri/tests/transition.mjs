// Test-only. Synchronous readback must occur in the same task as drawing.
let snapshot;
export function observe(model, surface) {
  const gl = surface.renderer.gl;
  const renderer = model.internalModel.renderer;
  const submit = renderer.drawMesh.bind(renderer);
  let calls = 0;
  renderer.drawMesh = (...args) => {
    calls++;
    return submit(...args);
  };
  const render = surface.renderer.render.bind(surface.renderer);
  surface.renderer.render = (...args) => {
    calls = 0;
    return render(...args);
  };
  snapshot = (redraw = false) => {
    if (redraw) {
      surface.renderer.render(model);
      surface.capture();
    }
    const rgba = new Uint8Array(gl.drawingBufferWidth * gl.drawingBufferHeight * 4);
    gl.readPixels(0, 0, gl.drawingBufferWidth, gl.drawingBufferHeight, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
    if (gl.getError() || !rgba.some(v => v)) throw Error("空帧或 WebGL 错误");
    return { rgba, mask: surface.maskPixels(), ticker: surface.renderer.plugins.interaction.useSystemTicker, calls };
  };
}

const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
export async function run(player, endpoint, models) {
  const report = data => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  try {
    if (!models.length) throw Error("缺少测试模型");
    for (const role of models) {
      await player.select(role);
      const current = player.current;
      await player.focus(-1, -1);
      await wait(10500);
      const draw = current.render.bind(current);
      let idle, refresh = 0;
      current.render = async now => {
        await draw(now);
        refresh++;
      };
      await current.render(performance.now());
      idle = snapshot();
      refresh = 0;
      await player.focus(160, 160);
      const first = snapshot();
      const reference = snapshot(true);
      await player.focus(160, 160);
      current.render = draw;
      const pixels = first.rgba.reduce((n,v,i) => n + Number(v !== reference.rgba[i]), 0);
      const hits = first.mask.reduce((n,v,i) =>
        n + Number(i%4 === 3 && (v >= 20) !== (reference.mask[i] >= 20)), 0);
      const data = { role: role.id, idle: idle.calls, first: first.calls, refresh, pixels, hits, ticker: [idle.ticker, first.ticker] };
      if (idle.ticker || !first.ticker || document.hidden || refresh !== 1 || pixels || hits || first.calls !== reference.calls ||
          idle.calls >= first.calls || current.hitTest(0,0)) throw Error(JSON.stringify(data));
      await report({ phase: "transition", ...data });
    }
    await report({ phase: "done" });
  } catch (error) {
    await report({ phase: "error", error: String(error) });
  }
}
