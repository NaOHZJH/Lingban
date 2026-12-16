<script lang="ts">
  import { onMount } from "svelte";
  import { invoke } from "@tauri-apps/api/core";
  import { emitTo, listen } from "@tauri-apps/api/event";
  import { getCurrentWindow } from "@tauri-apps/api/window";
  import { Player } from "../lib/renderer/player";
  import { canvasPoint, parseScale, scaleKey } from "../lib/renderer/scale";
  import { characters, selectionKey, size, type Emotion, type Status } from "../lib/renderer/types";

  let host: HTMLDivElement;
  let error = $state("");

  onMount(() => {
    let disposed = false;
    let poll = 0;
    let press: PointerEvent | undefined;
    let ignore = false;
    let outside = false;
    let single = 0;
    let dragging = false;
    const player = new Player(host, reason => {
      const current = characters.find(item => item.id === status.id);
      const fallback = characters.find(item => item.kind === "sprite");
      if (current?.kind === "live2d" && fallback && !status.loading) {
        void select(fallback.id).then(() => fail(reason));
      } else fail(reason);
    });
    const status: Status = { scale: 100, id: "", loading: false, error: "" };

    function report() {
      if (!disposed) void emitTo("settings", "character-status", status).catch(() => {});
    }

    function fail(reason: unknown) {
      if (disposed) return;
      status.error = String(reason);
      if (!player.current) error = status.error;
      console.warn(reason);
      report();
    }

    let cursorVersion = 0;
    async function resize(value: number) {
      const scale = parseScale(value);
      if (disposed || status.loading || scale === status.scale) return;
      status.loading = true;
      status.error = "";
      report();
      try {
        await invoke("set_pet_scale", { percent: scale });
        status.scale = scale;
        cursorVersion++;
        clearTimeout(poll);
        outside = false;
        void checkCursor().catch(fail);
        localStorage.setItem(scaleKey, String(scale));
      } catch (reason) {
        status.error = String(reason);
      } finally {
        status.loading = false;
        report();
      }
    }

    async function select(id: string) {
      const entry = characters.find(item => item.id === id);
      if (!entry || disposed || status.loading) return;
      status.loading = true;
      status.error = "";
      report();
      try {
        await player.select(entry);
        if (disposed) return;
        error = "";
        status.id = entry.id;
        localStorage.setItem(selectionKey, entry.id);
      } catch (reason) {
        fail(reason);
      } finally {
        status.loading = false;
        report();
      }
    }

    // 穿透后 WebView 无 mousemove，继续通过原生全局坐标恢复命中。
    async function checkCursor() {
      const version = cursorVersion;
      const [x, y] = await invoke<[number, number]>("cursor", { outside });
      if (disposed || version !== cursorVersion) return;
      const inside = x >= 0 && x < size && y >= 0 && y < size;
      outside = !inside;
      await player.focus(x, y);
      if (disposed) return;
      const renderer = player.current;
      const transparent = !press && !dragging && !!renderer && (!inside || !renderer.hitTest(x, y));
      if (transparent !== ignore) {
        await invoke("passthrough", { ignore: transparent });
        ignore = transparent;
      }
      if (disposed || version !== cursorVersion) return;
      poll = window.setTimeout(() => void checkCursor().catch(fail), inside ? 24 : 1);
    }

    function down(event: PointerEvent) {
      if (event.button !== 0) return;
      press = event;
      host.setPointerCapture(event.pointerId);
    }

    function move(event: PointerEvent) {
      if (!press || !(event.buttons & 1)) return;
      if (Math.hypot(event.screenX - press.screenX, event.screenY - press.screenY) < 4
          && event.timeStamp - press.timeStamp < 250) return;
      press = undefined;
      dragging = true;
      clearTimeout(single);
      single = 0;
      player.current?.play("drag");
      void getCurrentWindow().startDragging().catch(fail).finally(() => dragging = false);
    }

    function up(event: PointerEvent) {
      if (!press) return;
      press = undefined;
      if (single) {
        clearTimeout(single);
        single = 0;
        void invoke("show_chat", { visible: true }).catch(fail);
      } else {
        const target = player.current;
        const point = canvasPoint(event.clientX, event.clientY, host.getBoundingClientRect(), size);
        single = window.setTimeout(() => {
          single = 0;
          if (target && target === player.current) target.play("click", ...point);
        }, 280);
      }
    }

    function cancel() { press = undefined; }
    function menu(event: MouseEvent) {
      event.preventDefault();
      void invoke("pet_menu").catch(fail);
    }

    const subscriptions = [
      listen<number>("set-pet-scale", e => void resize(e.payload)),
      listen<string>("select-character", e => void select(e.payload)),
      listen("query-character", report),
      listen<Emotion>("pet-emotion", e => player.current?.emotion(e.payload)),
    ];

    async function load() {
      let saved: string | null = null;
      try { await resize(parseScale(localStorage.getItem(scaleKey))); } catch (e) { console.warn(e); }
      try { saved = localStorage.getItem(selectionKey); } catch (e) { console.warn(e); }
      const fish = "/fish/frames.json";
      const preferred = characters.find(item => item.id === saved)?.id ?? fish;
      await select(preferred);
      if (!player.current) {
        const reason = status.error;
        for (const item of characters) {
          if (item.id !== preferred && item.kind === "sprite") await select(item.id);
          if (player.current) break;
        }
        if (reason) { status.error = reason; report(); }
      }
      if (!player.current) throw Error(status.error || "未找到角色素材");
    }

    host.addEventListener("pointerdown", down);
    host.addEventListener("pointermove", move);
    host.addEventListener("pointerup", up);
    host.addEventListener("pointercancel", cancel);
    host.addEventListener("contextmenu", menu);
    void load().catch(fail);
    void checkCursor().catch(fail);
    return () => {
      disposed = true;
      clearTimeout(poll);
      clearTimeout(single);
      subscriptions.forEach(async sub => (await sub)());
      host.removeEventListener("pointerdown", down);
      host.removeEventListener("pointermove", move);
      host.removeEventListener("pointerup", up);
      host.removeEventListener("pointercancel", cancel);
      host.removeEventListener("contextmenu", menu);
      player.destroy();
    };
  });
</script>

<svelte:window onkeydown={(e) => { if (e.key === "Escape") void invoke("show_chat", {visible:false}); }} />
<div bind:this={host}></div>
{#if error}<p>{error}</p>{/if}

<style>
  :global(html, body) { margin: 0; overflow: hidden; background: transparent; user-select: none; }
  div, div :global(canvas) { width: 100vw; height: 100vh; }
  div :global(canvas) { display: block; touch-action: none; }
  p { position: fixed; inset: 8px; background: white; color: #b00020; pointer-events: none; }
</style>
