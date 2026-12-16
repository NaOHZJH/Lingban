import { utils } from "pixi.js";

const wait = ms => new Promise(resolve => setTimeout(resolve, ms));

export async function run(player, endpoint, roles) {
  const send = data => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  const fish = roles.find(role => role.id === "/fish/frames.json");
  const [free, pro] = roles.filter(role => role.kind === "live2d");
  const start = performance.now();
  const initial = new Set(Object.keys(utils.TextureCache));
  let selections = 0, lost = 0;
  async function select(role) {
    await player.select(role);
    selections++;
    const current = player.current;
    current.canvas.addEventListener("webglcontextlost", () => {
      if (player.current === current) lost++;
    }, { once: true });
  }
  async function sample(stage, cycle, role) {
    const current = player.current;
    const canvases = document.querySelectorAll("canvas").length;
    const textures = Object.keys(utils.TextureCache).filter(key => !initial.has(key)).length;
    const gl = role === fish ? null : current.canvas.getContext("webgl2") || current.canvas.getContext("webgl");
    const data = { phase: "cycle", stage, cycle, role: role.id, selections, lost, textures, canvases,
      hidden: document.hidden, seconds: Math.round((performance.now()-start)/1000) };
    if (lost || canvases !== 1 || !current.canvas.isConnected ||
        (role === fish ? textures !== 0 : !textures || !gl || gl.isContextLost())) {
      throw Error(JSON.stringify(data));
    }
    await send(data);
  }
  try {
    if (!fish || !pro) throw Error("需要鱼角色和两个 Live2D 模型");
    await select(fish);
    await wait(3000);
    await sample("initial", 0, fish);
    for (let cycle = 1; cycle <= 10; cycle++) {
      for (const role of [free, free, pro, pro, fish]) {
        await select(role);
        await wait(role === fish ? 4000 : 12000);
        await sample("switch", cycle, role);
      }
    }
    for (const role of [free, pro]) {
      await select(role);
      for (let i = 1; i <= 6; i++) {
        await wait(15000);
        await sample("steady", i, role);
      }
    }
    await select(fish);
    for (let i = 1; i <= 3; i++) {
      await wait(10000);
      await sample("final", i, fish);
    }
    await send({ phase: "done", selections, lost });
  } catch (error) {
    await send({ phase: "error", error: String(error) });
  }
}
