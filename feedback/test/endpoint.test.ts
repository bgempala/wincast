import { listDurableObjectIds, runInDurableObject } from "cloudflare:test";
import { afterEach, describe, expect, it, vi } from "vitest";
import { MAX_BODY_BYTES } from "../src/issue";
import {
  b64,
  call,
  DMP_B64,
  listReportObjects,
  mockGitHub,
  nextIp,
  PNG_B64,
  post,
  testEnv,
  validReport,
} from "./helpers";

afterEach(() => {
  vi.restoreAllMocks();
});

const ID_RE = /^WC-[23456789ABCDEFGHJKMNPQRSTVWXYZ]{6}$/;

describe("routing", () => {
  it("GET /v1/health returns 200", async () => {
    const res = await call(new Request("https://feedback.test/v1/health"));
    expect(res.status).toBe(200);
    expect(await res.json()).toEqual({ ok: true });
  });

  it("returns 405 for other methods", async () => {
    const r1 = await call(new Request("https://feedback.test/v1/report", { method: "GET" }));
    expect(r1.status).toBe(405);
    expect(r1.headers.get("allow")).toBe("POST");
    const r2 = await call(new Request("https://feedback.test/v1/report", { method: "PUT", body: "{}" }));
    expect(r2.status).toBe(405);
    const r3 = await call(new Request("https://feedback.test/v1/health", { method: "POST", body: "{}" }));
    expect(r3.status).toBe(405);
  });

  it("returns 404 for unknown paths", async () => {
    expect((await call(new Request("https://feedback.test/"))).status).toBe(404);
    expect((await call(new Request("https://feedback.test/v1/report/x", { method: "POST" }))).status).toBe(404);
  });
});

describe("POST /v1/report validation", () => {
  it("requires application/json", async () => {
    mockGitHub();
    const res = await post(validReport(), { contentType: "text/plain" });
    expect(res.status).toBe(400);
  });

  it("accepts a charset parameter on the content type", async () => {
    mockGitHub();
    const res = await post(validReport(), { contentType: "application/json; charset=utf-8" });
    expect(res.status).toBe(201);
  });

  it("tolerates a UTF-8 BOM (PowerShell 5.1 Out-File writes one)", async () => {
    mockGitHub();
    const res = await post(null, { rawBody: "﻿" + JSON.stringify(validReport()) });
    expect(res.status).toBe(201);
  });

  it("rejects bodies that are not valid UTF-8", async () => {
    mockGitHub();
    const bytes = new TextEncoder().encode(JSON.stringify(validReport({ text: "XX" })));
    const i = bytes.indexOf(0x58);
    bytes[i] = 0xff;
    const res = await post(null, { rawBody: bytes });
    expect(res.status).toBe(400);
  });

  it("rejects invalid JSON without echoing it", async () => {
    const { calls } = mockGitHub();
    const res = await post(null, { rawBody: '{"schema":1, MARKER_xyz' });
    expect(res.status).toBe(400);
    expect(await res.text()).not.toContain("MARKER_xyz");
    expect(calls).toHaveLength(0);
  });

  it("rejects schema problems with 400 and never reflects input", async () => {
    const { calls } = mockGitHub();
    const res = await post({ ...validReport({ text: "<script>MARKER_abc</script>" }), MARKER_key: "MARKER_val" });
    expect(res.status).toBe(400);
    const text = await res.text();
    expect(text).not.toContain("MARKER");
    expect(JSON.parse(text)).toHaveProperty("error");
    expect(calls).toHaveLength(0);
  });

  it("returns 413 when Content-Length is over 3 MB", async () => {
    const { calls } = mockGitHub();
    const res = await post(null, { rawBody: "x".repeat(3 * 1024 * 1024 + 1) });
    expect(res.status).toBe(413);
    expect(calls).toHaveLength(0);
  });

  it("returns 413 for an oversize streamed body without Content-Length", async () => {
    mockGitHub();
    const chunk = new Uint8Array(512 * 1024).fill(0x20);
    let sent = 0;
    const stream = new ReadableStream<Uint8Array>({
      pull(controller) {
        if (sent >= 7) return controller.close();
        sent++;
        controller.enqueue(chunk);
      },
    });
    const res = await call(
      new Request("https://feedback.test/v1/report", {
        method: "POST",
        headers: { "content-type": "application/json", "cf-connecting-ip": nextIp() },
        body: stream,
        duplex: "half",
      } as RequestInit),
    );
    expect(res.status).toBe(413);
  });

  it("returns 413 when attachments exceed 2 MB decoded", async () => {
    const { calls } = mockGitHub();
    const big = "A".repeat(Math.ceil((2 * 1024 * 1024) / 3) * 4 + 4);
    const res = await post(validReport({ attachments: [{ name: "a.dmp", type: "application/x-dmp", data_base64: big }] }));
    expect(res.status).toBe(413);
    expect(calls).toHaveLength(0);
  });

  it("returns 503 until the deployment is configured", async () => {
    mockGitHub();
    const res = await post(validReport(), { env: { GH_OWNER: "REPLACE_WITH_GITHUB_OWNER" } });
    expect(res.status).toBe(503);
    const res2 = await post(validReport(), { env: { GH_TOKEN: "" } });
    expect(res2.status).toBe(503);
  });
});

describe("POST /v1/report success", () => {
  it("stores attachments in R2 and opens a GitHub issue", async () => {
    const { calls } = mockGitHub();
    const res = await post(
      validReport({
        email: "reporter@example.com",
        diagnostics: { log: "boot ok\nhotkey registered", settings: { theme: "dark" } },
        attachments: [
          { name: "C:\\Users\\me\\screen shot.png", type: "image/png", data_base64: PNG_B64 },
          { name: "Wincast.dmp", type: "application/x-dmp", data_base64: DMP_B64 },
          { name: "notes", type: "text/plain", data_base64: b64("hello") },
        ],
      }),
    );
    expect(res.status).toBe(201);
    const { id } = (await res.json()) as { id: string };
    expect(id).toMatch(ID_RE);

    // R2
    expect(await listReportObjects(id)).toEqual(
      [`reports/${id}/Wincast.dmp`, `reports/${id}/notes.txt`, `reports/${id}/screen_shot.png`].sort(),
    );
    const png = await testEnv.REPORTS.get(`reports/${id}/screen_shot.png`);
    expect(png?.httpMetadata?.contentType).toBe("image/png");
    expect(new Uint8Array(await png!.arrayBuffer()).slice(0, 4)).toEqual(new Uint8Array([0x89, 0x50, 0x4e, 0x47]));
    expect(await (await testEnv.REPORTS.get(`reports/${id}/notes.txt`))!.text()).toBe("hello");

    // GitHub
    expect(calls).toHaveLength(1);
    const gh = calls[0]!;
    expect(gh.url).toBe("https://api.github.com/repos/test-owner/test-repo/issues");
    expect(gh.headers.get("authorization")).toBe("Bearer test-token-not-real");
    expect(gh.headers.get("x-github-api-version")).toBe("2022-11-28");
    expect(gh.headers.get("user-agent")).toBeTruthy();
    expect(gh.body.title).toBe("[bug] Launcher does not open");
    expect(gh.body.labels).toEqual(["kind:bug", "v:1.0.0", "channel:store"]);
    const body = gh.body.body;
    expect(body).toContain(id);
    expect(body).toContain("Pressing Win does nothing after sleep.");
    expect(body).toContain("`reporter@example.com`");
    expect(body).toContain("10.0.26300.1000");
    expect(body).toMatch(/<details><summary>Diagnostics log \(2 lines\)<\/summary>/);
    expect(body).toContain('"theme": "dark"');
    expect(body).toContain(`reports/${id}/screen_shot.png`);
    expect(body).toContain(`reports/${id}/Wincast.dmp`);
  });

  it("titles crash reports with no text and truncates long first lines to 80 chars", async () => {
    const { calls } = mockGitHub();
    expect((await post(validReport({ kind: "crash", text: "" }))).status).toBe(201);
    expect(calls[0]!.body.title).toBe("[crash] Crash report");

    expect((await post(validReport({ kind: "idea", text: "word ".repeat(40) }))).status).toBe(201);
    const title = calls[1]!.body.title;
    expect(Array.from(title.slice("[idea] ".length))).toHaveLength(80);
    expect(title.endsWith("…")).toBe(true);
  });

  it("fences user text so markdown, mentions and HTML do not render", async () => {
    const { calls } = mockGitHub();
    const text = "Ping @octocat see #1 <img src=x>\n```\nbreak out```` attempt";
    expect((await post(validReport({ text }))).status).toBe(201);
    const body = calls[0]!.body.body;
    expect(body).toContain("`````\n" + text + "\n`````");
  });

  it("keeps the issue body under 60 KB and moves the full log to R2", async () => {
    const { calls } = mockGitHub();
    const log = Array.from({ length: 2000 }, (_, i) => `line ${i} ${"x".repeat(25)}`).join("\n").slice(0, 64 * 1024);
    const settings = { blob: "s".repeat(32 * 1024 - 20) };
    const res = await post(validReport({ text: "€".repeat(8000), diagnostics: { log, settings } }));
    expect(res.status).toBe(201);
    const { id } = (await res.json()) as { id: string };
    const body = calls[0]!.body.body;
    expect(new TextEncoder().encode(body).length).toBeLessThanOrEqual(MAX_BODY_BYTES);
    expect(body).toContain("truncated");
    expect(body).toContain(`reports/${id}/log.txt`);
    const lastLine = log.split("\n").pop()!;
    expect(body).toContain(lastLine); // newest lines are kept
    expect(await (await testEnv.REPORTS.get(`reports/${id}/log.txt`))!.text()).toBe(log);
  });

  it("sends a metadata-only notice when NOTIFY_EMAIL is configured", async () => {
    mockGitHub();
    const send = vi.fn(async () => ({ messageId: "m1" }));
    const res = await post(validReport({ email: "reporter@example.com" }), {
      env: { NOTIFY_EMAIL: "owner@example.com", NOTIFY_FROM: "feedback@example.com", NOTIFIER: { send } as never },
    });
    expect(res.status).toBe(201);
    expect(send).toHaveBeenCalledTimes(1);
    const msg = (send.mock.calls[0] as unknown[])[0] as { to: string; subject: string; text: string };
    expect(msg.to).toBe("owner@example.com");
    expect(msg.subject).toMatch(/^Wincast bug report WC-/);
    expect(msg.text).toContain("https://github.com/test-owner/test-repo/issues/7");
    expect(msg.text).not.toContain("reporter@example.com");
    expect(msg.text).not.toContain("Pressing Win");
  });

  it("still returns 201 when the notice fails", async () => {
    mockGitHub();
    const send = vi.fn(async () => {
      throw new Error("no route");
    });
    const res = await post(validReport(), {
      env: { NOTIFY_EMAIL: "owner@example.com", NOTIFY_FROM: "feedback@example.com", NOTIFIER: { send } as never },
    });
    expect(res.status).toBe(201);
  });
});

describe("GitHub failures", () => {
  it("returns 502 and keeps attachments plus the pending issue when GitHub errors", async () => {
    const { calls } = mockGitHub(() => new Response("boom", { status: 500 }));
    const before = new Set((await testEnv.REPORTS.list({ prefix: "reports/" })).objects.map((o) => o.key));
    const res = await post(validReport({ attachments: [{ name: "a.png", type: "image/png", data_base64: PNG_B64 }] }));
    expect(res.status).toBe(502);
    expect(await res.json()).toEqual({ error: "upstream unavailable, retry later" });
    expect(calls).toHaveLength(1);

    const after = (await testEnv.REPORTS.list({ prefix: "reports/" })).objects.map((o) => o.key).filter((k) => !before.has(k));
    const id = after[0]!.split("/")[1]!;
    expect(after.sort()).toEqual([`reports/${id}/a.png`, `reports/${id}/issue-pending.json`]);
    const pending = JSON.parse(await (await testEnv.REPORTS.get(`reports/${id}/issue-pending.json`))!.text());
    expect(pending.title).toBe("[bug] Launcher does not open");
  });

  it("returns 502 when GitHub is unreachable or times out", async () => {
    mockGitHub(() => {
      throw new DOMException("The operation was aborted due to timeout", "TimeoutError");
    });
    const res = await post(validReport());
    expect(res.status).toBe(502);
  });

  it("passes a timeout signal to the GitHub call", async () => {
    let signal: AbortSignal | null | undefined;
    vi.spyOn(globalThis, "fetch").mockImplementation(async (_input, init) => {
      signal = init?.signal;
      return new Response(JSON.stringify({ number: 1, html_url: "u" }), { status: 201 });
    });
    expect((await post(validReport())).status).toBe(201);
    expect(signal).toBeInstanceOf(AbortSignal);
  });
});

describe("rate limiting", () => {
  it("allows 10 reports per hour per IP, then 429 with Retry-After", async () => {
    const { calls } = mockGitHub();
    const ip = "192.0.2.10";
    for (let i = 0; i < 10; i++) {
      expect((await post(validReport(), { ip })).status).toBe(201);
    }
    const blocked = await post(validReport(), { ip });
    expect(blocked.status).toBe(429);
    const retry = Number(blocked.headers.get("retry-after"));
    expect(retry).toBeGreaterThan(0);
    expect(retry).toBeLessThanOrEqual(3600);
    expect(calls).toHaveLength(10);

    // A different client is unaffected.
    expect((await post(validReport(), { ip: "192.0.2.11" })).status).toBe(201);
  });

  it("applies the global hourly cap across clients", async () => {
    const { calls } = mockGitHub();
    // The global counter is shared by every client this hour, so with a limit
    // of 1 the second report (from a brand-new IP) is refused.
    expect((await post(validReport(), { env: { GLOBAL_HOURLY_LIMIT: "1000" } })).status).toBe(201);
    const res = await post(validReport(), { env: { GLOBAL_HOURLY_LIMIT: "1" } });
    expect(res.status).toBe(429);
    expect(res.headers.get("retry-after")).toBeTruthy();
    expect(calls).toHaveLength(1);
  });

  it("applies the global daily cap across clients and hours", async () => {
    const { calls } = mockGitHub();
    // Like the hourly cap, the daily counter is shared; a limit of 1 refuses
    // the second report and asks the client to wait until the day ends.
    expect((await post(validReport(), { env: { GLOBAL_DAILY_LIMIT: "1000" } })).status).toBe(201);
    const res = await post(validReport(), { env: { GLOBAL_DAILY_LIMIT: "1" } });
    expect(res.status).toBe(429);
    const retry = Number(res.headers.get("retry-after"));
    expect(retry).toBeGreaterThan(0);
    expect(retry).toBeLessThanOrEqual(86400);
    expect(calls).toHaveLength(1);
  });
});

describe("privacy", () => {
  it("never stores, forwards or logs the client IP", async () => {
    const ip = "203.0.113.77";
    const logged: string[] = [];
    for (const level of ["log", "info", "warn", "error", "debug"] as const) {
      vi.spyOn(console, level).mockImplementation((...args: unknown[]) => {
        logged.push(args.map(String).join(" "));
      });
    }
    const { calls } = mockGitHub();
    const res = await post(
      validReport({
        diagnostics: { log: "a\nb", settings: { x: 1 } },
        attachments: [{ name: "a.txt", type: "text/plain", data_base64: b64("attachment") }],
      }),
      { ip },
    );
    expect(res.status).toBe(201);
    const { id } = (await res.json()) as { id: string };

    // Response, GitHub request (URL, headers, body), logs.
    expect(JSON.stringify({ id })).not.toContain(ip);
    const gh = calls[0]!;
    expect(gh.url).not.toContain(ip);
    expect(JSON.stringify(gh.body)).not.toContain(ip);
    expect([...gh.headers.entries()].flat().join("\n")).not.toContain(ip);
    expect(logged.length).toBeGreaterThan(0);
    expect(logged.join("\n")).not.toContain(ip);

    // R2 objects (keys, contents, metadata).
    for (const key of await listReportObjects(id)) {
      expect(key).not.toContain(ip);
      const obj = (await testEnv.REPORTS.get(key))!;
      expect(await obj.text()).not.toContain(ip);
      expect(JSON.stringify(obj.customMetadata)).not.toContain(ip);
    }

    // Rate-limit Durable Objects hold only a counter.
    const ids = await listDurableObjectIds(testEnv.RATE_LIMITER);
    expect(ids.length).toBeGreaterThan(0);
    for (const doId of ids) {
      const stored = await runInDurableObject(testEnv.RATE_LIMITER.get(doId), async (_i, state) =>
        Object.fromEntries(await state.storage.list()),
      );
      expect(Object.keys(stored).every((k) => k === "count")).toBe(true);
      expect(JSON.stringify(stored)).not.toContain(ip);
      expect(doId.toString()).not.toContain(ip);
    }
  });
});
