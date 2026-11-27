# Wincast feedback endpoint

A small Cloudflare Worker that lets Wincast users send bug reports, ideas,
questions, "AI answer problem" reports, controller reports and crash reports
from inside the app, without an account. Each report becomes an issue in a
private GitHub repository; attachments go to a private R2 bucket.

The app only sends after the user presses **Send** on a screen that shows what
is included. The Worker never stores or logs the client IP address.

Setup and deployment: see [DEPLOY.md](DEPLOY.md).

## API (schema 1)

Base URL: `https://feedback.wincast.workers.dev` (a fork deploys its own and builds the app with `-DWINCAST_FEEDBACK_URL=...`).
All responses are JSON with `Cache-Control: no-store`. There is no CORS: the
only client is the desktop app.

### `GET /v1/health`

`200 {"ok":true}`. `HEAD` also works.

### `POST /v1/report`

`Content-Type: application/json` (a `charset` parameter is allowed; a UTF-8 BOM
is tolerated). Body at most **3 MB**.

```jsonc
{
  "schema": 1,
  "kind": "bug" | "idea" | "question" | "ai_answer" | "crash" | "controller",
  "text": "string",              // 1–8000 chars; may be empty only for "crash"
  "email": "a@example.com",      // optional, valid address, ≤ 254 chars
  "app": {
    "version": "1.0.0",          // [0-9A-Za-z.+-], starts alphanumeric, ≤ 32 chars
    "channel": "store" | "dev",
    "arch": "x64" | "arm64"
  },
  "os": { "build": "10.0.26300.1000" },  // [0-9A-Za-z. _-], ≤ 64 chars
  "diagnostics": {               // optional
    "log": "string",             // optional, ≤ 64 KB (UTF-8)
    "settings": { }              // optional JSON object, ≤ 32 KB serialized
  },
  "attachments": [               // optional, ≤ 4 files, ≤ 2 MB decoded in total
    {
      "name": "screenshot.png",  // 1–128 chars, sanitized server-side
      "type": "image/png" | "application/x-dmp" | "application/json" | "text/plain",
      "data_base64": "..."       // standard base64 with padding
    }
  ]
}
```

Validation is strict: unknown keys are rejected at every level (top level,
`app`, `os`, `diagnostics`, each attachment). Attachment content must match its
type: PNG signature for `image/png`, `MDMP` header for `application/x-dmp`,
valid UTF-8 for `application/json` and `text/plain`.

#### Responses

| Status | Body | When |
|---|---|---|
| `201` | `{"id":"WC-XXXXXX"}` | Report stored and issue created. The id uses `23456789ABCDEFGHJKMNPQRSTVWXYZ`; show it to the user. |
| `400` | `{"error":"..."}` | Wrong content type, invalid JSON, schema or per-field size problem (text, email, log, settings, attachment count/type/content). |
| `413` | `{"error":"body too large"}` / `{"error":"attachments too large"}` | Body over 3 MB, or attachments over 2 MB decoded. |
| `429` | `{"error":"..."}` + `Retry-After: <seconds>` | More than 10 reports this clock hour from this IP, or the global hourly cap (default 60) or daily cap (default 150, per UTC day) is reached. Every POST that passes the content-type and size checks counts. |
| `502` | `{"error":"..."}` | GitHub or R2 unavailable. Retry later (the app should queue the report). |
| `503` | `{"error":"service not configured"}` | Deployment is missing its secrets. |
| `405` | `{"error":"method not allowed"}` + `Allow` | Wrong method on a known path. |
| `404` | `{"error":"not found"}` | Any other path. |

Error messages are fixed strings and never contain anything from the request.

#### Client guidance

- Retry `502`, `503` and `429` (after `Retry-After`) with backoff; never retry `400`/`413`.
- A retry after `502` gets a new id. If the earlier attempt reached R2, its
  data stays there (see "What gets stored"), so nothing is lost.
- Keep crash dumps small (a `MiniDumpNormal` dump is typically well under 1 MB).

## What gets stored

For a report with id `WC-ABC234`:

- **GitHub issue** in the private repo, titled `[kind] first line of text` (≤ 80
  chars), labelled `kind:<kind>`, `v:<version>`, `channel:<channel>`. The body
  holds the id, app/OS info, the reply-to email if given, the text, settings as
  JSON, the diagnostics log in a collapsed `<details>` block, and the R2 keys of
  attachments. User-supplied text is placed in code fences so it cannot render
  as markdown, HTML, images or @mentions. The body is kept under 60 KB: if the
  log does not fit, the newest lines are kept and the full log is saved to R2
  as `log.txt` (same for oversized settings as `settings.json`).
- **R2** objects under `reports/WC-ABC234/`: each attachment under its sanitized
  name (path parts removed, only `[A-Za-z0-9._-]`, ≤ 64 chars, extension forced
  to match the type, duplicates suffixed `-2`, `-3`), plus `log.txt` /
  `settings.json` when they overflowed. If GitHub fails, the rendered issue is
  saved as `issue-pending.json` so it can be filed by hand.
- **Rate-limit counters** in a Durable Object named
  `HMAC-SHA256(RATE_LIMIT_KEY, "<hour>|ip:<ip>")`. Each holds only a number and
  is deleted when the hour ends. The IP itself is never written anywhere.
- **Logs**: one JSON line per request with the report id, kind and an outcome
  word. Per-request invocation logs are turned off in `wrangler.toml`.

An optional e-mail notice (`NOTIFY_EMAIL`) contains only the kind, id, version
and issue link, never the text or the reporter's address.

## Development

```powershell
npm install
npm test          # vitest inside the Workers runtime (workerd)
npm run typecheck
npm run dry-run   # bundle without deploying
npm run dev       # local server on http://localhost:8787 (needs a .dev.vars, see DEPLOY.md)
```

Code: `src/index.ts` (routing, R2, GitHub, notify), `src/schema.ts`
(validation, name sanitizing), `src/issue.ts` (issue title/labels/body),
`src/ratelimit.ts` (hourly limiter Durable Object).
