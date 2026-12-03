# TorchOfBuilding Discord: server setup

A plan for the community server, and how it connects to the app, the feedback Worker and the release script. Start
small: a few active channels feel alive, twenty empty ones feel dead. Add channels when a topic keeps coming up.

## 1. Create the server

1. Discord → **+** (Add a Server) → **Create My Own** → **For a club or community**. Name: `TorchOfBuilding`.
   Icon: `app/icon/TorchOfBuilding.svg` exported at 512×512.
2. **Server Settings → Enable Community**. It turns on the rules screen, the announcement channel type, the
   onboarding questions and Server Insights, and requires: verified email for members, explicit-media filter for
   everyone, a rules channel and a moderators' updates channel (use `#rules` and `#mod-log` below).
3. **Safety Setup**: verification level **Medium** (account older than 5 minutes), **AutoMod** on with the
   built-in "commonly flagged words", "spam content" and "mention spam" (block at 5 mentions) filters, DM and raid
   alerts on.

## 2. Roles

Top to bottom (a role can manage only those under it):

| Role | Who | Permissions beyond @everyone |
|---|---|---|
| **Maintainer** | the project owner | Administrator |
| **Moderator** | trusted helpers | Manage Messages, Timeout Members, Manage Threads, Kick, View Audit Log |
| **Contributor** | anyone with a merged PR or a confirmed mechanics test | none (a colour; access to `#dev`) |
| **Tester** | players who check builds against in-game dummy runs | none (a colour; access to `#dummy-tests`) |
| **Release pings** | self-assigned (onboarding) | none; pinged by release posts if you choose to |
| @everyone | everyone | read and write the public channels; no @everyone/@here, no embeds or files in `#announcements` |

Turn **"Mention @everyone, @here and All Roles"** off for every role except Maintainer and Moderator.

## 3. Channels

**INFO** (read-only for @everyone)
- `#rules`: the rules below, one message.
- `#announcements` (Announcement channel): new versions; the release script posts here (section 5). Followable,
  so other servers can follow it.
- `#start-here`: what the app is, the download link (GitHub Releases), how to import from the game, the FAQ.

**COMMUNITY**
- `#general`
- `#builds` (Forum channel): one post per build, tags per hero (Rosa, Gemma, Youga, Mia, ...) and per skill type
  (Spell, Attack, Minion, DoT). Ask posters to paste the app's **share code** so others can open the build.
- `#dps-questions` (Forum): "why does the app say X", with tags `answered` / `mechanic` / `app bug`.
- `#mechanics`: game mechanics in general; where in-game findings get discussed before they reach the engine.

**FEEDBACK**
- `#bug-reports` (Forum): manual reports, tags `new` / `confirmed` / `fixed` / `not a bug`. Pin a post saying that
  **Help → Report a bug** in the app is the fastest way (it attaches the build), and link GitHub Issues.
- `#app-reports` (read-only): the Worker posts each report sent from the app here (section 4). Moderators may
  open a thread on a post to ask the player for more.
- `#suggestions` (Forum): feature requests, tags `planned` / `maybe` / `no`.

**TESTING** (Tester and Contributor only)
- `#dummy-tests`: in-game dummy runs (video or meter screenshot + the build's share code) to check numbers against.
  These are what the project calls "references"; note the date and game version.

**DEV** (Contributor only)
- `#dev`: code, the parser, data scrapes.

**STAFF** (Maintainer and Moderator only)
- `#shared-builds` (read-only): the Worker's notices of opted-in build uploads with their unread lines (section 4).
  Private: players agreed to share builds with the maintainers, not with everyone.
- `#mod-log`: Community's updates channel, AutoMod alerts.

## 4. Feedback Worker → Discord

The Worker (`worker/`) posts, when its secret is set:

| Secret | Channel | What a post holds |
|---|---|---|
| `DISCORD_REPORTS_WEBHOOK` | `#app-reports` | `[Bug]`/`[Crash]` title linked to its GitHub issue, the text, version, the app's DPS, whether a build/screenshot is attached |
| `DISCORD_BUILDS_WEBHOOK` | `#shared-builds` (private) | hero, skill, version, DPS, up to 15 unread lines and 10 import notes; never the build file or install id |

Make a webhook in each channel (**Edit Channel → Integrations → Webhooks → New Webhook**, name it
`TorchOfBuilding`, give it the app icon, **Copy Webhook URL**), then from `worker\`:

```powershell
npx.cmd wrangler@4 secret put DISCORD_REPORTS_WEBHOOK
```

```powershell
npx.cmd wrangler@4 secret put DISCORD_BUILDS_WEBHOOK
```

A webhook URL is a password for posting to that channel: never put it in a file in the repo. Posts never ping
anyone (`allowed_mentions` is empty), so a report titled "@everyone" cannot ping the server. If a URL leaks,
delete the webhook in Discord and make a new one.

## 5. Releases → `#announcements`

`tools\release\publish.ps1` posts the version's patch notes to Discord after the GitHub release when
`TOB_DISCORD_RELEASE_WEBHOOK` is set (drafts are not posted). Make a webhook in `#announcements`, then once:

```powershell
[Environment]::SetEnvironmentVariable("TOB_DISCORD_RELEASE_WEBHOOK", "<webhook url>", "User")
```

(open a new PowerShell afterwards). Then **Publish** the post in `#announcements` (the button under it) so the
servers that follow the channel get it too. To ping the **Release pings** role, mention it by hand in a reply; the
script's post pings no one.

## 6. Invite link in the app and README

1. `#start-here` → **Invite People** → **Edit invite link** → expire **Never**, max uses **No limit**. (With
   Community on and a few members, a vanity link needs Level 3 boosts; a plain invite is fine.)
2. The link is the default of `TOB_DISCORD_URL` in `app/CMakeLists.txt` (today `https://discord.gg/t8htdDwbqK`),
   and the app shows **Help → Join the Discord...**; empty hides it. A build folder configured before keeps its
   cached value: `cmake --preset msvc -DTOB_DISCORD_URL=<link>` once there.
3. The same link is in `README.md` (Community).
4. Add the link to the GitHub repo's **About** box and to the next patch notes.

## 7. Onboarding (Server Settings → Onboarding)

- Default channels: `#start-here`, `#announcements`, `#general`, `#builds`, `#bug-reports`.
- Question 1, "What brings you here?" (multiple): *Using the app* → `#builds`, `#dps-questions`; *Reporting bugs* →
  `#bug-reports`; *I test builds in game* → asks a Moderator for **Tester** (don't self-grant it: those runs become
  references); *I want to contribute code* → `#dev` request.
- Question 2, "Ping me for new versions?" → **Release pings**.

## 8. Rules (paste into `#rules`)

1. Be civil. No harassment, slurs or personal attacks.
2. Stay on topic: Torchlight Infinite builds and TorchOfBuilding.
3. No account selling, RMT, cheats, bots or exploits.
4. No piracy or leaked client data. Game art and data belong to XD; TorchOfBuilding is a fan-made tool.
5. Bug reports: say which version (the window title shows it) and paste the build's share code.
6. Numbers from the app are estimates. "The app says X but my dummy shows Y" is welcome: post both, with the build.
7. No DMs to strangers without asking. No advertising other servers.
8. Moderators' calls are final; appeal to the Maintainer in DM.

## 9. Bots (optional)

Start with none: AutoMod, Forum channels, webhooks and onboarding cover the basics. Add only for a real need:
- GitHub feed of commits or issues: a GitHub webhook pointed at a Discord webhook URL with `/github` on the end
  (repo **Settings → Webhooks**, content type JSON). Put it in `#dev`, not a public channel: it is noisy.
- Anything with "Administrator" asked at install: don't.
