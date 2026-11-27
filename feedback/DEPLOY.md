# Deploying the Wincast feedback endpoint

About 20 minutes, once. Everything runs inside the free tiers of Cloudflare
(Workers, Durable Objects, R2) and GitHub. All commands are PowerShell, run from
this `feedback` folder.

> The endpoint URL ends up in the open-source app, so it is public by design.
> Abuse is handled by the per-IP and global hourly limits, size caps and strict
> validation, not by a hidden key. Nothing in this folder is secret; the two
> secrets below live only in Cloudflare.

## 1. Create a Cloudflare account

1. Sign up at <https://dash.cloudflare.com/sign-up> and verify your e-mail.
2. In the dashboard open **R2 Object Storage** once and enable it. Cloudflare
   may ask for a payment method to turn R2 on; usage inside the free tier
   (10 GB stored, millions of operations a month) is not charged.

## 2. Install the tools and log in

```powershell
npm install
```

```powershell
npx wrangler login
```

A browser window asks you to allow Wrangler on your account.

## 3. Create the private R2 bucket

```powershell
npx wrangler r2 bucket create wincast-feedback-reports
```

Buckets are private by default. Do **not** enable "Public access" or an
`r2.dev` URL for it. Optional but recommended for privacy, delete attachments
automatically after 30 days (with the daily cap below this keeps the bucket inside R2's 10 GB free tier):

```powershell
npx wrangler r2 bucket lifecycle add wincast-feedback-reports expire-reports reports/ --expire-days 30
```

## 4. Create the private GitHub repository

On <https://github.com/new>: name `wincast-feedback`, **Private**, no template.
Or with the GitHub CLI:

```powershell
gh repo create wincast-feedback --private --description "Wincast in-app feedback (private)"
```

Optional: pre-create the kind labels so they get colours (any missing label,
such as a new `v:1.0.1`, is added by GitHub when the issue is filed):

```powershell
"bug","idea","question","ai_answer","crash","controller" | ForEach-Object { gh label create "kind:$_" --repo YOUR_GITHUB_USER/wincast-feedback }
```

## 5. Create a fine-grained token (Issues only, this repo only)

1. Open <https://github.com/settings/personal-access-tokens/new>.
2. **Token name**: `wincast-feedback-worker`. **Expiration**: up to 1 year (put
   a reminder in your calendar to rotate it, step 10).
3. **Resource owner**: your account.
4. **Repository access**: *Only select repositories* → `wincast-feedback`.
5. **Permissions** → Repository permissions → **Issues: Read and write**.
   Leave everything else at *No access* (GitHub adds *Metadata: Read-only*
   automatically; that is required and harmless).
6. **Generate token** and copy it (you see it once).

## 6. Point the config at your account

Edit `wrangler.toml` and replace the placeholder:

```toml
GH_OWNER = "YOUR_GITHUB_USER"
```

`GH_REPO` is already `wincast-feedback`. The limits (`PER_IP_HOURLY_LIMIT = 10`,
`GLOBAL_HOURLY_LIMIT = 60`, `GLOBAL_DAILY_LIMIT = 150`) can stay as they are: the
daily cap is what bounds R2 storage, whatever a spammer sends.

## 7. Deploy

```powershell
npx wrangler deploy
```

On the first deploy Wrangler may ask you to pick a `workers.dev` subdomain. It
prints the URL, for example `https://feedback.YOURNAME.workers.dev`. The subdomain
is account-wide and public (it ends up in the app), so pick a neutral one, not
your e-mail name.
Until step 8 is done the endpoint answers `503 service not configured`, which
is expected.

## 8. Set the two secrets

GitHub token (paste it when asked):

```powershell
npx wrangler secret put GH_TOKEN
```

Rate-limit key: a random value that keys the hourly counters so they cannot be
linked back to an IP. Generate one, then paste it when asked:

```powershell
node -e "console.log(require('crypto').randomBytes(32).toString('hex'))"
```

```powershell
npx wrangler secret put RATE_LIMIT_KEY
```

Secrets take effect immediately, no redeploy needed.

## 9. Smoke test

Set the URL once (use the one from step 7):

```powershell
$u = "https://feedback.YOURNAME.workers.dev"
```

Health check, expect `{"ok":true}`:

```powershell
curl.exe -s "$u/v1/health"
```

Send a test report, expect `201` and `{"id":"WC-......"}`:

```powershell
'{"schema":1,"kind":"bug","text":"Smoke test from DEPLOY.md\nPlease close me.","app":{"version":"0.0.0-smoke","channel":"dev","arch":"x64"},"os":{"build":"10.0.26300"}}' | Out-File -Encoding utf8 smoke.json
```

```powershell
curl.exe -s -i -X POST "$u/v1/report" -H "Content-Type: application/json" --data-binary "@smoke.json"
```

Check that an issue titled `[bug] Smoke test from DEPLOY.md` appeared in
`wincast-feedback` with the labels `kind:bug`, `v:0.0.0-smoke` and
`channel:dev`, then close it. A bad request must give `400`:

```powershell
curl.exe -s -i -X POST "$u/v1/report" -H "Content-Type: application/json" --data-binary "{}"
```

Clean up:

```powershell
Remove-Item smoke.json
```

If the report returns `502`, the token or `GH_OWNER` is wrong: the report is
kept in R2 as `reports/<id>/issue-pending.json`. Fix the setting and send again.

## 10. Later

- **Rotate the token** before it expires: make a new one (step 5), run
  `npx wrangler secret put GH_TOKEN` again, then delete the old token on GitHub.
- **Read an attachment** listed in an issue:

  ```powershell
  npx wrangler r2 object get wincast-feedback-reports/reports/WC-ABC234/crash.dmp --remote --file crash.dmp
  ```

- **Logs**: the dashboard (Workers → feedback → Logs) shows one line per
  request with the report id and outcome. Per-request invocation logs are off
  on purpose. `npx wrangler tail` streams live requests *including client IPs*
  in their headers; it stores nothing, but don't save its output.
- **Free plan CPU**: Workers Free allows 10 ms CPU per request. Ordinary reports
  use a fraction of that; a report with a near-2 MB dump may occasionally go
  over. If you see `Exceeded CPU` errors for crash reports, either ask the app
  to send smaller dumps or move to Workers Paid.
- **Optional e-mail notice per report**: enable Email Routing on a domain you
  have on Cloudflare, add and verify your address as a destination, then in
  `wrangler.toml` uncomment `NOTIFY_EMAIL`, `NOTIFY_FROM` (an address on that
  domain) and the `[[send_email]]` block with the same destination, and run
  `npx wrangler deploy`. The notice carries only the kind, id, version and the
  issue link.
- **Local testing** with `npm run dev` needs a `.dev.vars` file (git-ignored)
  with `GH_TOKEN=...` and `RATE_LIMIT_KEY=...`. With a real token it files real
  issues.
