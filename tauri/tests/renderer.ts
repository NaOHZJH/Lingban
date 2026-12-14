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
    const { Graphics } = await import("pixi.js");
    const surface = webglSurface(document.createElement("canvas"));
    const graphic = new Graphics().beginFill(0x2244ff).drawCircle(160, 160, 75).endFill();
    surface.renderer.render(graphic);
    surface.capture();
    check(surface.hitTest(160, 160) && !surface.hitTest(5, 5), "WebGL 透明掩码");
    graphic.destroy();
    surface.destroy();
    for (const model of characters.filter(item => item.kind === "live2d")) {
      await player.select(model);
      player.current!.focus(100, 100);
      player.current!.play("click");
      player.current!.emotion("happy");
      await new Promise(resolve => setTimeout(resolve, 800));
      check(player.current!.canvas.isConnected, model.label);
    }
    check(!errors.length, "动画循环无异常 " + errors.join(", "));
  } finally {
    player.destroy();
  }
  check(!player.current, "释放播放器");
}

test().then(() => log.textContent += "\nPASS").catch(error => log.textContent += "\nFAIL " + error);
