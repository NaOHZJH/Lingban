<script lang="ts">
  import { onMount } from "svelte";

  let canvas: HTMLCanvasElement | undefined = $state();
  let error = $state("");

  const canvasSize = 320;
  const frameMs = 100;
  // 测试素材：assets/fish；恢复默认素材时改回 "default"。
  const assetRoot = "/fish";

  onMount(() => {
    let disposed = false;
    let raf = 0;
    const bitmaps: ImageBitmap[] = [];

    const draw = (bitmap: ImageBitmap) => {
      if (!canvas) return;
      const context = canvas.getContext("2d");
      if (!context) return;
      context.clearRect(0, 0, canvas.width, canvas.height);
      const scale = Math.min(canvas.width / bitmap.width, canvas.height / bitmap.height);
      const width = bitmap.width * scale;
      const height = bitmap.height * scale;
      context.drawImage(
        bitmap,
        (canvas.width - width) / 2,
        (canvas.height - height) / 2,
        width,
        height,
      );
    };

    const load = async () => {
      try {
        const manifestResponse = await fetch(`${assetRoot}/frames.json`);
        if (!manifestResponse.ok) {
          throw new Error(`frames.json HTTP ${manifestResponse.status}`);
        }
        const manifest = (await manifestResponse.json()) as {
          actions: Record<string, string[]>;
        };
        // fish 这类素材没有 idle，按 rest → walk → drag 回退（与 C++ 客户端一致）。
        const action = ["idle", "rest", "walk", "drag"].find(
          (name) => (manifest.actions[name]?.length ?? 0) > 0,
        );
        if (!action) {
          throw new Error("没有可用动作");
        }
        const frames = manifest.actions[action];

        for (const frame of frames) {
          const response = await fetch(`${assetRoot}/appearance/${action}/${frame}`);
          if (!response.ok) {
            throw new Error(`${frame} HTTP ${response.status}`);
          }
          bitmaps.push(await createImageBitmap(await response.blob()));
        }

        if (disposed) return;
        let index = 0;
        let last = performance.now();
        const tick = (now: number) => {
          if (disposed) return;
          if (now - last >= frameMs) {
            last = now;
            index = (index + 1) % bitmaps.length;
          }
          draw(bitmaps[index]);
          raf = requestAnimationFrame(tick);
        };
        draw(bitmaps[0]);
        raf = requestAnimationFrame(tick);
      } catch (reason) {
        error = reason instanceof Error ? reason.message : String(reason);
      }
    };

    void load();

    return () => {
      disposed = true;
      cancelAnimationFrame(raf);
      for (const bitmap of bitmaps) bitmap.close();
    };
  });
</script>

<canvas bind:this={canvas} width={canvasSize} height={canvasSize}></canvas>

{#if error}
  <p class="error">素材加载失败：{error}</p>
{/if}

<style>
  :global(html, body) {
    margin: 0;
    width: 100%;
    height: 100%;
    overflow: hidden;
    background: transparent;
  }

  canvas {
    display: block;
    width: 100vw;
    height: 100vh;
  }

  .error {
    position: fixed;
    inset: 8px;
    margin: 0;
    padding: 8px;
    border-radius: 8px;
    background: rgb(255 255 255 / 85%);
    color: #b00020;
    font: 12px -apple-system, BlinkMacSystemFont, sans-serif;
  }
</style>
