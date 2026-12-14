import { Frames } from "./frames";
import { assetPath, idleAction } from "./catalog";
import { size, type PetRenderer } from "./types";

const frameMs = 50;

export async function sprite(canvas: HTMLCanvasElement, url: string): Promise<PetRenderer> {
  const context = canvas.getContext("2d");
  if (!context) throw Error("无法创建 Canvas 2D");
  const response = await fetch(url);
  if (!response.ok) throw Error("无法读取 " + url);
  const actions: Record<string, string[]> = (await response.json()).actions;
  if (!actions || Object.values(actions).some(list =>
    !Array.isArray(list) || list.some(file => typeof file !== "string"))) {
    throw Error("frames.json 动作清单无效");
  }
  const idle = idleAction(actions);
  const cache = new Frames();
  let action = idle;
  let start = performance.now();
  let previous: ImageBitmap | undefined;
  let fade: ImageBitmap | undefined;
  let disposed = false;

  function play(names: string[]) {
    const name = names.find(key => actions[key]?.length);
    if (!name) return;
    fade = previous;
    action = name;
    start = performance.now();
  }

  function draw(image: ImageBitmap, alpha: number) {
    const scale = size / Math.max(image.width, image.height);
    const w = image.width * scale, h = image.height * scale;
    context!.globalAlpha = alpha;
    context!.drawImage(image, (size - w) / 2, (size - h) / 2, w, h);
  }

  return {
    canvas,
    async render(now) {
      if (action !== idle && now - start >= actions[action].length * frameMs) play([idle]);
      const frames = actions[action];
      const index = Math.max(0, Math.floor((now - start) / frameMs));
      const path = (offset: number) => assetPath(url,
        "appearance/" + action + "/" + frames[(index + offset) % frames.length]);
      const current = cache.get(path(0));
      for (let i = 1; i <= 4; i++) void cache.get(path(i)).catch(() => {});
      const image = await current;
      if (disposed) return;
      context.clearRect(0, 0, size, size);
      if (fade?.width && index < 2) {
        const alpha = (index + 1) / 3;
        draw(fade, 1 - alpha);
        draw(image, alpha);
      } else draw(image, 1);
      previous = image;
    },
    play: name => play(name === "click" ? ["click", "eat", "walk"] : ["drag", idle]),
    emotion: name => play([name]),
    focus() {},
    hitTest: (x, y) => context.getImageData(Math.floor(x), Math.floor(y), 1, 1).data[3] >= 20,
    destroy() { disposed = true; cache.close(); },
  };
}
