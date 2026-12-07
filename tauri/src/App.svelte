<script lang="ts">
  import { invoke } from "@tauri-apps/api/core";

  let name = $state("");
  let message = $state("");

  async function greet(event: SubmitEvent) {
    event.preventDefault();
    message = await invoke<string>("greet", { name });
  }
</script>

<main class="container">
  <h1>灵伴 Lingban</h1>
  <p>Tauri 2 + Svelte 5 + TypeScript 脚手架已就绪。</p>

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

  button {
    padding: 8px 14px;
    font: inherit;
    cursor: pointer;
  }
</style>
