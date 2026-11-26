import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [
    cloudflareTest({
      wrangler: { configPath: "./wrangler.toml" },
      miniflare: {
        // Test-only values; real ones come from `wrangler secret put` / [vars].
        bindings: {
          GH_OWNER: "test-owner",
          GH_REPO: "test-repo",
          GH_TOKEN: "test-token-not-real",
          RATE_LIMIT_KEY: "0123456789abcdef0123456789abcdef",
        },
      },
    }),
  ],
});
