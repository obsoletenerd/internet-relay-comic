# Internet Relay Comic (IRComic)

A native macOS IRC client that renders your conversations as comic strips,
built on the actual composition engine from Microsoft Comic Chat (1996),
which Microsoft open-sourced under MIT in July 2026.

It is a real, daily-usable IRC client with TLS, SASL, auto-reconnect, multiple
channels, image embeds... that happens to draw everything as comics.

![Internet Relay Comic - Welcome Screen](https://codeberg.org/obsoletenerd/internet-relay-comic/raw/branch/main/meta/internet-relay-chat-welcome.png)

![Internet Relay Comic - Settings](https://codeberg.org/obsoletenerd/internet-relay-comic/raw/branch/main/meta/internet-relay-chat-settings.png)

## What it does

Every message anyone sends becomes part of a comic strip. The original Comic
Chat "expert system" (ported line-for-line) decides everything per message:

- Emotion inference from text:
  - ALL CAPS > shouting
  - "lol"/"hehe" > laughing
  - ":(" > sad
  - "Hi"/"Bye" > waving
  - ...and so on (the original's rule tables)
- Pose selection: each character picks a face/body pose nearest the
  inferred emotion on an angle+intensity wheel, rotating between equivalent
  poses so it doesn't repeat.
- Panel composition: who appears, who faces whom, when to cut to a new
  panel, when to zoom in.
- Balloon layout: wavy hand-drawn-style speech clouds (Beta-splines) with
  bezier tails routed down to the speaker's head, stacked so they don't
  collide. Overflow splits across panels with "..." continuations.

The 27 original characters and 8 backdrops ship in the app (MIT-licensed art
from the Microsoft archive).

Deliberately **not** implemented: the original's metadata suffix that
encoded character/pose into messages as it's the thing that got Comic Chat
users kicked out of channels in the 90s, and nothing is left to interop
with. 

Your messages are clean plain text to everyone else, this is just
for some nostalgic fun.

## Install / build

Requires macOS 11+ and the Xcode command-line tools. No other dependencies.

```sh
cd engine
make bundle       # builds "Internet Relay Comic.app" (ad-hoc signed)
open "Internet Relay Comic.app"
```

Other targets: `make run` (run unbundled from the dev tree), `make irctest`
(IRC protocol self-check), `make rendercheck` (renders a scripted
conversation to `strip.png`), `make check` (engine-only CLI self-check).

## Using it

### Connecting

On launch you get a randomly-generated welcome strip and a **Connect…**
button. The connect sheet (also **⌘, Settings…** at any time) asks for:

- **Server / port** — TLS is used on port 6697 (Libera's standard), plain TCP
  otherwise. Defaults to `irc.libera.chat:6697`.
- **Nickname / password** — the password is optional and used for SASL PLAIN
  (identify-before-join, works with +R channels and cloaks). On networks
  without SASL it falls back to `NickServ IDENTIFY` automatically. Stored in
  the macOS Keychain, never in plain text.
- **Channel** — joined after registration. `/join` more channels later.
- **Character** — the avatar grid; this is you. Other users are auto-assigned
  characters by nick hash, like the original did.
- **Autoconnect** — skip the sheet next launch (Settings… still opens it).

Connection handling is modern: keepalive pings, 3-minute dead-connection
detection, and automatic reconnect with backoff (5s-60s) that rejoins all
your channels and keeps their comic history. Nick-in-use gets `_` appended
and retried. IRCv3 caps requested when offered: `sasl`, `echo-message`
(your lines render when the server accepts them), `server-time`,
`multi-prefix`, `away-notify`.

Basically it's a fully modern and every-day-usable IRC client.

### Talking

The bottom bar has a mode picker and the message field:

- **Say** — normal speech balloon (PRIVMSG).
- **Think** — thought bubble with the trailing-circles tail. (Sent as a plain
  PRIVMSG; other clients see normal text.)
- **Whisper** — a real private message to whoever is selected in the member
  list, drawn as the classic dashed whisper balloon.
- **Action** — `/me`-style, rendered as a boxed caption (sent as CTCP ACTION).

The emotion wheel (bottom of the sidebar) overrides pose inference:
click/drag toward an emotion (distance is intensity) and your character
strikes that pose for the *next* message, then inference resumes. Center =
back to automatic.

The **backdrop picker** (next to the mode picker) sets the scene per room;
new panels get it, old panels keep theirs.

### Rooms, members, tabs

Each channel and private conversation is a tab with its own comic strip.
Unread tabs get a dot; ✕ or **⌘W** closes a tab (parting the channel).
The member list tracks joins/parts/quits/nick changes live; join/part
traffic goes to the one-line event strip above the message field instead of
polluting the comic. Double-click a member to open a private tab. Incoming
PMs open tabs automatically; NickServ-style notices go to the event strip.
Mentions of your nick (and PMs) badge the Dock icon and bounce it when the
app is unfocused.

### Links and images

- Any URL in a message renders as a clickable **[www]** in the balloon —
  click to open, hover for the real URL, right-click for Open/Copy Link.
- A message that is exactly one `https` image URL
  (png/jpg/jpeg/gif/webp) becomes an **image bubble**: the picture is
  fetched and cropped to fill the balloon (tail included), click opens the
  original. Caps: 15s timeout, 8 MB.
- `/images off` disables all fetching (fetching reveals your IP to whatever
  host someone posted).

### Slash commands

| Command | Effect |
|---|---|
| `/me action` | emote |
| `/msg nick text` | private message (`/msg NickServ REGISTER\|IDENTIFY …` etc.) |
| `/join #channel` | join a channel in a new tab |
| `/close` | close the current query tab |
| `/ignore [nick]`, `/unignore nick` | mute someone (persisted); bare `/ignore` lists |
| `/images on\|off` | toggle image embedding |
| `/quit [message]` | disconnect |
| `/help` | this list, in-app |

Anything else is passed through raw (`/nick`, `/part`, `/topic`, `/whois`, …).

### Menus, files

- **File ▸ Export Comic… (⌘S)** — save the current room's whole strip; name
  it `.pdf` for vector PDF, anything else is 2× PNG.
- **File ▸ Disconnect (⌘D)**, **File ▸ Close Tab (⌘W)**.
- Plain-text logs of every room: `~/Library/Logs/IRComic/<room>.log`

## License / credits

MIT — see [LICENSE](LICENSE). Engine and art derived from
[microsoft/comic-chat](https://github.com/microsoft/comic-chat) (MIT).
Comic Chat was created at Microsoft Research by David Kurlander's group;
this project is not affiliated with or endorsed by Microsoft. Port and app
by [ObsoleteNerd](https://obsoletenerd.com).
