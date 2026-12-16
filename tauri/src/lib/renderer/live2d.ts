import { createBatch } from "./batch";
import { Live2DActivity } from "./activity";
import { bindParameters } from "./parameters";
import { assetPath } from "./catalog";
import { size, type PetRenderer } from "./types";

// Texture.fromURL shares the same object while the old and new canvases overlap.
const owners = new WeakMap<object, number>();

const core = "/_runtime/live2dcubismcore.min.js";

async function loadCore() {
  if ("Live2DCubismCore" in window) return;
  await new Promise<void>((resolve, reject) => {
    const script = document.createElement("script");
    const fail = () => {
      script.remove();
      reject(Error("缺少或无法加载 Cubism Core，请检查 assets" + core));
    };
    script.src = core;
    script.onload = () => "Live2DCubismCore" in window ? resolve() : fail();
    script.onerror = fail;
    document.head.append(script);
  });
}

export async function live2d(canvas: HTMLCanvasElement, url: string): Promise<PetRenderer> {
  await loadCore();
  // 插件在模块初始化时读取全局 Core，必须在脚本加载完成之后导入。
  const [{ Cubism4InternalModel, Live2DModel, Cubism4ModelSettings, MotionPriority }, { webglSurface }] =
    await Promise.all([import("pixi-live2d-display/cubism4"), import("./webgl")]);
  const response = await fetch(url);
  if (!response.ok) throw Error("无法读取 " + url);
  const json = await response.json();
  if (!Cubism4ModelSettings.isValidJSON(json)) throw Error("模型缺少 Moc 或纹理引用");
  const settings = new Cubism4ModelSettings({ ...json, url });
  settings.resolveURL = file => assetPath(url, file);
  settings.replaceFiles(file => { assetPath(url, file); return file; });

  const motions = settings.motions ?? {};
  const groups = Object.keys(motions).filter(name => motions[name].length);
  const group = (name: string) => groups.find(key => key.toLowerCase() === name.toLowerCase());
  const surface = webglSurface(canvas);
  let dispose: (() => void) | undefined;
  try {
    const model = await Live2DModel.from(settings, {
      autoInteract: false, autoUpdate: false, idleMotionGroup: group("idle") ?? group("rest"),
    });
    const textures = new Set(model.textures);
    for (const texture of textures) owners.set(texture, (owners.get(texture) ?? 0) + 1);
    dispose = () => {
      model.destroy();
      for (const texture of textures) {
        const remaining = owners.get(texture)! - 1;
        if (remaining > 0) owners.set(texture, remaining);
        else {
          owners.delete(texture);
          texture.destroy(true);
        }
      }
      dispose = undefined;
    };
    if (model.internalModel instanceof Cubism4InternalModel) bindParameters(model.internalModel);
    const scale = size / Math.max(model.width, model.height);
    if (!Number.isFinite(scale)) {
      throw Error("Live2D 模型尺寸无效");
    }
    model.anchor.set(0.5);
    model.position.set(size / 2);
    model.scale.set(scale);
    const activity = new Live2DActivity();
    function frameInterval(now: number) {
      const state = model.internalModel.motionManager.state;
      return activity.interval(now, state.currentPriority > MotionPriority.IDLE ||
        state.reservePriority > MotionPriority.IDLE);
    }
    const internal = model.internalModel;
    if (internal instanceof Cubism4InternalModel) {
      const batch = createBatch(internal.renderer);
      const draw = internal.draw.bind(internal);
      const interaction = surface.renderer.plugins.interaction;
      const originalTicker = interaction?.useSystemTicker;
      internal.draw = gl => {
        const idle = frameInterval(performance.now()) > 50;
        // Only this canvas. Global cursor polling remains available to wake the pet.
        if (originalTicker && interaction.useSystemTicker === idle) interaction.useSystemTicker = !idle;
        if (idle) batch(() => draw(gl));
        else draw(gl);
      };
    }
    let last = performance.now();
    function motion(names: string[]) {
      const key = names.map(group).find(Boolean);
      if (key) void model.motion(key, undefined, MotionPriority.FORCE).catch(console.warn);
    }
    return {
      canvas,
      frameInterval,
      async render(now) {
        model.update(Math.max(0, Math.min(120, now - last)));
        last = now;
        const width = canvas.clientWidth;
        if (width && width !== canvas.width) {
          surface.renderer.resolution = width / size;
          surface.renderer.resize(size, size);
        }
        surface.renderer.render(model);
        if (surface.renderer.gl.isContextLost()) throw Error("WebGL 上下文已丢失");
        if (activity.shouldCapture()) surface.capture();
      },
      play(action, x = size / 2, y = size / 2) {
        activity.interact(performance.now());
        if (action === "drag") return motion(["drag", "Flick"]);
        const areas = model.hitTest(x, y);
        motion([...areas.map(area => "Tap" + area), "click", "TapBody", "Tap"]);
      },
      emotion(value) {
        activity.interact(performance.now());
        const match = settings.expressions?.find(e => e.Name.toLowerCase() === value);
        if (match) void model.expression(match.Name).catch(console.warn);
        else {
          model.internalModel.motionManager.expressionManager?.resetExpression();
          motion([value]);
        }
      },
      focus(x, y) {
        const inside = x >= 0 && y >= 0 && x < size && y < size;
        if (inside) model.focus(x, y);
        else model.internalModel.focusController.focus(0, 0);
        return activity.focus(inside, performance.now());
      },
      hitTest: surface.hitTest,
      destroy() {
        dispose?.();
        surface.destroy();
      },
    };
  } catch (error) {
    dispose?.();
    surface.destroy();
    throw error;
  }
}
