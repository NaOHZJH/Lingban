import { defineConfig } from "vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";

// https://vite.dev/config/
export default defineConfig({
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
