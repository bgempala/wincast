// Wincast feedback / crash-report endpoint.
//
//   POST /v1/report  -> 201 {"id":"WC-XXXXXX"}
//   GET  /v1/health  -> 200 {"ok":true}
//
// Privacy rules this file follows:
//   * The client IP (CF-Connecting-IP) is read once, only to key the hourly
//     rate limit (see ratelimit.ts), and is never stored, logged or forwarded.
//   * Nothing from the request is echoed in responses or logs. Logs carry only
//     the report id, kind and an outcome word.

import { buildIssue, type IssueDraft, type StoredFile } from "./issue";
import { checkLimits, type RateLimiter } from "./ratelimit";
import { LIMITS, validateReport, type Report } from "./schema";

export { RateLimiter } from "./ratelimit";

export interface Env {
  REPORTS: R2Bucket;
  RATE_LIMITER: DurableObjectNamespace<RateLimiter>;
  GH_OWNER: string;
  GH_REPO: string;
  GH_TOKEN: string;
  RATE_LIMIT_KEY: string;
  PER_IP_HOURLY_LIMIT?: string;
  GLOBAL_HOURLY_LIMIT?: string;
  GLOBAL_DAILY_LIMIT?: string;
  NOTIFY_EMAIL?: string;
  NOTIFY_FROM?: string;
  NOTIFIER?: SendEmail;
}

const GITHUB_TIMEOUT_MS = 10_000;

const JSON_HEADERS = {
  "content-type": "application/json; charset=utf-8",
  "cache-control": "no-store",
  "x-content-type-options": "nosniff",
};

function json(status: number, data: unknown, extra: Record<string, string> = {}): Response {
  return new Response(JSON.stringify(data), { status, headers: { ...JSON_HEADERS, ...extra } });
}
const error = (status: number, message: string, extra?: Record<string, string>) =>
  json(status, { error: message }, extra);

function log(event: Record<string, string | number>): void {
  console.log(JSON.stringify(event));
}

// 30 symbols without look-alikes (no 0/O, 1/I/L, U) -> 30^6 ≈ 729 M ids.
const ID_ALPHABET = "23456789ABCDEFGHJKMNPQRSTVWXYZ";
export function newReportId(): string {
  const out: string[] = [];
  const buf = new Uint8Array(16);
  while (out.length < 6) {
    crypto.getRandomValues(buf);
    for (const b of buf) {
      if (b < 240 && out.length < 6) out.push(ID_ALPHABET[b % 30]!); // 240 = 8*30, no modulo bias
    }
  }
  return `WC-${out.join("")}`;
}

/** Read at most `limit` bytes; returns null when the body is larger. */
async function readCapped(body: ReadableStream<Uint8Array>, limit: number): Promise<Uint8Array | null> {
  const reader = body.getReader();
  const chunks: Uint8Array[] = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    total += value.byteLength;
    if (total > limit) {
      await reader.cancel();
      return null;
    }
    chunks.push(value);
  }
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.byteLength;
  }
  return out;
}

function isConfigured(env: Env): boolean {
  return Boolean(
    env.GH_TOKEN && env.RATE_LIMIT_KEY && env.GH_OWNER && env.GH_REPO && !env.GH_OWNER.startsWith("REPLACE_"),
  );
}

const positiveInt = (v: string | undefined, fallback: number): number => {
  const n = Number(v);
  return Number.isInteger(n) && n > 0 ? n : fallback;
};

async function createIssue(env: Env, draft: IssueDraft): Promise<{ number: number; url: string } | null> {
  const url = `https://api.github.com/repos/${encodeURIComponent(env.GH_OWNER)}/${encodeURIComponent(env.GH_REPO)}/issues`;
  try {
    const res = await fetch(url, {
      method: "POST",
      headers: {
        authorization: `Bearer ${env.GH_TOKEN}`,
        accept: "application/vnd.github+json",
        "content-type": "application/json",
        "user-agent": "wincast-feedback",
        "x-github-api-version": "2022-11-28",
      },
      body: JSON.stringify({ title: draft.title, body: draft.body, labels: draft.labels }),
      signal: AbortSignal.timeout(GITHUB_TIMEOUT_MS),
    });
    if (res.status !== 201) {
      log({ event: "github_error", status: res.status });
      return null;
    }
    const data = (await res.json()) as { number?: unknown; html_url?: unknown };
    return { number: Number(data.number), url: String(data.html_url ?? "") };
  } catch {
    log({ event: "github_error", status: "unreachable" });
    return null;
  }
}

async function storeFiles(env: Env, id: string, report: Report, draft: IssueDraft): Promise<void> {
  const prefix = `reports/${id}/`;
  const meta = { customMetadata: { report: id } };
  await Promise.all([
    ...report.attachments.map((a) =>
      env.REPORTS.put(prefix + a.name, a.bytes, { httpMetadata: { contentType: a.type }, ...meta }),
    ),
    ...draft.overflow.map((o) =>
      env.REPORTS.put(prefix + o.name, o.content, { httpMetadata: { contentType: o.type }, ...meta }),
    ),
  ]);
}

async function notify(env: Env, id: string, report: Report, issueUrl: string): Promise<void> {
  if (!env.NOTIFY_EMAIL || !env.NOTIFY_FROM || !env.NOTIFIER) return;
  try {
    // Only metadata: the text and the reporter's email stay in the private repo.
    await env.NOTIFIER.send({
      from: env.NOTIFY_FROM,
      to: env.NOTIFY_EMAIL,
      subject: `Wincast ${report.kind} report ${id}`,
      text: `New ${report.kind} report ${id} from Wincast ${report.app.version} (${report.app.channel}).\n\n${issueUrl}\n`,
    });
  } catch {
    log({ event: "notify_error", id });
  }
}

async function handleReport(request: Request, env: Env, ctx: ExecutionContext): Promise<Response> {
  const contentType = (request.headers.get("content-type") ?? "").split(";")[0]!.trim().toLowerCase();
  if (contentType !== "application/json") return error(400, "content-type must be application/json");

  const declared = request.headers.get("content-length");
  if (declared !== null && Number(declared) > LIMITS.bodyBytes) return error(413, "body too large");

  if (!isConfigured(env)) {
    log({ event: "misconfigured" });
    return error(503, "service not configured");
  }

  // The IP lives only in this scope and is passed straight into the HMAC.
  const limit = await checkLimits(
    env.RATE_LIMITER,
    env.RATE_LIMIT_KEY,
    request.headers.get("cf-connecting-ip") ?? "unknown",
    positiveInt(env.PER_IP_HOURLY_LIMIT, 10),
    positiveInt(env.GLOBAL_HOURLY_LIMIT, 60),
    positiveInt(env.GLOBAL_DAILY_LIMIT, 150),
  );
  if (!limit.allowed) {
    log({ event: "rate_limited" });
    return error(429, "too many reports, try again later", { "retry-after": String(limit.retryAfterSeconds) });
  }

  if (!request.body) return error(400, "empty body");
  const raw = await readCapped(request.body, LIMITS.bodyBytes);
  if (raw === null) return error(413, "body too large");

  let parsed: unknown;
  try {
    parsed = JSON.parse(new TextDecoder("utf-8", { fatal: true, ignoreBOM: false }).decode(raw));
  } catch {
    return error(400, "invalid JSON");
  }
  const result = validateReport(parsed);
  if (!result.ok) return error(result.status, result.error);
  const report = result.report;

  const id = newReportId();
  const prefix = `reports/${id}/`;
  const files: StoredFile[] = report.attachments.map((a) => ({ key: prefix + a.name, type: a.type, size: a.bytes.length }));
  const draft = buildIssue(id, report, files, new Date());

  try {
    await storeFiles(env, id, report, draft);
  } catch {
    log({ event: "storage_error", id });
    return error(502, "storage unavailable, retry later");
  }

  const issue = await createIssue(env, draft);
  if (!issue) {
    // Keep what we have so the report is recoverable even if the client never
    // retries; the client gets 502 and will retry later with a fresh id.
    try {
      await env.REPORTS.put(prefix + "issue-pending.json", JSON.stringify(draft), {
        httpMetadata: { contentType: "application/json" },
        customMetadata: { report: id },
      });
    } catch {
      /* best effort */
    }
    log({ event: "report_pending", id, kind: report.kind });
    return error(502, "upstream unavailable, retry later");
  }

  ctx.waitUntil(notify(env, id, report, issue.url));
  log({ event: "report_created", id, kind: report.kind, issue: issue.number });
  return json(201, { id });
}

export default {
  async fetch(request, env, ctx): Promise<Response> {
    const { pathname } = new URL(request.url);
    try {
      if (pathname === "/v1/health") {
        if (request.method !== "GET" && request.method !== "HEAD") return error(405, "method not allowed", { allow: "GET, HEAD" });
        return json(200, { ok: true });
      }
      if (pathname === "/v1/report") {
        if (request.method !== "POST") return error(405, "method not allowed", { allow: "POST" });
        return await handleReport(request, env, ctx);
      }
      return error(404, "not found");
    } catch {
      log({ event: "internal_error" });
      return error(500, "internal error");
    }
  },
} satisfies ExportedHandler<Env>;
