import { Player } from "../src/lib/renderer/player";
import { characters } from "../src/lib/renderer/types";

const log = document.getElementById("result")!;
const host = document.getElementById("host")!;
function check(ok: unknown, message: string) {
  if (!ok) throw Error(message);
  log.textContent += "\n✓ " + message;
}

async function test() {
  const errors: unknown[] = [];
  const player = new Player(host, error => errors.push(error));
  try {
    for (const folder of ["fish", "default", "fish"]) {
      const previous = player.current;
      await player.select(characters.find(item => item.id === "/" + folder + "/frames.json")!);
      const current = player.current!;
      check(current !== previous && host.children.length === 1, folder + " 切换画布");
      check(!current.hitTest(0, 0) && current.hitTest(160, 160), folder + " 透明命中");
      current.play("click");
      await new Promise(resolve => setTimeout(resolve, 120));
      current.play("drag");
      await new Promise(resolve => setTimeout(resolve, 120));
    }
    const old = player.current;
    let failure = "";
    try {
      await player.select({ id: "/missing/test.model3.json", kind: "live2d", label: "missing" });
    } catch (error) { failure = String(error); }
    check(failure && old === player.current && old!.canvas.isConnected, "失败保留旧角色 " + failure);
    const { webglSurface } = await import("../src/lib/renderer/webgl");
    const { Graphics, utils } = await import("pixi.js");
    const surface = webglSurface(document.createElement("canvas"));
    const graphic = new Graphics().beginFill(0x2244ff).drawCircle(160, 160, 75).endFill();
    surface.renderer.render(graphic);
    surface.capture();
    check(surface.hitTest(160, 160) && !surface.hitTest(5, 5), "WebGL 透明掩码");
    graphic.destroy();
    surface.destroy();
    for (const model of characters.filter(item => item.kind === "live2d")) {
      const before = new Set(Object.values(utils.TextureCache));
      const started = performance.now();
      await player.select(model);
      const elapsed = Math.round(performance.now() - started);
      const current = player.current!;
      const coverage = (target = current) => {
        let hits = 0;
        for (let y = 4; y < 320; y += 8) {
          for (let x = 4; x < 320; x += 8) {
            if (target.hitTest(x, y)) hits++;
          }
        }
        return hits;
      };
      await player.focus(-1, -1);
      await new Promise(resolve => setTimeout(resolve, 180));
      const render = current.render.bind(current);
      let refreshes = 0;
      current.render = async now => { refreshes++; await render(now); };
      await player.focus(100, 100);
      await player.focus(100, 100);
      current.render = render;
      check(refreshes === 1 && coverage() > 0 && !current.hitTest(0, 0),
        model.label + " 重新进入补绘一次并刷新透明掩码");
      player.current!.play("click");
      player.current!.emotion("happy");
      await new Promise(resolve => setTimeout(resolve, 800));
      const hits = coverage();
      check(current.canvas.isConnected && hits > 0 && hits < 1600,
        model.label + " 首帧 " + elapsed + " ms，命中 " + hits + "/1600");
      for (const width of [160, 240, 400, 480, 320]) {
        current.canvas.style.width = width + "px";
        current.canvas.style.height = width + "px";
        await current.render(performance.now());
        const count = coverage();
        check(current.canvas.width === width && current.canvas.height === width &&
          !current.hitTest(0, 0) && count > hits * .55 && count < hits * 1.45,
          model.label + " " + width + "px 命中 " + count + "/1600");
      }
      current.play("drag");
      await new Promise(resolve => setTimeout(resolve, 500));
      check(coverage() > 0, "拖动后保持可见");
      const textures = Object.values(utils.TextureCache).filter(t => !before.has(t));
      check(textures.length > 0, "模型纹理已缓存");
      await player.select(model);
      const reloaded = player.current!;
      await new Promise(resolve => setTimeout(resolve, 350));
      check(textures.every(t => t.valid && Object.values(utils.TextureCache).includes(t)),
        "重载后共享纹理仍有效");
      check(!current.canvas.isConnected && reloaded.canvas.isConnected &&
        coverage(reloaded) > 0 && !reloaded.hitTest(0, 0),
        model.label + " 重载后角色可见且边缘透明");
      await player.select(characters.find(item => item.id === "/fish/frames.json")!);
      check(textures.every(t => !Object.values(utils.TextureCache).includes(t)), "最后一个使用者退出后移除纹理缓存");
      check(!reloaded.canvas.isConnected && host.children.length === 1, "切回 PNG");
    }
    check(!errors.length, "动画循环无异常 " + errors.join(", "));
  } finally {
    player.destroy();
  }
  check(!player.current, "释放播放器");
}

test().then(() => log.textContent += "\nPASS").catch(error => log.textContent += "\nFAIL " + error);
