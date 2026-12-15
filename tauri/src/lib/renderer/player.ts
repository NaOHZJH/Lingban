import { sprite } from "./sprite";
import { size, type PetRenderer } from "./types";
import type { Character } from "./catalog";

export class Player {
  current?: PetRenderer;
  private disposed = false;
  private timer = 0;
  private loading = false;

  constructor(private host: HTMLElement, private failed: (error: unknown) => void) {}

  async select(character: Character) {
    if (this.disposed || this.loading) throw Error("角色切换中");
    this.loading = true;
    let next: PetRenderer | undefined;
    try {
      const canvas = document.createElement("canvas");
      canvas.width = canvas.height = size;
      const create = character.kind === "sprite" ? sprite : (await import("./live2d")).live2d;
      next = await create(canvas, character.id);
      await next.render(performance.now());
      if (this.disposed) return;
      const previous = this.current;
      this.host.replaceChildren(canvas);
      this.current = next;
      clearTimeout(this.timer);
      this.schedule(next);
      previous?.destroy();
    } finally {
      this.loading = false;
      if (next !== this.current) next?.destroy();
    }
  }

  async focus(x: number, y: number) {
    const renderer = this.current;
    if (!renderer?.focus(x, y)) return;
    clearTimeout(this.timer);
    try {
      await renderer.render(performance.now());
      if (this.current === renderer) this.schedule(renderer);
    } catch (error) {
      if (this.current === renderer) this.failed(error);
    }
  }

  private schedule(renderer: PetRenderer) {
    const interval = renderer.frameInterval?.(performance.now()) ?? 50;
    let deadline = performance.now() + interval;
    const tick = async () => {
      try {
        await renderer.render(performance.now());
        if (this.current !== renderer) return;
        const interval = renderer.frameInterval?.(performance.now()) ?? 50;
        deadline += interval;
        if (deadline < performance.now()) deadline = performance.now() + interval;
        this.timer = window.setTimeout(tick, Math.ceil(deadline - performance.now()));
      } catch (error) {
        if (this.current === renderer) this.failed(error);
      }
    };
    this.timer = window.setTimeout(tick, interval);
  }

  destroy() {
    this.disposed = true;
    clearTimeout(this.timer);
    this.current?.destroy();
    this.current = undefined;
  }
}
