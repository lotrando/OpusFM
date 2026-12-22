# The error report API (api.opusfm.works)

The server side is its own project (Laravel 11, an API only; the developer's repository `opusfm-api`). Nothing of a
report is public. Reports are read by Claude (Claude Opus), an AI model made by Anthropic: it sorts out duplicates,
finds the cause in the code and writes the fix; Miroslav Klika, the author of OpusFM, decides what is fixed first
and tests every fix thoroughly before it is released.

OpusFM sends an error report from its "Report a problem" dialog (also offered after a crash) to

```
POST https://api.opusfm.works/report
Content-Type: application/json
Accept: application/json
User-Agent: OpusFM/<version>
```

It uses `curl`. A report that cannot be sent (no network, an error answer) is kept in
`~/.local/share/opusfm/reports/pending/report-<date>.json` and sent again 20 s after the next start of OpusFM.
Sent reports are listed in `~/.local/share/opusfm/reports/sent.txt` (`#42  report-20261128-173000.json`).

## The body (JSON)

| Field | Type | What |
|---|---|---|
| `version` | string | OpusFM version, e.g. `0.8.190` |
| `parts` | string | optional parts it was built with, space separated: e.g. `claude github libsecret mpv share sourceview taglib torrent tox vte webkit` |
| `gtk` | string | GTK version, e.g. `4.22.5` |
| `kernel` | string | `uname -r` and the machine, e.g. `7.3.5-zen1-x86_64 x86_64` |
| `session` | string | `XDG_SESSION_TYPE / XDG_CURRENT_DESKTOP`, e.g. `wayland / Hyprland` |
| `crashed` | bool | `true` = the last run ended unexpectedly (the log is that of the crashed run) |
| `created` | string | ISO 8601 time on the user's computer, e.g. `2026-11-28T17:30:00+01` |
| `text` | string | what the user wrote or dictated (may be empty) |
| `email` | string | the user's e-mail for an answer, empty = none |
| `log` | string | the end of `debug.log` (at most 64 KiB); see below |
| `screenshot` | string | optional: a picture, base64 |
| `screenshot_type` | string | with `screenshot`: `image/png` or `image/jpeg` |

The body can be a few MB with a picture (a PNG of the OpusFM window); allow ~25 MB.

## The answer

Any `2xx` means the report was taken. OpusFM looks for a number in the JSON answer and shows it to the user
("Thank you! Your report is #42"):

```
HTTP/1.1 201 Created
Content-Type: application/json

{"id": 42}
```

Anything else (4xx, 5xx, no answer) = not taken: OpusFM keeps the report and tries again at the next start.
So answer `2xx` only when the report is stored.

## The log

`~/.config/opusfm/debug.log`, the run before is `debug.1.log`. It starts with a header:

```
=== OpusFM 0.8.190 started 2026-11-28 17:30:00 +0100
=== parts: claude github libsecret mpv sourceview torrent tox webkit
=== GTK 4.22.5, GLib 2.86.0, kernel 7.3.5-zen1 x86_64, session wayland / Hyprland
=== the last run did NOT end normally (crash?)
```

then lines with the time of day (`17:30:05.123 bar run: fn=copy`), GLib / GTK warnings
(`17:30:06.001 CRITICAL Gtk: …`), and after a crash:

```
*** CRASH: SIGSEGV (invalid memory access)
*** backtrace:
/usr/bin/opusfm(_ZN9FilePanel4loadEP5GFile+0x1a4)[0x55d1c2b3e4f4]
…
*** end
```

Duplicates: the same crash has the same first frames of the backtrace (the function names, without the
addresses) and the same version.

## On the server

- Statuses: `new`, `confirmed`, `fixed` (with `fixed_in`, e.g. `0.8.272`), `duplicate` (of `#N`), `notabug`,
  `wontfix`. A report with the same crash as an earlier one is marked a duplicate of it at once, and the earlier one
  counts how many people hit it.
- When a report becomes `fixed` and its sender left an e-mail, the server writes to them once ("your report #42 is
  fixed in OpusFM 0.8.x"), the senders of its duplicates too.
- For the developer and Claude, with a token: `GET /reports` (`?status=new,confirmed`), `GET /reports/{id}`,
  `GET /reports/{id}/picture`, `PATCH /reports/{id}` (status, fixed_in, duplicate_of, title, priority),
  `POST /reports/{id}/comments`.
