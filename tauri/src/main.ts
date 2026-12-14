import { mount } from "svelte";
const App = location.search === "?chat"
  ? (await import("./Chat.svelte")).default
  : (await import("./App.svelte")).default;

const target = document.getElementById("app");
if (target === null) {
  throw new Error("missing #app mount point");
}

const app = mount(App, { target });

export default app;
