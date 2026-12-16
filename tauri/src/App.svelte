<script lang="ts">
  import { invoke } from "@tauri-apps/api/core";

  import { onMount } from "svelte";
  import { listen, emitTo } from "@tauri-apps/api/event";
  import { scales } from "./lib/renderer/scale";
  import { characters, type Status } from "./lib/renderer/types";

  let status = $state<Status>({ scale: 100, id: "", loading: true, error: "" });
  onMount(() => {
    const subscription = listen<Status>("character-status", e => status = e.payload);
    void subscription.then(() => emitTo("pet", "query-character"));
    return () => void subscription.then(stop => stop());
  });

  let name = $state("");
  let message = $state("");

  async function greet(event: SubmitEvent) {
    event.preventDefault();
    message = await invoke<string>("greet", { name });
  }
</script>

<main class="container">
  <h1>灵伴 Lingban</h1>
  <h2>桌宠角色</h2>
  <div class="characters">
    {#each characters as item}
      <button disabled={status.loading || status.id === item.id}
        onclick={() => emitTo("pet", "select-character", item.id)}>
        {item.label}{item.id === status.id ? "（当前）" : ""}
      </button>
    {/each}
  </div>
  {#if status.loading}<p>正在加载角色…</p>{/if}
  {#if status.error}<p role="alert">{status.error}</p>{/if}
  <h2>桌宠大小</h2>
  <div class="characters" role="group" aria-label="桌宠大小">
    {#each scales as scale}
      <button disabled={status.loading} aria-pressed={status.scale === scale}
        onclick={() => emitTo("pet", "set-pet-scale", scale)}>{scale}%</button>
    {/each}
  </div>
  <h2>IPC 验证</h2>

  <form class="row" onsubmit={greet}>
    <input placeholder="输入名字" bind:value={name} />
    <button type="submit">测试 Tauri 命令</button>
  </form>

  {#if message}
    <p>{message}</p>
  {/if}
</main>

<style>
  :global(html, body) {
    margin: 0;
    height: 100%;
    background: #f6f7fb;
    color: #1f2430;
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif;
  }

  .container {
    max-width: 560px;
    margin: 0 auto;
    padding: 48px 24px;
  }

  h1 {
    margin: 0 0 12px;
    font-size: 28px;
  }

  .characters { display: flex; gap: 8px; flex-wrap: wrap; }
  [role="alert"] { color: #a52238; overflow-wrap: anywhere; }

  .row {
    display: flex;
    gap: 8px;
    margin-top: 24px;
  }

  input {
    flex: 1;
    padding: 8px 10px;
    font: inherit;
  }

  button[aria-pressed="true"] { background: #284a96; color: white; }

  button {
    padding: 8px 14px;
    font: inherit;
    cursor: pointer;
  }
</style>
