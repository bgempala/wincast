import { describe, expect, it } from "vitest";
import { sanitizeName, validateReport } from "../src/schema";
import { b64, DMP_B64, PNG_B64, validReport } from "./helpers";

function rejects(body: unknown, status: 400 | 413 = 400): string {
  const r = validateReport(body);
  expect(r.ok).toBe(false);
  if (r.ok) throw new Error("unreachable");
  expect(r.status).toBe(status);
  return r.error;
}

describe("validateReport", () => {
  it("accepts a minimal report", () => {
    const r = validateReport(validReport());
    expect(r.ok).toBe(true);
  });

  it("accepts a full report with every optional part", () => {
    const r = validateReport(
      validReport({
        email: "someone@example.com",
        diagnostics: { log: "line 1\nline 2", settings: { theme: "dark", hotkey: "Win" } },
        attachments: [
          { name: "shot.png", type: "image/png", data_base64: PNG_B64 },
          { name: "crash.dmp", type: "application/x-dmp", data_base64: DMP_B64 },
          { name: "state.json", type: "application/json", data_base64: b64('{"a":1}') },
          { name: "notes.txt", type: "text/plain", data_base64: b64("héllo") },
        ],
      }),
    );
    expect(r.ok).toBe(true);
    if (r.ok) expect(r.report.attachments.map((a) => a.name)).toEqual(["shot.png", "crash.dmp", "state.json", "notes.txt"]);
  });

  it.each(["bug", "idea", "question", "ai_answer", "crash", "controller"])("accepts kind %s", (kind) => {
    expect(validateReport(validReport({ kind })).ok).toBe(true);
  });

  it("rejects non-objects", () => {
    rejects(null);
    rejects([validReport()]);
    rejects("report");
  });

  it("rejects unknown top-level keys without naming them", () => {
    const msg = rejects({ ...validReport(), secret_marker_key: 1 });
    expect(msg).not.toContain("secret_marker_key");
  });

  it("rejects __proto__ smuggled through JSON", () => {
    rejects(JSON.parse('{"__proto__":{"x":1},"schema":1,"kind":"bug","text":"a","app":{"version":"1","channel":"dev","arch":"x64"},"os":{"build":"1"}}'));
  });

  it("rejects unknown keys in nested objects", () => {
    rejects(validReport({ app: { version: "1.0.0", channel: "store", arch: "x64", extra: true } }));
    rejects(validReport({ os: { build: "1", name: "Windows" } }));
    rejects(validReport({ diagnostics: { log: "x", dump: "y" } }));
    rejects(validReport({ attachments: [{ name: "a.png", type: "image/png", data_base64: PNG_B64, size: 1 }] }));
  });

  it("rejects missing or wrong required fields", () => {
    rejects(validReport({ schema: 2 }));
    rejects(validReport({ schema: "1" }));
    rejects(validReport({ kind: "spam" }));
    rejects(validReport({ text: 5 }));
    rejects(validReport({ app: undefined }));
    rejects(validReport({ app: { version: "1.0.0", channel: "beta", arch: "x64" } }));
    rejects(validReport({ app: { version: "1.0.0", channel: "store", arch: "x86" } }));
    rejects(validReport({ app: { version: "1.0 beta", channel: "store", arch: "x64" } }));
    rejects(validReport({ app: { version: "x".repeat(40), channel: "store", arch: "x64" } }));
    rejects(validReport({ os: { build: "" } }));
    rejects(validReport({ os: { build: "<b>" } }));
  });

  it("requires text except for crash reports", () => {
    rejects(validReport({ text: "" }));
    rejects(validReport({ text: "   \n " }));
    expect(validateReport(validReport({ kind: "crash", text: "" })).ok).toBe(true);
  });

  it("limits text to 8000 characters", () => {
    expect(validateReport(validReport({ text: "a".repeat(8000) })).ok).toBe(true);
    rejects(validReport({ text: "a".repeat(8001) }));
  });

  it("validates email", () => {
    expect(validateReport(validReport({ email: "a.b+c@sub.example.org" })).ok).toBe(true);
    rejects(validReport({ email: "not-an-email" }));
    rejects(validReport({ email: "a@b" }));
    rejects(validReport({ email: "a@example.com\r\nBcc: x@example.com" }));
    rejects(validReport({ email: "a`b@example.com" }));
    rejects(validReport({ email: `${"a".repeat(250)}@example.com` }));
    rejects(validReport({ email: 42 }));
  });

  it("limits the diagnostics log to 64 KB and settings to 32 KB", () => {
    expect(validateReport(validReport({ diagnostics: { log: "a".repeat(64 * 1024) } })).ok).toBe(true);
    rejects(validReport({ diagnostics: { log: "a".repeat(64 * 1024 + 1) } }));
    rejects(validReport({ diagnostics: { settings: { blob: "a".repeat(32 * 1024) } } }));
    rejects(validReport({ diagnostics: { settings: [1, 2] } }));
    rejects(validReport({ diagnostics: { settings: "x" } }));
  });

  it("limits attachment count, types and encoding", () => {
    const png = { name: "a.png", type: "image/png", data_base64: PNG_B64 };
    rejects(validReport({ attachments: [png, png, png, png, png] }));
    rejects(validReport({ attachments: {} }));
    rejects(validReport({ attachments: [{ ...png, type: "image/jpeg" }] }));
    rejects(validReport({ attachments: [{ ...png, data_base64: "not base64!" }] }));
    rejects(validReport({ attachments: [{ ...png, data_base64: "abc" }] }));
    rejects(validReport({ attachments: [{ ...png, data_base64: "" }] }));
    rejects(validReport({ attachments: [{ ...png, name: "" }] }));
    rejects(validReport({ attachments: [{ ...png, name: "x".repeat(129) }] }));
  });

  it("checks attachment content against the declared type", () => {
    rejects(validReport({ attachments: [{ name: "a.png", type: "image/png", data_base64: b64("not a png at all") }] }));
    rejects(validReport({ attachments: [{ name: "a.dmp", type: "application/x-dmp", data_base64: PNG_B64 }] }));
    rejects(validReport({ attachments: [{ name: "a.txt", type: "text/plain", data_base64: btoa("\xff\xfe\xfd") }] }));
  });

  it("returns 413 when attachments exceed 2 MB decoded", () => {
    const big = new Uint8Array(1024 * 1024 + 10);
    big.set([0x4d, 0x44, 0x4d, 0x50]);
    let bin = "";
    for (const b of big) bin += String.fromCharCode(b);
    const data = btoa(bin);
    rejects(
      validReport({
        attachments: [
          { name: "a.dmp", type: "application/x-dmp", data_base64: data },
          { name: "b.dmp", type: "application/x-dmp", data_base64: data },
        ],
      }),
      413,
    );
  });

  it("deduplicates sanitized names", () => {
    const png = { name: "../shot.png", type: "image/png", data_base64: PNG_B64 };
    const r = validateReport(validReport({ attachments: [png, { ...png, name: "SHOT.png" }, png] }));
    expect(r.ok).toBe(true);
    if (r.ok) expect(r.report.attachments.map((a) => a.name)).toEqual(["shot.png", "SHOT-2.png", "shot-3.png"]);
  });
});

describe("sanitizeName", () => {
  it.each([
    ["../../etc/passwd", "text/plain", "passwd.txt"],
    ["C:\\Users\\me\\Desktop\\screen shot.png", "image/png", "screen_shot.png"],
    [".hidden", "text/plain", "hidden.txt"],
    ["...", "image/png", "file.png"],
    ["résumé café.json", "application/json", "resume_cafe.json"],
    ["crash.exe", "application/x-dmp", "crash.exe.dmp"],
    ["Wincast.DMP", "application/x-dmp", "Wincast.dmp"],
    ["a<b>|c?*.txt", "text/plain", "a_b_c.txt"],
    ["%2e%2e%2fsecret", "text/plain", "2e_2e_2fsecret.txt"],
  ] as const)("%s -> %s", (raw, type, expected) => {
    expect(sanitizeName(raw, type)).toBe(expected);
  });

  it("caps length at 64 characters including the extension", () => {
    const n = sanitizeName("a".repeat(200) + ".png", "image/png");
    expect(n.length).toBe(64);
    expect(n.endsWith(".png")).toBe(true);
  });
});
