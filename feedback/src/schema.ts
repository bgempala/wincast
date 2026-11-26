// Strict validation of the /v1/report body (schema 1).
//
// Every error message is a fixed string chosen here. Nothing from the request
// (values, unknown key names, parser messages) is ever echoed back, so the
// endpoint cannot be used to reflect content.

export const KINDS = ["bug", "idea", "question", "ai_answer", "crash", "controller"] as const;
export type Kind = (typeof KINDS)[number];

export const ATTACHMENT_TYPES = [
  "image/png",
  "application/x-dmp",
  "application/json",
  "text/plain",
] as const;
export type AttachmentType = (typeof ATTACHMENT_TYPES)[number];

export const LIMITS = {
  bodyBytes: 3 * 1024 * 1024,
  textChars: 8000,
  emailChars: 254,
  logBytes: 64 * 1024,
  settingsBytes: 32 * 1024,
  attachments: 4,
  attachmentBytes: 2 * 1024 * 1024,
  attachmentNameChars: 128,
} as const;

export interface Attachment {
  /** Sanitized, unique within the report. Used as the R2 object name. */
  name: string;
  type: AttachmentType;
  bytes: Uint8Array;
}

export interface Report {
  schema: 1;
  kind: Kind;
  text: string;
  email?: string;
  app: { version: string; channel: "store" | "dev"; arch: "x64" | "arm64" };
  os: { build: string };
  diagnostics?: { log?: string; settings?: Record<string, unknown> };
  attachments: Attachment[];
}

export type ValidationResult =
  | { ok: true; report: Report }
  | { ok: false; status: 400 | 413; error: string };

const encoder = new TextEncoder();
const utf8Bytes = (s: string): number => encoder.encode(s).length;

// Used in GitHub label names ("v:<version>", max 50 chars) and in the issue body.
const VERSION_RE = /^[0-9A-Za-z][0-9A-Za-z.+-]{0,31}$/;
const BUILD_RE = /^[0-9A-Za-z][0-9A-Za-z. _-]{0,63}$/;
// Deliberately conservative: one @, no spaces/control chars/angle brackets.
const EMAIL_RE = /^[^\s@<>()",;:\\\[\]`\x00-\x1f\x7f]+@[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)+$/;
const BASE64_RE = /^[A-Za-z0-9+/]*={0,2}$/;

class Invalid extends Error {
  constructor(
    readonly status: 400 | 413,
    readonly publicMessage: string,
  ) {
    super(publicMessage);
  }
}

const fail = (msg: string): never => {
  throw new Invalid(400, msg);
};
const tooLarge = (msg: string): never => {
  throw new Invalid(413, msg);
};

function isPlainObject(v: unknown): v is Record<string, unknown> {
  return typeof v === "object" && v !== null && !Array.isArray(v);
}

function onlyKeys(obj: Record<string, unknown>, allowed: readonly string[], where: string): void {
  for (const k of Object.keys(obj)) {
    if (!allowed.includes(k)) fail(`unknown field in ${where}`);
  }
}

function oneOf<T extends string>(v: unknown, options: readonly T[], field: string): T {
  if (typeof v !== "string" || !(options as readonly string[]).includes(v)) fail(`invalid ${field}`);
  return v as T;
}

/** Validate an already JSON-parsed body. */
export function validateReport(input: unknown): ValidationResult {
  try {
    return { ok: true, report: parse(input) };
  } catch (e) {
    if (e instanceof Invalid) return { ok: false, status: e.status, error: e.publicMessage };
    throw e;
  }
}

function parse(input: unknown): Report {
  if (!isPlainObject(input)) fail("body must be a JSON object");
  const body = input as Record<string, unknown>;
  onlyKeys(body, ["schema", "kind", "text", "email", "app", "os", "diagnostics", "attachments"], "report");

  if (body.schema !== 1) fail("unsupported schema");
  const kind = oneOf(body.kind, KINDS, "kind");

  if (typeof body.text !== "string") fail("invalid text");
  const text = body.text as string;
  if (text.length > LIMITS.textChars) fail("text too long");
  if (text.trim().length === 0 && kind !== "crash") fail("text is required");

  let email: string | undefined;
  if (body.email !== undefined) {
    if (typeof body.email !== "string" || body.email.length > LIMITS.emailChars || !EMAIL_RE.test(body.email)) {
      fail("invalid email");
    }
    email = body.email as string;
  }

  if (!isPlainObject(body.app)) fail("invalid app");
  const appIn = body.app as Record<string, unknown>;
  onlyKeys(appIn, ["version", "channel", "arch"], "app");
  if (typeof appIn.version !== "string" || !VERSION_RE.test(appIn.version)) fail("invalid app.version");
  const app = {
    version: appIn.version as string,
    channel: oneOf(appIn.channel, ["store", "dev"] as const, "app.channel"),
    arch: oneOf(appIn.arch, ["x64", "arm64"] as const, "app.arch"),
  };

  if (!isPlainObject(body.os)) fail("invalid os");
  const osIn = body.os as Record<string, unknown>;
  onlyKeys(osIn, ["build"], "os");
  if (typeof osIn.build !== "string" || !BUILD_RE.test(osIn.build)) fail("invalid os.build");
  const os = { build: osIn.build as string };

  let diagnostics: Report["diagnostics"];
  if (body.diagnostics !== undefined) {
    if (!isPlainObject(body.diagnostics)) fail("invalid diagnostics");
    const d = body.diagnostics as Record<string, unknown>;
    onlyKeys(d, ["log", "settings"], "diagnostics");
    diagnostics = {};
    if (d.log !== undefined) {
      if (typeof d.log !== "string") fail("invalid diagnostics.log");
      if (utf8Bytes(d.log as string) > LIMITS.logBytes) fail("diagnostics.log too large");
      diagnostics.log = d.log as string;
    }
    if (d.settings !== undefined) {
      if (!isPlainObject(d.settings)) fail("invalid diagnostics.settings");
      if (utf8Bytes(JSON.stringify(d.settings)) > LIMITS.settingsBytes) fail("diagnostics.settings too large");
      diagnostics.settings = d.settings as Record<string, unknown>;
    }
  }

  return { schema: 1, kind, text, email, app, os, diagnostics, attachments: parseAttachments(body.attachments) };
}

function parseAttachments(v: unknown): Attachment[] {
  if (v === undefined) return [];
  if (!Array.isArray(v)) fail("invalid attachments");
  const list = v as unknown[];
  if (list.length > LIMITS.attachments) fail("too many attachments");

  // Cheap size check on the encoded form before decoding anything.
  let encodedTotal = 0;
  for (const a of list) {
    if (!isPlainObject(a)) fail("invalid attachment");
    const att = a as Record<string, unknown>;
    onlyKeys(att, ["name", "type", "data_base64"], "attachment");
    if (typeof att.data_base64 !== "string") fail("invalid attachment data");
    encodedTotal += (att.data_base64 as string).length;
  }
  if (encodedTotal > Math.ceil(LIMITS.attachmentBytes / 3) * 4) tooLarge("attachments too large");

  const used = new Set<string>();
  let decodedTotal = 0;
  return list.map((a) => {
    const att = a as Record<string, unknown>;
    if (typeof att.name !== "string" || att.name.length === 0 || att.name.length > LIMITS.attachmentNameChars) {
      fail("invalid attachment name");
    }
    const type = oneOf(att.type, ATTACHMENT_TYPES, "attachment type");
    const bytes = decodeBase64(att.data_base64 as string);
    if (bytes.length === 0) fail("empty attachment");
    decodedTotal += bytes.length;
    if (decodedTotal > LIMITS.attachmentBytes) tooLarge("attachments too large");
    if (!contentMatchesType(bytes, type)) fail("attachment content does not match its type");
    return { name: uniqueName(sanitizeName(att.name as string, type), used), type, bytes };
  });
}

function decodeBase64(s: string): Uint8Array {
  if (s.length % 4 !== 0 || !BASE64_RE.test(s)) fail("invalid attachment data");
  // Native decoder where the runtime has it (much cheaper on CPU), else atob.
  const native = (Uint8Array as unknown as { fromBase64?: (s: string) => Uint8Array }).fromBase64;
  if (native) {
    try {
      return native(s);
    } catch {
      fail("invalid attachment data");
    }
  }
  let bin: string;
  try {
    bin = atob(s);
  } catch {
    return fail("invalid attachment data");
  }
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function contentMatchesType(b: Uint8Array, type: AttachmentType): boolean {
  switch (type) {
    case "image/png":
      return b.length >= 8 && b[0] === 0x89 && b[1] === 0x50 && b[2] === 0x4e && b[3] === 0x47 &&
        b[4] === 0x0d && b[5] === 0x0a && b[6] === 0x1a && b[7] === 0x0a;
    case "application/x-dmp": // "MDMP"
      return b.length >= 4 && b[0] === 0x4d && b[1] === 0x44 && b[2] === 0x4d && b[3] === 0x50;
    case "application/json":
    case "text/plain":
      try {
        new TextDecoder("utf-8", { fatal: true, ignoreBOM: false }).decode(b);
        return true;
      } catch {
        return false;
      }
  }
}

const EXTENSION: Record<AttachmentType, string> = {
  "image/png": ".png",
  "application/x-dmp": ".dmp",
  "application/json": ".json",
  "text/plain": ".txt",
};

/**
 * Reduce a client-supplied file name to a safe R2 object name: no path parts,
 * only [A-Za-z0-9._-], no leading dots, at most 64 chars, and an extension that
 * matches the declared type.
 */
export function sanitizeName(raw: string, type: AttachmentType): string {
  const base = raw.split(/[\\/]/).pop() ?? "";
  let name = base
    .normalize("NFKD")
    .replace(/[̀-ͯ]/g, "")
    .replace(/[^A-Za-z0-9._-]+/g, "_")
    .replace(/_{2,}/g, "_")
    .replace(/\.{2,}/g, ".")
    .replace(/^[._-]+/, "");
  const ext = EXTENSION[type];
  if (name.toLowerCase().endsWith(ext)) name = name.slice(0, -ext.length);
  name = name.replace(/[._-]+$/, "").slice(0, 64 - ext.length);
  return (name || "file") + ext;
}

function uniqueName(name: string, used: Set<string>): string {
  let candidate = name;
  const dot = name.lastIndexOf(".");
  for (let i = 2; used.has(candidate.toLowerCase()); i++) {
    candidate = `${name.slice(0, dot)}-${i}${name.slice(dot)}`;
  }
  used.add(candidate.toLowerCase());
  return candidate;
}
