// Isolate scheduled work on a single model. No changes to the shared Pixi ticker.
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
export async function run(player, outside, resumeCursor, endpoint, role, focused) {
  const report = data => fetch(endpoint, { method: "POST", body: JSON.stringify(data) });
  try {
    if (!role) throw Error("缺少测试模型");
    await player.select(role);
    const renderer = player.current;
    const focus = player.focus.bind(player);
    const draw = renderer.render.bind(renderer);
    const interaction = globalThis.testInteraction;
    let frames = 0, inside = 0, hidden = 0;
    let mode;
    renderer.frameInterval = () => 50;
    renderer.render = async now => {
      if (mode.startsWith("active") || mode.startsWith("deep")) await draw(now);
      frames++;
    };
    const monitor = setInterval(() => {
      if (!outside()) inside++;
      if (document.hidden) hidden++;
    }, 250);
    let running = true;
    const modes = focused ? ["paused", "pausedNoTicker", "activeNoTicker", "active", "active", "activeNoTicker",
      "deep", "deepNoTicker", "deepNoTicker", "deep", "pausedNoTicker", "paused"] :
      ["active", "paused", "noTimer", "noCursor", "quiet", "noCursor",
        "noTimer", "paused", "pausedNoTicker", "activeNoTicker", "active"];
    for (mode of modes) {
      globalThis.allowBatch = mode.startsWith("deep");
      renderer.frameInterval = () => globalThis.allowBatch ? 100 : 50;
      const stop = mode === "noCursor" || mode === "quiet";
      const timer = !stop && mode !== "noTimer";
      interaction.useSystemTicker = !["quiet", "pausedNoTicker", "activeNoTicker", "deepNoTicker"].includes(mode);
      if (globalThis.stopCursor && !stop) {
        globalThis.stopCursor = false;
        void resumeCursor();
      }
      globalThis.stopCursor = stop;
      player.focus = timer ? focus : async () => {};
      if (!timer) clearTimeout(player.timer);
      if (!running && timer) player.schedule(renderer);
      running = timer;
      await wait(1800);
      for (let retry = 0; retry < 3; retry++) {
        // Reject background timer throttling. Give the desktop time to become visible.
        for (let i = 0; i < 30 && document.hidden; i++) await wait(1000);
        if (document.hidden) throw Error("窗口隐藏，无法测量前台开销");
        await report({ phase: "start", mode, role: role.id });
        frames = inside = hidden = 0;
        await wait(8000);
        if (hidden || document.hidden || inside || (timer && frames < (globalThis.allowBatch ? 75 : 150))) {
          if (retry < 2) continue;
          throw Error("采样被遮挡或悬停干扰 " + JSON.stringify({mode, frames, inside, hidden}));
        }
        if (!timer && frames) throw Error("定时器未停止");
        await report({ phase: "end", mode, role: role.id, frames, inside, hidden, ticker: interaction.useSystemTicker });
        break;
      }
    }
    clearInterval(monitor);
    await report({ phase: "done" });
  } catch (error) {
    await report({ phase: "error", error: String(error) });
  }
}
