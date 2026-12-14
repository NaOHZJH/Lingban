import { readdirSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { catalog } from "./src/lib/renderer/catalog.ts";
import { defineConfig } from "vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";

const assets = fileURLToPath(new URL("../assets/", import.meta.url));
const entries = readdirSync(assets, { withFileTypes: true })
  .filter(dir => dir.isDirectory())
  .flatMap(dir => readdirSync(join(assets, dir.name), { withFileTypes: true })
    .filter(file => file.isFile()).map(file => dir.name + "/" + file.name));

export default defineConfig({
  define: { __CHARACTERS__: JSON.stringify(catalog(entries)) },
  plugins: [svelte()],
  // Keep the terminal readable when Rust reports errors.
  clearScreen: false,
  // Serve the repository-level default assets as /default/... in dev and dist.
  publicDir: "../assets",
  server: {
    // Tauri expects a fixed port; fail if it is unavailable.
    port: 1420,
    strictPort: true,
    watch: {
      ignored: ["**/src-tauri/**"],
    },
  },
  build: {
    rollupOptions: {
      input: {
        index: "index.html",
        pet: "pet.html",
      },
    },
  },
});
