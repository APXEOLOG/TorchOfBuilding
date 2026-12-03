# Feedback Worker

The small Cloudflare service behind the app's **Help → Report a bug** and its opt-in build sharing
([PRIVACY.md](../PRIVACY.md) says what is sent). It turns reports into GitHub issues with its own token, so no
secret ships in the app, and keeps shared builds in Cloudflare D1 (counts) and KV (files). Free plan, no card.

## Test

```powershell
cd worker
npm.cmd test
```

No packages to install: the tests run the Worker against Node's built-in SQLite with the real `schema.sql`.

## First deploy (once)

Run these from `worker\` in PowerShell, after installing Cloudflare's tool there once (it is pinned in
`package-lock.json` and kept in `node_modules`, which git ignores):
```powershell
npm.cmd install
```
npm skips the install scripts of `esbuild` and `workerd` unless approved; deploying works without them. Its audit
warns about `ws` inside Miniflare, the local test server (`wrangler dev`); the deployed Worker does not include it.
Do not run `npm audit fix --force`: it goes back to Wrangler 3.

(`npx.cmd`, not `npx`: on a PC where PowerShell scripts are disabled, plain `npx` is blocked.)

1. Sign in to Cloudflare (opens the browser):
   ```powershell
   npx.cmd wrangler login
   ```
2. Create the database and the file store, and paste the two ids they print into `wrangler.toml`
   (`database_id` and the KV `id`):
   ```powershell
   npx.cmd wrangler d1 create tob-feedback
   npx.cmd wrangler kv namespace create tob-feedback-files
   ```
3. Create the tables:
   ```powershell
   npx.cmd wrangler d1 execute tob-feedback --remote --file=schema.sql
   ```
4. A GitHub token for the Worker: github.com → Settings → Developer settings → Fine-grained tokens → Generate.
   Repository access: only `tlidpscalc/TorchOfBuilding`; permissions: **Issues: Read and write**, nothing else.
   Then store it, and an admin password of your choosing for the summary page, as Worker secrets (each command asks
   for the value; it is never written to a file):
   ```powershell
   npx.cmd wrangler secret put GITHUB_TOKEN
   npx.cmd wrangler secret put ADMIN_TOKEN
   ```
5. Deploy:
   ```powershell
   npx.cmd wrangler deploy
   ```
   It prints the address, `https://tob-feedback.<your-subdomain>.workers.dev`. Put it in `wrangler.toml` as
   `PUBLIC_URL` and deploy once more, so issue links point at it.
6. Check it answers:
   ```powershell
   curl.exe https://tob-feedback.<your-subdomain>.workers.dev/v1/health
   ```
   (`curl.exe`: Windows PowerShell 5.1's `Invoke-RestMethod` fails with "Could not create SSL/TLS secure channel".
   A new subdomain's certificate can take a few minutes; until then the connection fails too.)

## Discord (optional)

Each new report and each newly shared build can also be posted to a Discord channel. In Discord: the channel's
**Edit Channel → Integrations → Webhooks → New Webhook → Copy Webhook URL**, then store it as a secret:

```powershell
npx.cmd wrangler secret put DISCORD_REPORTS_WEBHOOK
npx.cmd wrangler secret put DISCORD_BUILDS_WEBHOOK
```

Reports go out as the issue's title, text, version and link (the issue is public already). Shared builds go out as
hero, skill, version, DPS and their unread lines, never the build file: point that one at a private channel. Either
can be left unset. A Discord failure is logged and never fails the report or upload. `npx.cmd wrangler secret
delete <NAME>` stops it. The server's layout: [docs/discord-setup.md](../docs/discord-setup.md).

## The app side

The release build is configured with the address (an empty one hides the features):

```powershell
cmake --preset msvc -DTOB_FEEDBACK_URL=https://tob-feedback.<your-subdomain>.workers.dev
```

The environment variable `TOB_FEEDBACK_URL` overrides it at run time (for `npx.cmd wrangler dev`, or the window check's
stand-in server: `TOB_FEEDBACK_URL=http://127.0.0.1:47123`).

## Reading what came in

```powershell
curl.exe -H "Authorization: Bearer <your ADMIN_TOKEN>" https://tob-feedback.<your-subdomain>.workers.dev/v1/admin/summary
```

It lists the counts, the unsupported affix lines most players hit, what game imports could not read, and the most
used skills and heroes. Anything else: `npx.cmd wrangler d1 execute tob-feedback --remote --command "SELECT ..."`.
A shared build's file is in KV under `builds/<hash>.json`.

## Limits

Per install: 5 reports and 200 build uploads a day, 10 requests a minute; 100 reports a day overall. Reports up to
6 MB (a 4 MB screenshot), builds up to 2 MB.
