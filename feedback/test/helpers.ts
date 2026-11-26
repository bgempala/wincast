import { createExecutionContext, waitOnExecutionContext } from "cloudflare:test";
import { env } from "cloudflare:workers";
import { vi } from "vitest";
import worker, { type Env } from "../src/index";

export const testEnv = env as unknown as Env;

// 1x1 transparent PNG and a minimal minidump header.
export const PNG_B64 =
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYGD4DwABBAEAwS2OUAAAAABJRU5ErkJggg==";
export const DMP_B64 = btoa("MDMP\x93\xa7\x00\x00rest-of-dump");

export function b64(s: string): string {
  return btoa(String.fromCharCode(...new TextEncoder().encode(s)));
}

export function validReport(overrides: Record<string, unknown> = {}): Record<string, unknown> {
  return {
    schema: 1,
    kind: "bug",
    text: "Launcher does not open\nPressing Win does nothing after sleep.",
    app: { version: "1.0.0", channel: "store", arch: "x64" },
    os: { build: "10.0.26300.1000" },
    ...overrides,
  };
}

let ipCounter = 0;
/** A distinct documentation-range IP per call so tests don't share rate-limit counters. */
export function nextIp(): string {
  ipCounter++;
  return `198.51.${Math.floor(ipCounter / 250)}.${(ipCounter % 250) + 1}`;
}

export interface PostOptions {
  ip?: string;
  contentType?: string;
  env?: Partial<Env>;
  rawBody?: BodyInit;
  headers?: Record<string, string>;
}

export async function call(request: Request, envOverride: Partial<Env> = {}): Promise<Response> {
  const ctx = createExecutionContext();
  const res = await worker.fetch(request as Request<unknown, IncomingRequestCfProperties>, { ...testEnv, ...envOverride } as Env, ctx);
  await waitOnExecutionContext(ctx);
  return res;
}

export function post(body: unknown, opts: PostOptions = {}): Promise<Response> {
  const req = new Request("https://feedback.test/v1/report", {
    method: "POST",
    headers: {
      "content-type": opts.contentType ?? "application/json",
      "cf-connecting-ip": opts.ip ?? nextIp(),
      ...opts.headers,
    },
    body: opts.rawBody ?? JSON.stringify(body),
  });
  return call(req, opts.env);
}

export interface GitHubCall {
  url: string;
  headers: Headers;
  body: { title: string; body: string; labels: string[] };
}

/** Replace global fetch (only GitHub uses it) with a recorder. */
export function mockGitHub(respond: () => Response | Promise<Response> = okIssue) {
  const calls: GitHubCall[] = [];
  const spy = vi.spyOn(globalThis, "fetch").mockImplementation(async (input, init) => {
    const req = new Request(input as RequestInfo, init);
    calls.push({ url: req.url, headers: req.headers, body: await req.json() });
    return respond();
  });
  return { calls, spy };
}

export function okIssue(): Response {
  return new Response(JSON.stringify({ number: 7, html_url: "https://github.com/test-owner/test-repo/issues/7" }), {
    status: 201,
    headers: { "content-type": "application/json" },
  });
}

export async function listReportObjects(id: string): Promise<string[]> {
  const listed = await testEnv.REPORTS.list({ prefix: `reports/${id}/` });
  return listed.objects.map((o) => o.key).sort();
}
