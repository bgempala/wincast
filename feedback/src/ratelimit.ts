import { DurableObject } from "cloudflare:workers";

// Fixed-window hourly counters.
//
// Privacy: the client IP never reaches this object. The Worker names each
// counter HMAC-SHA256(RATE_LIMIT_KEY, "<hour>|<ip>"), so the stored state is a
// bare number under an opaque id that changes every hour, and an alarm deletes
// it when the hour ends. Without the secret nobody can test whether a given IP
// sent a report; with it, only for the current hour.

export class RateLimiter extends DurableObject {
  /** Count one hit; returns false once `limit` is exceeded in this window. */
  async hit(limit: number, windowEndsAt: number): Promise<boolean> {
    const count = ((await this.ctx.storage.get<number>("count")) ?? 0) + 1;
    await this.ctx.storage.put("count", count);
    if ((await this.ctx.storage.getAlarm()) === null) {
      await this.ctx.storage.setAlarm(windowEndsAt);
    }
    return count <= limit;
  }

  override async alarm(): Promise<void> {
    await this.ctx.storage.deleteAll();
  }
}

const HOUR_MS = 3_600_000;
const encoder = new TextEncoder();

async function counterName(key: string, scope: string, hour: number): Promise<string> {
  const k = await crypto.subtle.importKey("raw", encoder.encode(key), { name: "HMAC", hash: "SHA-256" }, false, [
    "sign",
  ]);
  const mac = new Uint8Array(await crypto.subtle.sign("HMAC", k, encoder.encode(`${hour}|${scope}`)));
  return Array.from(mac, (b) => b.toString(16).padStart(2, "0")).join("");
}

export interface LimitResult {
  allowed: boolean;
  retryAfterSeconds: number;
}

const DAY_MS = 24 * HOUR_MS;

/**
 * Apply the per-client and global hourly limits and the global daily limit.
 * `clientIp` is used only to derive the HMAC name above; it is not returned,
 * stored or logged.
 *
 * The daily cap is the cost ceiling: with at most `globalDaily` reports of
 * about 2 MB a day and R2 objects expiring after 30 days, the bucket cannot
 * grow past roughly the R2 free tier, however many clients send.
 */
export async function checkLimits(
  ns: DurableObjectNamespace<RateLimiter>,
  key: string,
  clientIp: string,
  perClient: number,
  global: number,
  globalDaily: number,
  now = Date.now(),
): Promise<LimitResult> {
  const hour = Math.floor(now / HOUR_MS);
  const windowEndsAt = (hour + 1) * HOUR_MS;
  const retryAfterSeconds = Math.max(1, Math.ceil((windowEndsAt - now) / 1000));

  const client = ns.get(ns.idFromName(await counterName(key, `ip:${clientIp}`, hour)));
  if (!(await client.hit(perClient, windowEndsAt))) return { allowed: false, retryAfterSeconds };

  const all = ns.get(ns.idFromName(await counterName(key, "global", hour)));
  if (!(await all.hit(global, windowEndsAt))) return { allowed: false, retryAfterSeconds };

  const day = Math.floor(now / DAY_MS);
  const dayEndsAt = (day + 1) * DAY_MS;
  const daily = ns.get(ns.idFromName(await counterName(key, "global-day", day)));
  if (!(await daily.hit(globalDaily, dayEndsAt))) {
    return { allowed: false, retryAfterSeconds: Math.max(1, Math.ceil((dayEndsAt - now) / 1000)) };
  }

  return { allowed: true, retryAfterSeconds: 0 };
}
