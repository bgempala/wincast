import type { Report } from "./schema";

/** GitHub rejects bodies over 65,536 characters; stay well under in bytes. */
export const MAX_BODY_BYTES = 60_000;

const encoder = new TextEncoder();
const bytes = (s: string): number => encoder.encode(s).length;

export interface StoredFile {
  key: string;
  type: string;
  size: number;
}

export interface IssueDraft {
  title: string;
  labels: string[];
  body: string;
  /** Diagnostics too big for the issue, to be written to R2 next to the attachments. */
  overflow: { name: string; type: string; content: string }[];
}

/**
 * Wrap untrusted text in a code fence longer than any backtick run inside it,
 * so it renders verbatim: no markdown, HTML, images, @mentions or #refs.
 */
export function fence(text: string, lang = ""): string {
  const longest = Math.max(0, ...(text.match(/`+/g) ?? []).map((m) => m.length));
  const f = "`".repeat(Math.max(3, longest + 1));
  return `${f}${lang}\n${text}\n${f}`;
}

export function issueTitle(report: Report): string {
  const firstLine = report.text.split(/\r?\n/).map((l) => l.trim()).find((l) => l.length > 0) ?? "";
  const summary = firstLine.replace(/[\x00-\x1f\x7f]/g, " ") || (report.kind === "crash" ? "Crash report" : "Report");
  const chars = Array.from(summary);
  const short = chars.length > 80 ? chars.slice(0, 79).join("") + "…" : summary;
  return `[${report.kind}] ${short}`;
}

export function issueLabels(report: Report): string[] {
  return [`kind:${report.kind}`, `v:${report.app.version}`, `channel:${report.app.channel}`];
}

function formatSize(n: number): string {
  return n < 1024 ? `${n} B` : n < 1024 * 1024 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1024 / 1024).toFixed(2)} MB`;
}

/** Keep the last lines of `log` that fit in `budget` bytes (recent lines matter most). */
function tailToFit(log: string, budget: number): string {
  if (budget <= 0) return "";
  const lines = log.split("\n");
  const kept: string[] = [];
  let used = 0;
  for (let i = lines.length - 1; i >= 0; i--) {
    const cost = bytes(lines[i]!) + 1;
    if (used + cost > budget) break;
    kept.unshift(lines[i]!);
    used += cost;
  }
  return kept.join("\n");
}

export function buildIssue(id: string, report: Report, files: StoredFile[], receivedAt: Date): IssueDraft {
  const overflow: IssueDraft["overflow"] = [];
  const prefix = `reports/${id}/`;

  const head = [
    `**Report** \`${id}\` · **kind** \`${report.kind}\` · received ${receivedAt.toISOString()}`,
    `**Wincast** \`${report.app.version}\` (${report.app.channel}, ${report.app.arch}) · **Windows build** \`${report.os.build}\``,
    `**Reply-to email** ${report.email ? `\`${report.email}\`` : "_none given_"}`,
    "",
    "### Text",
    report.text.length > 0 ? fence(report.text) : "_No text (crash report)._",
  ].join("\n");

  let settingsSection = "";
  const settings = report.diagnostics?.settings;
  if (settings !== undefined) {
    let json = JSON.stringify(settings, null, 2);
    if (bytes(json) > 24_000) json = JSON.stringify(settings);
    settingsSection = `\n\n### Settings\n${fence(json, "json")}`;
    if (bytes(head) + bytes(settingsSection) > MAX_BODY_BYTES - 4_000) {
      overflow.push({ name: "settings.json", type: "application/json", content: JSON.stringify(settings, null, 2) });
      settingsSection = `\n\n### Settings\n_Too large for the issue; stored at \`${prefix}settings.json\`._`;
    }
  }

  let attachmentsSection = "";
  const log = report.diagnostics?.log;
  const listFiles = (extra: StoredFile[]) => {
    const all = [...files, ...extra];
    return all.length === 0
      ? ""
      : "\n\n### Attachments (R2)\n" + all.map((f) => `- \`${f.key}\` (${f.type}, ${formatSize(f.size)})`).join("\n");
  };
  const overflowFiles = (): StoredFile[] =>
    overflow.map((o) => ({ key: prefix + o.name, type: o.type, size: bytes(o.content) }));

  let logSection = "";
  if (log !== undefined && log.length > 0) {
    const lineCount = log.split("\n").length;
    const full = `\n\n<details><summary>Diagnostics log (${lineCount} lines)</summary>\n\n${fence(log)}\n\n</details>`;
    attachmentsSection = listFiles(overflowFiles());
    if (bytes(head + settingsSection + full + attachmentsSection) <= MAX_BODY_BYTES) {
      logSection = full;
    } else {
      overflow.push({ name: "log.txt", type: "text/plain", content: log });
      attachmentsSection = listFiles(overflowFiles());
      const note = `[earlier lines truncated; full log at ${prefix}log.txt]`;
      const shell = (inner: string, kept: number) =>
        `\n\n<details><summary>Diagnostics log (last ${kept} of ${lineCount} lines, truncated)</summary>\n\n${fence(inner)}\n\n</details>`;
      // Fence length can grow by a few chars; leave slack for it.
      const budget = MAX_BODY_BYTES - bytes(head + settingsSection + attachmentsSection + shell(note + "\n", 99999)) - 64;
      const tail = tailToFit(log, budget);
      const kept = tail.length === 0 ? 0 : tail.split("\n").length;
      logSection = shell(`${note}\n${tail}`, kept);
    }
  } else {
    attachmentsSection = listFiles(overflowFiles());
  }

  const body = head + settingsSection + logSection + attachmentsSection + "\n";
  return { title: issueTitle(report), labels: issueLabels(report), body, overflow };
}
