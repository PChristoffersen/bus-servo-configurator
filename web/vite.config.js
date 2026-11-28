import { defineConfig, loadEnv } from "vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";
import { viteSingleFile } from "vite-plugin-singlefile";

export default defineConfig(({ mode }) => {
  const env = loadEnv(mode, process.cwd(), "VITE_");
  const wsProxyTarget = process.env.VITE_WS_PROXY_TARGET || env.VITE_WS_PROXY_TARGET || "ws://192.168.4.1";

  return {
    base: "",
    plugins: [svelte(), viteSingleFile()],
    server: {
      host: "0.0.0.0",
      proxy: {
        "/api": {
          target: wsProxyTarget.replace(/^ws:/, "http:").replace(/^wss:/, "https:"),
          changeOrigin: true
        },
        "/ws": {
          target: wsProxyTarget,
          ws: true
        }
      }
    },
    build: {
      assetsInlineLimit: 10000000,
      cssCodeSplit: false,
      outDir: "dist",
      emptyOutDir: true
    }
  };
});