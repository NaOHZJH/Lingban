import { mount } from "svelte";
import Pet from "./Pet.svelte";

const target = document.getElementById("app");
if (target === null) {
  throw new Error("missing #app mount point");
}

const app = mount(Pet, { target });

export default app;
