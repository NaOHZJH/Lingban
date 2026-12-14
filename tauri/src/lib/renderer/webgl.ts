import { Renderer } from "pixi.js";
import { size } from "./types";

// 在 WebGL 绘制后立即缩小复制，避免在每次鼠标轮询时同步读取 GPU 帧缓冲。
export function webglSurface(canvas: HTMLCanvasElement) {
  const mask = document.createElement("canvas");
  mask.width = mask.height = size / 2;
  const alpha = mask.getContext("2d");
  if (!alpha) throw Error("无法创建命中掩码");
  const renderer = new Renderer({
    view: canvas, width: size, height: size, backgroundAlpha: 0,
    antialias: true, clearBeforeRender: true,
  });
  return {
    renderer,
    capture() {
      if (renderer.gl.isContextLost()) throw Error("WebGL 上下文已丢失");
      alpha.clearRect(0, 0, mask.width, mask.height);
      alpha.drawImage(canvas, 0, 0, mask.width, mask.height);
    },
    hitTest(x: number, y: number) {
      return alpha.getImageData(Math.floor(x / 2), Math.floor(y / 2), 1, 1).data[3] >= 20;
    },
    destroy() { renderer.destroy(false); },
  };
}
