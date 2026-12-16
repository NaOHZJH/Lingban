import { invoke } from "@tauri-apps/api/core";
import { getCurrentWindow } from "@tauri-apps/api/window";
import type { Player } from "../src/lib/renderer/player";
import { scales } from "../src/lib/renderer/scale";
import { characters, size } from "../src/lib/renderer/types";

const wait = (ms: number) => new Promise(resolve => setTimeout(resolve, ms));

export async function run(player: Player, outside: () => boolean, endpoint: string) {
  const report = (data: object) => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  const flags = globalThis as typeof globalThis & { testIdle?: boolean };
  const models = characters.filter(role => role.kind === "live2d");
  const pet = getCurrentWindow();
  try {
    if (!models.length) throw Error("缺少 Live2D 模型");
    for (const role of models) {
      await player.select(role);
      const renderer = player.current!;
      const draw = renderer.render.bind(renderer);
      let frames = 0, hidden = 0, inside = 0;
      renderer.render = async now => {
        await draw(now);
        frames++;
        if (document.hidden) hidden++;
        if (!outside()) inside++;
      };
      for (const hz of [20, 10]) {
        flags.testIdle = hz === 10;
        renderer.frameInterval = () => 1000 / hz;
        for (const percent of hz === 20 ? scales : [...scales].reverse()) {
          await invoke("set_pet_scale", { percent });
          const width = size * percent / 100;
          const meta = { role: role.id, mode: hz + "fps-" + percent, hz, width };
          for (let retry = 0; retry < 3; retry++) {
            await wait(1800);
            const actual = (await pet.innerSize()).toLogical(await pet.scaleFactor());
            const { canvas } = renderer;
            if (Math.abs(actual.width-width) > 1 || Math.abs(actual.height-width) > 1 ||
                canvas.width !== width || canvas.height !== width) {
              throw Error(JSON.stringify({ meta, actual, buffer: [canvas.width, canvas.height] }));
            }
            await report({ phase: "start", ...meta });
            frames = hidden = inside = 0;
            const start = performance.now();
            await wait(8000);
            const fps = frames * 1000 / (performance.now()-start);
            const sample = { ...meta, fps, hidden, inside, frames };
            if (inside || hidden || document.hidden) {
              if (retry < 2) continue;
              throw Error("窗口隐藏或指针在内 " + JSON.stringify(sample));
            }
            await report({ phase: "end", ...sample });
            break;
          }
        }
      }
    }
    await report({ phase: "done" });
  } catch (error) {
    await report({ phase: "error", error: String(error) });
  }
}
