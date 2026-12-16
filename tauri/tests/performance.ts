import { characters } from "../src/lib/renderer/types";
import type { Player } from "../src/lib/renderer/player";

const wait = (ms: number) => new Promise(resolve => setTimeout(resolve, ms));

export async function run(player: Player, outside: () => boolean, endpoint: string, suite: "idle" | "controls" | "default", only?: string) {
  const report = (data: object) => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  const roles = [...characters].sort((a, b) => Number(b.id.startsWith("/fish/")) - Number(a.id.startsWith("/fish/")));
  try {
    if (suite !== "default") {
      // Keep the same renderer alive while comparing steady-state costs.
      const flags = globalThis as typeof globalThis & { forceMask?: boolean; fixedRate?: boolean };
      const models = roles.filter(item => item.kind === "live2d" && (!only || item.id === only));
      if (suite === "idle" && !models.length) throw Error("缺少 Live2D 测试模型");
      const selected = suite === "idle" ? models :
        [roles.find(item => item.kind === "sprite"), models[0]];
      for (const role of selected) {
        if (!role) continue;
        await player.select(role);
        const renderer = player.current!;
        const draw = renderer.render.bind(renderer);
        const interval = renderer.frameInterval;
        const modes = suite === "idle" ? ["baseline", "maskOnly", "idle", "deep", "wake"] :
          role.kind === "sprite" ? ["paused", "normal"] : ["normal", "noMask", "normal", "paused"];
        for (const mode of modes) {
          flags.forceMask = mode === "baseline" || mode === "normal";
          flags.fixedRate = suite === "controls" || flags.forceMask || mode === "maskOnly";
          renderer.frameInterval = flags.fixedRate ? () => 50 : interval;
          if (mode === "wake") renderer.play("click");
          let frames = 0, hidden = 0, inside = 0;
          renderer.render = async now => {
            if (mode !== "paused") await draw(now);
            frames++;
            if (document.hidden) hidden++;
            if (!outside()) inside++;
          };
          // Allow the real 60s timeout to elapse, including the initial cursor poll.
          await wait(mode === "deep" ? 27000 : 2000);
          await report({ phase: "start", role: role.id, mode });
          frames = hidden = inside = 0;
          const start = performance.now();
          await wait(mode === "wake" ? 5000 : 10000);
          const fps = frames * 1000 / (performance.now() - start);
          await report({ phase: "end", role: role.id, mode, frames, fps, hidden, inside });
        }
        renderer.frameInterval = interval;
        renderer.render = draw;
      }
      await report({ phase: "done" });
      return;
    }
    for (const role of roles) {
      const start = performance.now();
      await player.select(role);
      const loadMs = Math.round(performance.now() - start);
      await report({ phase: "loaded", role: role.id, loadMs });
      await wait(3000);
      const renderer = player.current!;
      const render = renderer.render.bind(renderer);
      const times: number[] = [];
      const costs: number[] = [];
      let inside = 0;
      let hidden = 0;
      await report({ phase: "start", role: role.id });
      const begin = performance.now();
      renderer.render = async now => {
        await render(now);
        const end = performance.now();
        times.push(end - begin);
        costs.push(end - now);
        if (!outside()) inside++;
        if (document.hidden) hidden++;
      };
      await wait(15000);
      const duration = performance.now() - begin;
      renderer.render = render;
      const gaps = times.map((value, i) => value - (times[i - 1] ?? 0)).slice(1);
      const p95 = (values: number[]) => values.sort((a, b) => a - b)[Math.ceil(values.length * .95) - 1];
      await report({ phase: "end", role: role.id, fps: times.length * 1000 / duration,
        gap95: p95(gaps), maxGap: Math.max(0, ...gaps), slow: gaps.filter(dt => dt > 75).length,
        render95: p95(costs), inside, hidden });
      if (!times.length) throw Error("无动画帧");
    }
    for (let cycle = 0; cycle <= 5; cycle++) {
      for (const role of roles) {
        await player.select(role);
        await wait(450);
      }
      await wait(1200);
      await report({ phase: "cycle", cycle, canvases: document.querySelectorAll("canvas").length });
    }
    await player.select(roles[0]);
    await wait(5000);
    await report({ phase: "done" });
  } catch (error) {
    await report({ phase: "error", error: String(error) });
  }
}
