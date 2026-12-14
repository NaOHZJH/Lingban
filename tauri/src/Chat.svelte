<script lang="ts">
  import { onMount } from "svelte";
  import { invoke } from "@tauri-apps/api/core";
  import { listen } from "@tauri-apps/api/event";

  let field: HTMLTextAreaElement;
  let text = $state("");
  let answer = $state("");
  let busy = $state(false);
  let stopping = $state(false);
  let ready = $state(false);
  type Reply = { type: string; payload: { text?: string; status?: string; message?: string } };

  onMount(() => {
    field.focus();
    const listeners = [
      listen("focus-input", () => field.focus()),
      listen<Reply>("chat-event", ({payload: event}) => {
        if (event.type === "text_delta" && !stopping) answer += event.payload.text ?? "";
        if (event.type === "error") answer = event.payload.message ?? "请求失败";
        if (event.payload.status === "cancelled") answer += "（已停止）";
      }),
    ];
    void Promise.all(listeners).then(() => ready = true);
    return () => listeners.forEach(async (handle) => (await handle)());
  });

  async function send() {
    if (busy || !ready || !text.trim()) return;
    busy = true;
    stopping = false;
    answer = "";
    const message = text.trim();
    try {
      await invoke("send_chat", { text: message });
      if (text.trim() === message) text = "";
    } catch (error) {
      answer = String(error);
    } finally {
      busy = false;
    }
  }

  function keydown(e: KeyboardEvent) {
    if (e.isComposing || e.keyCode === 229) return;
    if (e.key === "Escape") void hide();
    if (e.key !== "Enter") return;
    e.preventDefault();
    if (e.ctrlKey) {
      field.setRangeText("\n", field.selectionStart, field.selectionEnd, "end");
      text = field.value;
    } else void send();
  }

  const hide = () => invoke("show_chat", { visible: false });
</script>

<svelte:window onkeydown={keydown} />
<main>
  <div aria-live="polite">{answer || (busy ? "正在回复…" : "Enter 发送 · Ctrl + Enter 换行 · Esc 收起")}</div>
  <textarea bind:this={field} bind:value={text} aria-label="输入消息" placeholder="和灵伴聊聊…" ></textarea>
  <footer>
    <button onclick={hide}>收起</button>
    {#if busy}
      <button disabled={stopping} onclick={() => { stopping = true; void invoke("cancel_chat"); }}>停止</button>
    {:else}
      <button disabled={!ready || !text.trim()} onclick={send}>发送</button>
    {/if}
  </footer>
</main>

<style>
  :global(body) { margin: 0; font: 13px system-ui; color: #273653; }
  main { background: #f5f9fffa; border: 1px solid #c2cfde; border-radius: 18px; padding: 10px 14px; }
  div { height: 57px; white-space: pre-wrap; overflow: auto; overflow-wrap: anywhere; }
  textarea { width: 100%; height: 53px; resize: none; box-sizing: border-box; font: inherit;
    background: white; border: 1px solid #bbcce2; border-radius: 8px; padding: 6px; }
  footer { display: flex; justify-content: space-between; margin-top: 5px; }
  button { border: none; padding: 5px 14px; border-radius: 14px; background: #285a8d; color: white; }
  button:first-child { background: transparent; color: #435774; }
  button:disabled { opacity: .55; }
</style>
