# Privacy

TorchOfBuilding works offline. It sends something over the internet only in the two cases below, and only to its
own feedback service (a Cloudflare Worker run by the TorchOfBuilding maintainer; its code is in [`worker/`](worker/)).
Apart from that, it talks to TLI Companion only when you use its build links (below), and asks GitHub for the list of
releases to look for updates (see the end).

## Bug reports (Help → Report a bug)

Only when you press **Send**. A report becomes a **public issue** on
[GitHub](https://github.com/tlidpscalc/TorchOfBuilding/issues) and holds:

- what you type (title, what happened, what you expected),
- the app's version, your Windows version and the DPS the app showed,
- if ticked: your build file and a picture of the TorchOfBuilding window (both public, linked from the issue),
- the random install id described below (kept with the report, not shown in the issue).

The report's title, text, version and issue link are also posted to the TorchOfBuilding Discord server.

The same report is offered after the app closed unexpectedly; nothing is sent unless you send it.

## Sharing builds (off unless you say yes)

The app asks once. With your yes (changeable any time under **Settings → Share builds to improve the calculator**),
each time you save a build or import one from the game it sends:

- the build file and its DPS, hero and main skill,
- the affix lines the calculator could not read,
- after **Import from game**: what the import could not read (for example an unknown item id), and the numbers of
  your in-game character sheet that the game wrote to its log (Damage, Crit, Speed, ... as the game shows them).

This tells us which affixes and items players use that TorchOfBuilding does not handle yet, and where its numbers
differ from the game's. Builds you share are not published. The maintainers see a short notice of each in a private
Discord channel: hero, main skill, DPS, version and the unread lines (not the build file, nor your install id).

## Build links (TLI Companion)

Short build links are made and stored by **TLI Companion** ([tlicompanion.com](https://tlicompanion.com)), a site run
by another developer, not by TorchOfBuilding. The app uses it only when you ask:

- **Import / Share → Share as link**, and only when you press **Create link**: it uploads the build's share code
  (the whole build file, including your Config, notes and dummy runs if the build has any) and the title and name you
  typed. **Anyone with the link can see the build.** No install id or API key is sent. The app keeps the link's
  delete key on your PC, so **Remove link** can take it down again; TLI Companion's own terms and privacy apply to
  what it stores.
- **Import / Share → Import share code or link**, when you paste a link: it fetches that build's share code from
  tlicompanion.com. Nothing about you or your builds is sent; TLI Companion sees the request as it sees any visit.
- **Open in TorchOfBuilding** buttons on websites (`torchofbuilding://import/...` links): a link holding a TLI
  Companion build id is fetched from tlicompanion.com as above; one holding a share code is read on your PC. To make
  these links work, the app adds an entry for them under your Windows user's registry
  (`HKEY_CURRENT_USER\Software\Classes\torchofbuilding`) when it starts; **Settings → Open torchofbuilding:// links
  from websites** turns that off and removes it.

## What is never sent

- Your game log (`UE_game.log`). The app reads it on your PC; only what it imported into the build can be shared, as
  above.
- Your name, your character's name, your account or anything from your PC other than the above.

## What is stored, and for how long

- **No IP addresses.** The service does not keep request logs; Cloudflare, which runs it, handles the connection
  as for any website ([Cloudflare's privacy policy](https://www.cloudflare.com/privacypolicy/)).
- Uploads carry a **random install id** the app makes on your PC. It only tells two uploads from the same install
  apart, so one player saving the same build often counts once. It is not linked to you.
- Shared builds and counts of unreadable lines are kept while TorchOfBuilding is developed. Reports stay as GitHub
  issues.

## Update checks

Once a day when it starts (switch it off under **Settings → Check for updates on start**), and whenever you choose
**Help → Check for updates**, the app asks GitHub's public release list whether a newer version exists. Nothing about
you or your builds is sent; GitHub sees the request as it sees any visit
([GitHub's privacy statement](https://docs.github.com/site-policy/privacy-policies/github-general-privacy-statement)).
An update downloads the new version from GitHub and checks it against its published checksum before anything is
replaced.

## Removing your data

Open an issue, or ask the maintainer through GitHub, with your install id (**Settings → Copy my install id**), and its
uploads will be deleted.
