# Sendspin for Linux — spec

**Status:** draft, 2026-11-24. Tracks [Sendspin/backlog#46](https://github.com/Sendspin/backlog/issues/46),
the Linux child of [#42](https://github.com/Sendspin/backlog/issues/42). Modelled on
[Sendspin for Mac](https://github.com/Sendspin/sendspin-mac): #42's "AVP" (built-in server, cast
to speakers) is now the core of the MVP, and the player role comes on top of what the Mac does.
Sources for every claim are in [research.md](research.md).

Library references are to `main` as read on 2026-11-24, the server's on 2026-11-25:
[sendspin-server-cpp](https://github.com/Sendspin/sendspin-server-cpp) `c33d6e5` (**server**),
[sendspin-cpp](https://github.com/Sendspin/sendspin-cpp) `f49a5bf` (**client**) and
[sendspin-mac](https://github.com/Sendspin/sendspin-mac) `32444d6` (**mac**). A path such as
`server: include/sendspin/server/server.h` is a file in that repository.

## What it is

A background app for Linux desktops. It adds an output device named **Sendspin** to the OS sound
settings and a small picker to choose where that sound goes:

- **Cast** — to the Sendspin speakers the user ticks, with no other server on the network. The
  app is the Sendspin server.
- **Play along** — this PC's own output joins those speakers, in sync.
- **Music Assistant input** — MA uses the PC's sound as an input source and plays it on anything
  it controls.
- **Player** — MA plays to this PC's speakers, with the desktop's media controls.

It installs, autostarts and works with no configuration. Headless machines are not a target; they
use `sendspin-cli` (#46).

## How it fits together

```
apps ─► "Sendspin" output (PipeWire Audio/Sink node, created by the app)
           │ captured in the app, on the graph clock
           ▼
   Sendspin for Linux
     ├─ sendspin-server-cpp ── ws:// ──► Sendspin speakers (the ticked ones)
     │        └─ same audio, same timeline ──► this PC's output (play-along, played by the app)
     └─ sendspin-cpp, one client connection
              ├─ source@v1 ──► Music Assistant (the PC as an input)
              └─ player@v1 ◄── Music Assistant ──► this PC's output, MPRIS
```

| Part | What |
|---|---|
| Sendspin output | A PipeWire `Audio/Sink` node the app owns. What apps play to it is the app's only audio input. |
| Server | sendspin-server-cpp, embedded. Finds, pairs and plays to speakers. Own identity, port 8927. |
| Client | sendspin-cpp, embedded. One connection, to one server at a time (Music Assistant). Own identity, port 8928. |
| Local output | PipeWire playback streams to the hardware output: one for play-along, one for the player role. |
| UI | Qt 6: tray icon (StatusNotifierItem), the picker (QML), one Settings window, MPRIS over QtDBus. |

One process. The server and the client are two Sendspin devices with two key pairs that happen to
share it.

The sink's audio has one destination at a time: the ticked speakers, or Music Assistant. The two
are not in sync with each other (mac: `README.md`, "Already running Music Assistant?"). The
player role is independent of both.

## MVP scope

- The Sendspin output device, always present while the app runs.
- Embedded server: discovery both ways, unpaired playback to speakers the user ticks, pairing by
  token, static code and dynamic code, group volume and mute.
- This PC's output in the group, in sync.
- Client roles `source@v1`, `player@v1`, `controller@v1`, `metadata@v1`, `artwork@v1`, paired by
  dynamic pairing code, plus the Pairing PSK every client must offer.
- Sendspin 1 only: Noise on every connection. Both libraries make it mandatory.
- The picker, the tray icon and menu, one Settings window, MPRIS for what MA plays here.

### Not in the MVP

- The pre-1.0 unencrypted protocol.
- Opus, either way. Off by default in the server (`ServerConfig::enable_opus`) and
  patent-encumbered.
- Choosing sample rate or bit depth. The sink runs at one format; see [Formats](#formats).
- Metadata, artwork, transport commands, colors or visualizer data sent to speakers. The server
  library implements the roles; the app feeds them nothing yet.
- Routing a speaker's own source (line-in) into the group (`SendspinServer::route_source()`).
- A line-in or microphone as the app's input. The Sendspin output is the only input.
- Scanning a speaker's QR code with a camera. Tokens are pasted.
- Showing or controlling what MA does with the PC's input (mac: `TODO.md` item 5).
- More than one server row; see [Open questions](#open-questions).
- One OS output per speaker, and capturing what plays without choosing the Sendspin output.
- A now-playing window. What MA plays here shows in the desktop's own media controls.
- Systems without PipeWire, and a daemon/headless mode.

## UI

Four surfaces, and no others:

1. **The picker** — a small Qt Quick window: the Sendspin row, this PC's output, the speakers,
   the server. See [The picker](#the-picker).
2. **The tray icon and its menu** (StatusNotifierItem). Activating the icon opens the picker. The
   menu holds Open Sendspin, for a tray that shows the menu on a click (GNOME's AppIndicator
   extension), a status line, Settings… and Quit, and while there is a newer release, a line that
   says so and opens Settings. No sliders, no speakers.
3. **One Settings window.**
4. **The desktop's media controls** (MPRIS) — only for what MA plays to this PC.

The picker also opens from the app launcher and on a second launch. On stock GNOME, which has no
tray, that is the only way in; its gear button opens Settings, whose Quit Sendspin is the only
one there.

**Tray icon:** the Sendspin mark with its waves while the PC's sound goes out through Sendspin
(to a connected speaker, or to a server with its stream open, and there was sound in the last
3 s); the mark alone otherwise. Symbolic, in the panel's colour.

**Tray status line:** `Playing on Kitchen and 2 more`, `Sending to Music Assistant`,
`Title — Artist` (MA playing here), or `Not in use`.

**Settings window**, every setting live, no Save button:

- *This PC:* device name (MA's own custom player name still wins in MA); output device (default:
  follow the system default); open at login; check for updates, and under it the newer release
  with Install update, or who installs it instead (see [Updates](#updates)); Quit Sendspin.
- *Speakers:* the paired speakers, each with Forget; the speakers on the network that aren't
  paired, each with Pair…; a field to paste a pairing token.
- *Music Assistant:* which server is connected, or none; the pairing code while pairing, as
  digits (selectable, with a Copy button) or as a QR code, whichever the server asked for; Allow
  pairing, when the library holds
  pairing back; the servers this PC paired with, from the app's own record of `on_paired()`;
  Copy pairing token; allow playback without pairing (on by default), with a line saying that
  while it is on any Sendspin server on the network can play to this PC, and that using it as an
  input always needs pairing; media controls on/off;
  a notification when a track starts playing here (off by default);
  show what plays here in Discord (off by default), with a line saying it shares what you're
  listening to with your Discord friends. See [Discord](#discord).

It is Qt Quick, like the picker: one toolkit for the app's windows, in the desktop's palette
(the Fusion style, unless the desktop brings its own). It opens from the tray menu, the picker's
gear and a click on a pairing notification; a click on a track's notification opens the picker.
The settings are kept in `~/.config/sendspin/sendspin.conf`; open at login is an XDG autostart entry,
`com.sendspin_audio.Sendspin.desktop`: the one a package installs, and the user's own in
`~/.config/autostart/` where theirs differs. Under Flatpak it is the Background portal's.

One instance per user session.

## The picker

Adapted from mac `docs/menu-states.md`. Where that file says "the Mac", read "this PC"; what
differs on Linux is called out. Keep this section in step with the picker.

### Rules

1. **What you chose stays; what you didn't, leaves.** A ticked speaker or a paired server that
   goes away stays in the list as **Unavailable** and comes back by itself. An unticked speaker,
   or a server that was never paired, leaves the list.
2. **One word for gone: Unavailable.** For a speaker and for a server.
3. **Playing shows on the tray icon and the dot, not in the rows.** Rows don't say Playing or
   Idle.
4. **A row only says why it can't play.** A status on the right, or a caption saying what to set
   up. There is no "Ready".
5. **No automatic fallback.** When every ticked speaker is gone, the system output stays on
   Sendspin. The output only changes when the user adds, removes or picks something.
6. **Show only what exists.** A destination appears once it's found or chosen. Until anything is
   found, the picker says what it's looking for.
7. **Choosing is all there is.** No on/off switch: where the PC plays follows from what's ticked.
8. **One indicator per row.** Where an output is groupable, the check on the right is the group.
   Where it isn't, there is no check and the icon is highlighted while it plays.
9. **Every output is groupable or not.** Every Sendspin speaker and this PC's output are
   groupable. A server (Music Assistant) isn't: while it plays, nothing can join it.
10. **Something always plays after a choice.** When nothing left in the group could play, this
    PC's own output takes over.

### Rows

From top to bottom.

| Row | Shown when |
|---|---|
| Sendspin, and the dot | Always. The dot is blue while Sendspin plays (when the tray icon has its waves), grey while the system output is Sendspin but nothing goes out (silence, or every ticked speaker unavailable), an empty ring while the PC plays directly. Tooltip and accessible name say which. With a speaker ticked the row carries the picker's one volume slider, the group's volume; see [Volume](#volume). |
| Notice | PipeWire can't be reached, or mDNS is unavailable (`ErrorKind::DISCOVERY_UNAVAILABLE`: avahi-daemon isn't running). One at a time, in that order. Without PipeWire there are no rows below. |
| This PC's output | Always. First. Named as the desktop names the device. |
| The Sendspin speakers | Each speaker found or ticked. |
| Looking for speakers… | No speaker is found or ticked, and no server is connected or paired. Links to [which speakers work](https://www.sendspin-audio.com/#speakers). |
| Divider, then the server | A server is connected to the client, or paired with it. Named after the server (`SendspinClient::server_information()`). |

Each speaker row: icon, name, then a status if it can't play, then a round check — filled while
it plays, grey while it's ticked but can't play, a spinner while it connects, an empty ring when
it isn't ticked. No row has a slider of its own in v1.

### Sendspin or direct follows what's ticked

| Ticked | System output | Dot | Delay |
|---|---|---|---|
| Only this PC's output | The hardware device | Empty | None |
| Any Sendspin speaker, with or without this PC's output | Sendspin | Blue, or grey while nothing goes out | The speaker buffer; see [Timing](#timing) |
| A server | Sendspin | Blue while its stream is open | Whatever the server adds |

- Ticking the first speaker, or choosing a server, makes Sendspin the system's default output and
  remembers the one it replaced. Going back to this PC's output alone restores it.
- **Linux differs:** an app can be routed to the Sendspin output by hand while the default is
  something else. That audio still goes to whatever is ticked. With only this PC's output ticked
  it is played there directly, without the speaker buffer.
- The app never makes Sendspin the default on its own, and gives the node a low
  `priority.session` so WirePlumber doesn't either.

### A speaker's status

| Shows | Means | From the server library | Until |
|---|---|---|---|
| A filled check, no status | It plays the PC's sound. | Connected, in the cast group, lists `player@v1`. | – |
| Connecting… / spinner | A dial is under way. | `ClientInfo::connected` false after `connect()`, or `reconnecting`. | It's connected. |
| Unavailable | It can't be reached, or it shut down. | `on_client_disconnected()` with `CONNECTION_LOST`, or a goodbye with `SHUTDOWN` or `RESTART`; or no longer in `clients()`. | It's back. A browsed speaker is redialed by the library while it advertises. |
| In use elsewhere | Another server has it. Ticked: it was taken over. Unticked: it refused our idle connection. | A goodbye with `GoodbyeReason::ANOTHER_SERVER`, or `on_error()` with `GOODBYE_BEFORE_ACTIVATION` and `ANOTHER_SERVER` or `CONCURRENT_ATTEMPT`. | The user clicks its name or ticks it: `connect()`, which dials for playback. The library does not take it back by itself. |
| Disconnected | Its user disconnected it from this PC. | A goodbye with `USER_REQUEST`. | The user unticks it and ticks it again. |
| Can't connect | It answers, but the connection fails. | `on_error()` with `DIAL_FAILED` or `HANDSHAKE_FAILED`, `DisconnectReason::CLOSED_BY_SERVER`, or a goodbye with `UNAUTHORIZED`. | It works. The library retries a browsed speaker with backoff. |
| Can't play | It lists no format the server can produce. | `on_error()` with `NO_PLAYABLE_FORMAT`. | – |
| Needs pairing | It only plays for paired servers. | `on_pairing_required()`, or a goodbye with `PAIRING_REQUIRED`. | Ticking it starts pairing. |
| Needs pairing again | It lost its pairing with this PC. | `on_credential_mismatch()`. | It's paired again. |
| Identity changed | A different device presents itself under a ticked speaker's name. | App logic, not the library's: a `client_id` the app hasn't seen, under a ticked speaker's name or URL. It arrives as any new speaker does (`on_approval_needed()` or `on_pairing_required()`). | The user clicks it, accepting the new identity. |
| nothing | Not ticked; also a speaker that connected to this PC and waits. | In the lobby, or held alone (`on_approval_needed()`). | The user ticks it. |

The events are in `server: include/sendspin/server/server.h` (`ServerListener`) and `types.h`
(`ClientInfo`, `DisconnectReason`, `GoodbyeReason`, `ErrorKind`).

- A goodbye with `UNPAIRED` is the answer to our own Forget, not a status: the speaker is a new
  speaker again.
- `connect()` only reaches a speaker the server can dial. One that connected to us and left is
  gone from `clients()`; it shows again when it connects again.

A speaker keeps the name from its hello while it's away; mDNS often has only an ID.

### What ticking does

The server library has one group that every client that may play (paired or approved) joins by
itself (`SendspinServer::default_group()`). A client that may not play is held alone, with no
roles. The app uses the default group as a **lobby** that never gets an input, and casts into a
group of its own, so the app never plays on a speaker the user didn't tick.

| Action | App does |
|---|---|
| Tick a speaker with unpaired access | `approve(client_id, ApprovalScope::PLAYBACK)`, then move it into the cast group (`create_group()` for the first, `move_client()` after). Never `PLAYBACK_AND_SOURCE`. |
| Tick a paired speaker | Move it into the cast group. |
| Tick a speaker that needs pairing | Pair it (below); on `PairingResult::PAIRED`, move it in. |
| Tick a speaker that isn't connected | `connect()`; move it in on `on_client_connected()`. |
| Untick a paired speaker | Move it to the lobby. |
| Untick a speaker that was only approved | `revoke_approval()`: its stream ends and it is held alone again. |
| Tick this PC's output | Start play-along. Alone, switch the system output back to the hardware device. |
| Untick the last thing that could play | This PC's output is ticked instead (rule 10). |
| Choose the server | Untick the speakers, release the cast input, feed the source role. |
| Tick a speaker while the server is chosen | The server is no longer chosen; the source gets silence. |

- The ticked set is the app's own setting, kept by `client_id`. The library's approval and
  pairing records say who *may* play, not who is ticked.
- The library keeps a speaker's place in the cast group only after a drop or a `restart`
  goodbye, and only for `ServerTiming::group_rejoin_grace_us` (180 s). Back within that, a
  speaker is reported in the group before `on_client_connected()`: the library's doing, which
  ticks nothing. In every other case a ticked speaker comes back into the lobby, so the app
  moves each ticked speaker into the cast group on every `on_client_connected()`. The same at
  startup, for the stored set.
- `create_group()` and `move_client()` do nothing for a speaker that isn't connected and holds
  no place, which is why a tick may have to wait for the connection.
- **A speaker can move itself.** The server always offers a controller the `switch` command and
  carries it out (`types.h`, `TransportCommand`; `server: src/server_core.cpp`,
  `switch_group()`). A speaker whose own button switches it into or out of the cast group is
  ticked or unticked to match (`on_group_changed()`): the person at the speaker chose.
- `ServerConfig::approve_all_clients` stays off.

### This PC's output

The output the system uses, or used last before Sendspin; when that's gone, the next hardware
sink. Named and drawn as the desktop does.

- With a speaker ticked it plays along in sync: the app plays the group's audio on it itself, on
  the server's timeline. It is not a Sendspin player and makes no connection.
- Alone, the system plays on it directly.
- Playing along, it follows the group's volume and mute like the speakers. Alone, the desktop's
  own volume control is all there is.
- Our own Sendspin output and the monitor of any sink are never offered here.
- Its row says "Unavailable" while there is no such output, and "Can't play" while its delay is
  longer than the speaker buffer; see [Playing along on this PC](#playing-along-on-this-pc).

### The server row

The client is a source and a player for one server at a time, usually Music Assistant. The row is
the same for any server. It is Music Assistant when a `_mass._tcp` record on the network carries
the server's name; then it gets MA's logo and links into MA's pages. Not groupable: no check, the
icon is highlighted while its stream is open.

| When | Caption |
|---|---|
| Not paired yet | Pair this PC in **[server]**, then enter the code that appears here. Clicking the row opens the same page, for MA. |
| A code is showing | Enter 123-456 in **[server]**. |
| Chosen, not the input yet | Select [PC name] as an input source in **[server]** to start playing. |
| Chosen, the PC is its input | Choose speakers, groups and volume in [server]. |
| Paired, not connected | Unavailable. It reconnects by itself when it's back on the network. |

The row says nothing about MA playing *to* this PC. That needs no choice here and shows in MPRIS
and the tray status.

### When something goes away, and comes back

| What happens | The picker shows | When it's back |
|---|---|---|
| A ticked speaker loses power or the network | Unavailable. | It reconnects and plays by itself. |
| A ticked speaker shuts down properly | Unavailable while it's gone. | It reconnects once it announces itself again, and the app moves it back into the group. |
| An unticked speaker loses power or the network | It leaves the list once mDNS drops it. | It appears when it announces itself. |
| An unticked speaker shuts down properly | It leaves the list at once. | It appears when it announces itself. |
| A paired server goes offline | Unavailable, chosen or not. | The server connects again by itself. |
| A server that was never paired goes away | Its row leaves. | It appears again, ready to pair. |
| The server unpairs this PC | Unavailable. The client library drops its record and closes the connection without telling the app; see [Depends on](#depends-on). | The server pairs again, with the code. |

How fast each of these shows is the libraries' doing, not the app's, and the Mac's figures don't
carry over. The server library has a write-stall limit (15 s) and a dial backoff (1–60 s)
(`server: include/sendspin/server/config.h`); its public headers name no ping. The client drops
a silent connection after 30 s (`SendspinClientConfig::liveness_timeout_ms`). Whether a speaker
that loses power shows Unavailable fast enough is open question 6.

### Where this differs from the Mac's menu

Beyond the rows above (no driver or Local Network notice, no AirPlay, no QR scanning):

- **Needs pairing.** `menu-states.md` still says the app can't pair speakers; the Mac's README
  and this app pair on tick.
- **One volume slider, the group's.** The Mac has one per speaker. See [Volume](#volume).
- **The Sendspin output's own volume scales the audio**, like any output's. On the Mac it drives
  the speakers instead.
- **The speaker buffer doesn't grow for this PC's output.** One that needs more says "Can't
  play" — open question 2.
- **The pairing token** is offered in Settings (Copy pairing token). The Mac shows it nowhere.
- **A speaker can tick itself** with its `switch` button; see above.
- **No format on hover.** The library doesn't report it yet.
- Switching between Sendspin and direct costs a moment of silence here too.

## Connection

### As a server, to speakers

`server: include/sendspin/server/config.h`, `server.h`.

- Both directions (`ServerConfig::browse`, `advertise`): the library browses `_sendspin._tcp` and
  dials what it finds, and advertises `_sendspin-server._tcp` on port 8927 (`listen_port`) with
  path `/sendspin` for speakers that look for a server. If the port is taken
  (`StartResult::BIND_FAILED`), the app starts again with port 0, which lets the system pick.
- A browsed speaker is dialed idle: it is held without taking it from another server
  (`server: src/discovery_policy.h`, `DialIntent::IDLE`). It only declares playback once its
  group plays, so an unticked speaker is never disturbed.
- A speaker that connects to us waits, unticked, until the user ticks it.
- mDNS is avahi-client, built into the library (`platform_discovery()`), and needs avahi-daemon
  at run time. Without it the server still runs; the picker shows the notice.
- Speakers mDNS can't find: a hidden setting with a list of `ws://host:port/path` URLs, dialed
  with `connect_url()` and `ConnectOptions::retry_until_connected`. Without it a failed dial is
  not retried. Such a speaker can't announce that it's back, and the library stops dialing one
  that said goodbye, so the app dials it again after it went away (lost, `shutdown`, `restart`),
  and not after any other goodbye. The list is `speaker_urls` in `cast.ini`.
- Identity: the library creates the server key on first start and stores it through the app's
  `PersistenceProvider`, with the client records (approvals, long-term PSKs).

### As a client, to Music Assistant

`client: include/sendspin/config.h`, `client.h`.

- The library listens on port 8928 (`SendspinClientConfig::server_port`) and servers connect in.
  The app never calls `connect_to()`.
- **The client library has no mDNS.** The app advertises `_sendspin._tcp.local.` itself through
  Avahi: the port, TXT `path=/sendspin`, `name=<device name>`. It skips docker, VM and VPN
  interfaces, and announces IPv4 addresses only: the library's listener is IPv4-only
  (https://github.com/Sendspin/sendspin-cpp/issues/285).
- Identity: a Curve25519 key pair the library generates on first start; `client_id` is its
  public key. Losing it makes the PC a new device to every server.
- Unpaired access: the app stores the setting (`client/unpaired_access`, on unless set false) and
  calls `set_unpaired_access_enabled()` before `start()`; the library never persists it.

### One client connection, two roles

The client library admits one connection at a time (`client: docs/internals.md`, "Slots":
`MAX_ADMITTED` is one today), and that connection owns every role. So:

- Source and player always belong to the same server. The server that plays to this PC is the
  one that may use it as an input.
- A second server displaces the first by the spec's order, `playback` over `pairing` over idle
  (`client: src/admission.h`). The displaced one gets a goodbye.
- Both streams need the server to declare `playback`; without it the player discards audio and
  the source ignores a start (`client: docs/integration-guide.md`).
- `set_available()` and `leave()` act on the whole client, both roles. The app uses neither in
  the MVP.
- A device that is a player and a source plays only what its group streams it, its own input
  included (`server: server.h`, `route_source()`). When MA plays the PC's input on a group the PC
  is in, the PC hears it through MA, delayed like every other member.

Our own server must never be the one that connects: see [Loop guards](#loop-guards).

### Storage

Two persistence providers, one per library, each a directory of blobs with mode 0600 under
`$XDG_DATA_HOME/<app-id>/`: `server/` and `client/`. No Secret Service: it isn't there on every
desktop, and both libraries' examples use files. Never log keys, PSKs or tokens.

Beside them, also 0600: `paired_servers.ini`, the app's own record of the servers that paired
with this PC (id, name, date; no key material), the newest 16.

## Pairing

### Speakers (we are the server)

`SendspinServer::begin_pairing()`, `submit_pairing_token()`, `submit_pairing_code()`.

- All three methods, whichever the speaker offers (`ClientInfo::pairing_offers`), preferring the
  dynamic code, then the static code, then the token.
- Dynamic code: the speaker shows or speaks six digits; the user types them. Asked again after a
  wrong one (`on_pairing_code_needed()`).
- Static code: eight digits from the device or its leaflet.
- Token: `SP:0…`, pasted in Settings or in the pairing dialog.
- `on_pairing_pending()`: the speaker waits for its own button; show its message as plain text.
- `ServerConfig::operator_can_scan_qr` stays off, so speakers are asked for digits.
- Ticking a speaker that needs pairing pairs it. Pair… in Settings pairs without ticking.
- Forget in Settings: `unpair()`, and untick. It's a new speaker again.

### Music Assistant (we are the client)

- Offer `dynamic_pairing_code` on `DISPLAY` as `DIGITS` then `QR_CODE`, and `pairing_psk`
  (`SendspinClientConfig::pairing_code_out_channels`, `pairing_code_formats`). Never a static
  code: a client offers one code method.
- The server picks the format. Digits are for the person who sits at this PC typing into MA's
  page; a server whose operator can scan (a phone app) may ask for the QR code instead.
- When a server starts pairing, `on_pairing_code()` delivers the code. Digits: show them as
  `123-456` in the server row's caption, in Settings, and in a notification. A QR code: draw it
  in Settings, open Settings, and say so in the notification; its token is never shown as text.
  Take either down on `on_clear_pairing_code()`.
- The digits also go to the clipboard, as the six alone: MA's field takes them pasted, with or
  without the hyphen. The app has no window with the focus then, and what the session makes of
  such a copy differs, so the notification says what happened: the app asks, and a moment later
  reads the clipboard back.
  - X11, and Wayland on Plasma (KWin 6.3 and 6.8): the copy is taken. "It is on the clipboard:
    paste it in [server]".
  - Wayland on GNOME (Mutter 48 and 50): refused, as for any client without the keyboard focus.
    "Enter it in [server]. Click to copy it from Settings": the click opens Settings on Music
    Assistant with the keyboard on Copy, and Space or a click copies. Not copied by the
    notification's click itself: Qt sends a copy with the serial of the app's last input, not
    of the focus it was just given, and Mutter silently drops one older than the clipboard's
    own, so only a copy that follows input in the app's window is sure to take. For the same
    reason a copy made while one of the app's windows has the focus can be dropped and still
    read back as taken.
  - When the code goes, it is taken off the clipboard, unless something else was copied since.
    On GNOME that needs the focus too: without it the app can neither read nor clear the
    clipboard, and the code stays. The copy is marked a secret (`x-kde-passwordManagerHint`),
    as the pairing token's from Settings is; a clipboard manager that does not know the mark
    may keep it in its history, where the code is no use once pairing ended.
  - Never the pairing token, and never a QR code's.
- Result: "Paired with [server]" on `on_paired()`, "Pairing ended" on `on_pairing_aborted()`.
- The pairing token (`client_pairing_token()`) is only behind Copy pairing token in Settings.
- The source role needs pairing: MA only accepts paired sources. Unpaired access covers the
  player role alone.
- The library keeps up to 12 pairing records (`DEFAULT_MAX_PAIRING_RECORDS`; the spec floor is 5)
  and evicts the least recently used.

## The Sendspin output

- A PipeWire node with `media.class=Audio/Sink`, created at startup, gone when the app exits or
  crashes.
- Without PipeWire at startup, or after PipeWire restarts, the app tries every 2 s until the
  node is back.
- `node.description=Sendspin`, `node.network=true`, `node.virtual` unset — Plasma's applet hides
  virtual sinks by default.
- Low `priority.session`.
- Its volume and mute work like any output's: PipeWire scales what the app captures. They do not
  drive the speakers; that is the picker's slider. See [Volume](#volume).
- It reports the speaker buffer as its latency; see [Timing](#timing).

## Casting to speakers

- One live input into the cast group: `open_input()` with `InputKind::LIVE` in the sink's format
  (`server: include/sendspin/server/types.h`). `GroupInput::write()` is real-time safe and is
  called from the PipeWire process callback. What it refuses is dropped, never resent.
- **Idle:** after 3 s of digital silence, `GroupInput::stop()`; the speakers' streams end. The
  next sound starts a new run. The library asks for this of a live source that can go quiet.
- The input is held only while a speaker is ticked. The cast group goes away with its last member
  and its input, and is created again with the next tick.
- No transport commands are offered to speakers with a controller (`set_controller_caps()` is
  never called).

### Volume

Two controls, independent of each other:

| Control | Sets | Where |
|---|---|---|
| The picker's slider and mute | The volume of the group being played to | The speakers, each on its own hardware |
| The Sendspin output's volume and mute (OS mixer, volume keys) | The level of the audio the app captures | PipeWire, before the app sees it |

**The group's volume**

- `set_group_volume()` and `set_group_mute()` on the cast group
  (`server: include/sendspin/server/server.h`).
- The library implements the spec's group-volume algorithm
  ([spec `README.md`, "Setting group volume"](https://github.com/Sendspin/spec/blob/main/README.md),
  line 1674 at `2cfe197`; `server: src/controller.h`): the group's volume is the average of its
  players'; a change shifts every player by the same amount, clamps at 0 and 100 and hands what
  was clamped to the others; each player gets one command. Players without volume support are
  left out. Relative levels are kept.
- Mute goes to each player that supports it. A volume change never clears a mute.
- Both reach only the players active in the group at that moment, and the library does not say
  when a speaker that joins has become one: the app sends the kept volume and mute again for
  2 s after a join.
- One slider and one mute, on the picker's Sendspin row, shown while a speaker is ticked.
- No per-speaker sliders. A speaker's level relative to the others is set on the speaker.
- **Volume is perceived loudness, 0–100, not amplitude** (spec `README.md`, "Player messages",
  line 1333): 50 should sound half as loud as 100. Wherever the app turns a Sendspin volume into
  a gain itself, it uses `amplitude = (volume / 100)^1.5`:
  - this PC's output playing along, which takes the group's volume and mute, and ramps the
    change;
  - the player role's stream, below. Its gain is PipeWire's own stream volume, so that the OS
    mixer shows and moves it, and PipeWire steps a change there. Its converter can only ramp the
    master volume, not the per-channel one mixers drive, and that ramp can hang or stop short
    of its target in PipeWire 1.4.2 (`audioconvert.c`, `generate_ramp_up_seq()`).

**The Sendspin output's volume**

- PipeWire applies it to the captured audio, so it reaches everything downstream alike: the
  speakers, this PC's output playing along, and Music Assistant.
- Muting it sends silence. After 3 s that is idle, as any silence is.
- Below 100% the audio is no longer the app's samples. For lossless playback leave it at 100%
  and use the picker's slider.
- With a server chosen it is the only volume the app has; the server sets its speakers' own.
- A speaker with a controller can change the group's volume and mute too; the server carries
  that out itself (`types.h`, `TransportCommand`). The library reports no group volume back to
  the host, so the slider shows the last value set from this PC.
- The value is kept across restarts and applied when the cast group is created. Until a volume
  has been set from this PC there is none to apply, and adding a speaker leaves its volume
  alone; mute is applied only when it is on.

## Playing along on this PC

- A PipeWire playback stream to the hardware output, fed the same captured audio
  (`src/audio/play_along.*`). It has an explicit target and may not be moved, like the player's
  stream; see [Loop guards](#loop-guards).
- Each frame is scheduled for when the group plays it, minus the delay PipeWire reports for the
  stream. There is no clock to sync: the server's clock is this machine's.
- Each captured block is stamped as it is written to the group: the play time of the input's
  head (`GroupInput::latency_us()` and the time now, which is `time_of()` the next position)
  less what the write staged. So the app counts no positions of its own, and a block the input
  refuses is not played here either. A timeline that moves under audio already stamped (a joiner
  raising the buffer) is followed from the next block on.
- The device's clock drifts from that timeline. Single frames are dropped or repeated while the
  error, smoothed over about 200 ms, is outside a 100 µs dead band, at most one frame in 200;
  one shot puts it right at the start, after an underrun, at a jump in the timeline and past
  1 ms (`src/audio/drift_corrector.*`; mac: `README.md`, "The Mac's own output").
- It takes the group's volume and mute as a gain on its samples, ramped over 10 ms.
- The stream is open while there is sound and for 3 s after, like the speakers' streams, so the
  device can idle. It opens within a quarter of a second of the first sound; what was due before
  that is not played here.
- **With no group to keep time with it plays directly**: alone, and while every added speaker is
  away (rule 10; [Loop guards](#loop-guards), 4). Each block is due at its capture time plus the output's delay and one block. Never
  beside a group that plays, which would be an echo.
- **When its delay is longer than the speaker buffer it cannot be on time**, and plays nothing
  rather than late: its row says "Can't play" until the buffer has 20 ms to spare. Its stream
  stays open and silent meanwhile, which keeps its delay measured. The buffer is the library's
  and the app cannot raise it. See [Open questions](#open-questions).
- The headless mode leaves it out of the group unless given `--play-along`. The app logs its
  timing every 5 s under `sendspin.cast`: how far off the timeline it plays, the output's delay,
  the buffer, and the frames dropped and repeated.

## Sending to Music Assistant

- `add_source()` with FLAC, 48 kHz, 16-bit stereo, 20 ms chunks, `line_sense` on
  (`client: include/sendspin/config.h`, `SourceRoleConfig`). The server library accepts PCM and
  FLAC from a source (`server: src/server.cpp`); FLAC is lossless and smaller, and what the Mac
  sends.
- Stream only between `on_streaming_started()` and `on_streaming_stopped()`: the server decides
  when (`client: include/sendspin/source_role.h`).
- `write_audio()` from the capture thread, each write stamped with the capture time of its first
  sample on the client's clock. The library maps it into server time and drops a backlog rather
  than bursting it.
- `set_signal()`: present while there was sound in the last 3 s, absent otherwise, so MA can
  start the input by itself.
- With speakers ticked instead, the source gets silence and reports no signal. The stream stays
  open, like a quiet line-in, and resumes when the server is chosen again.
- Expect a noticeable delay. Fine for music; video will not be in sync.

## Playing on this PC

- `add_player()`, `add_controller()`, `add_metadata()`, `add_artwork()`.
- `on_audio_output()` writes to a PipeWire playback stream named "Sendspin" (`media.role=Music`)
  that follows the default output, or the device chosen in Settings (`player/output`, a node
  name). `notify_audio_played()` reports each buffer with the time it finishes playing
  (`client: include/sendspin/player_role.h`).
- The stream names its output itself (`target.object`) and reopens on the new one when the
  default changes. Left to the session manager it would be moved into the Sendspin output the
  moment that became the default; see [Loop guards](#loop-guards). `node.dont-move` keeps a
  mixer's "move this stream" from doing the same, so the output is chosen in Settings only.
- Advertise only formats that play without a resampler: the sink's `EnumFormat` intersected with
  the daemon's `clock.allowed-rates`, as FLAC and PCM, stereo, 24-bit ahead of 16-bit where the
  sink carries it, the graph's own rate first.
- The formats are read once, at startup, for the output in use then: a role's formats cannot
  change while the client runs. After a switch to an output with other rates PipeWire resamples.
- The player's volume and mute are that stream's volume in the OS mixer, both ways
  (`on_volume_changed()`, `update_volume()`), converted with the spec's curve; see
  [Volume](#volume). The stream takes no saved volume from the session manager
  (`state.restore-props=false`): the player's is the one that holds. A new stream is silent until
  it has its volume, as PipeWire creates it at full volume; one that never takes it stays silent
  unless full volume is what was asked.
- The app keeps the player's volume and mute (`player/volume`, `player/muted`) and starts the
  player with them, at 100 and unmuted the first time. The library starts at 0 and keeps
  neither, and a server shows what the player reports instead of setting its own.
- Transport commands go through the controller role and act on the group. Offer only what
  `supported_commands` lists.

### MPRIS

- Bus name `org.mpris.MediaPlayer2.<app-id>`, owned by this process (WirePlumber pairs MPRIS
  players with streams by process).
- Registered while a server is connected; `CanPlay=false` while the group is idle, so GNOME hides
  the card; unregistered on disconnect.
- Idle is stopped with no track. The protocol has no paused state: stopped on a track is
  `Paused`, with `CanPlay` when the server lists `play`, so a media key can resume it.
- Metadata from `on_track_metadata()`. Artwork written as a `file://` path named by a hash of the
  image bytes, under `$XDG_RUNTIME_DIR/app/<app-id>/`.
- `Volume` is the group volume from the controller state.
- `Seek` and `SetPosition` both go out as the controller's absolute `seek`. No `LoopStatus` or
  `Shuffle`.
- Can be switched off in Settings (`mpris/enabled`).
- MPRIS never describes what the PC casts: the app playing into the Sendspin output keeps its own
  card and controls.

### A notification for the track

- Off unless switched on in Settings (`notifications/now_playing`). Only for what a server plays
  to this PC: what the PC casts has no track to name.
- Shown when playing starts, and when the track changes while it plays: another title, artist or
  album. A pause, a resume, a seek, the position moving on and the same metadata again show
  nothing. A track that changed while paused shows when it plays. Idle, stopped with no track,
  forgets the last one, so the same track after it is a start.
- A track is due a second after it arrived, so skipping through an album shows the one it stops
  on. The second also lets the cover follow its track.
- The title is the summary, `Artist — Album` the body, the cover the picture: scaled to 256
  pixels and sent as the `image-data` hint, so it needs neither MPRIS switched on nor a file
  that outlives the track. A track with no title shows nothing.
- The cover is only ever the track's own. A server sends a track before its cover, so the one
  at hand when a track is due may be the last track's: it is shown only if it arrived with the
  track or after it, or the track is of the same album as the one before. Otherwise the
  notification has no picture, and if the cover arrives within five seconds, while that track is
  still the latest, the notification is replaced once with the cover added. Later than that the
  notification has gone, and is not brought back.
- One notification, which the next track replaces, apart from the pairing notification and its
  id. `transient`, so it does not pile up in the desktop's list, and gone at the desktop's own
  timeout. Normal urgency, not low: GNOME shows no banner for low urgency, only a line in its
  list, and a transient one would then never leave it. No sound hint. A click opens the picker.
- Through the portal, under Flatpak: the cover is the `icon`, as PNG bytes and cropped square;
  priority `normal`, for the same reason; only keys version 1 of the portal knows, as that
  version turns down a notification with any other. The portal has no timeout: the app removes
  the notification after ten seconds, which is also what keeps it out of the list.
- A body is a server's text, here and in the pairing notification: it is sent escaped to a
  desktop that lists the `body-markup` capability, and until the desktop has answered. The
  portal's body is plain text.

### Discord

Optional, and off until switched on in Settings (`discord/rich_presence`): what a server plays
to this PC as a "Listening to" Rich Presence. Like MPRIS it never describes what the PC casts,
which has no track.

- **What it shares.** The track's title, artist and album, where in the track it is, and the
  cover's URL when the rule below lets it through, go to the Discord client running here, which
  shows them to whoever may see the user's activity. Nothing else leaves the app for it: no
  account, no token, no cover image, no lookup of a cover anywhere.
- **Transport.** Discord's local IPC: the first of `discord-ipc-0`…`9` that answers in
  `$XDG_RUNTIME_DIR`, then in `$XDG_RUNTIME_DIR/app/com.discordapp.Discord/` (Flatpak Discord),
  in `…/app/com.discordapp.DiscordCanary/` and in `$XDG_RUNTIME_DIR/snap.discord/`; with no
  runtime directory, nowhere. A frame is a little-endian opcode and length, then
  JSON: HANDSHAKE `{v: 1, client_id}`, answered with READY, then `SET_ACTIVITY` frames, each
  with a nonce. Written here on `QLocalSocket`; no Discord library.
- **Application.** Discord shows an activity under a registered application: "Sendspin",
  ID `1575190211321790514`, with the logo uploaded as its art asset `sendspin`. The ID is public
  and the socket takes no secret. It is the default of the CMake option
  `SENDSPIN_DISCORD_CLIENT_ID`; a build with it empty has no switch and never connects.
- **Activity.** `type` 2 (Listening), `details` the title, `state` the artist, `large_text` the
  album, and `timestamps` `start` and `end` from the track's position and length, which draw
  the bar; a track of no known length has only `start`. Discord takes texts of 2 to 128
  characters: longer ones are cut, never through a character, and a one-character one gets a
  space. An activity Discord answers with an error is logged as a warning, once a track, and
  not sent again as it is.
- **Artwork.** `large_image` is the metadata's `artwork_url`, with the `sendspin` logo as
  `small_image`, only when Discord's servers, which fetch it, can, and when it gives nothing
  away to the friends who can read it back out of Discord's own URL for the picture:
  - `https`, at most 256 characters, no user or password;
  - no query string and no fragment, which is where a token goes, and no `imageproxy` in the
    path: Music Assistant's own image proxy, which behind Nabu Casa or a reverse proxy has a
    public name, and that name is where the user's home answers;
  - a host with a public name: not an IP address, a name without a dot, `home.arpa`, or a name
    under `.local`, `.lan`, `.localhost`, `.localdomain`, `.internal`, `.home`, `.corp`,
    `.home.arpa`, `.nip.io` or `.sslip.io`.

  Anything else is the `sendspin` logo as `large_image`. So Music Assistant's covers show only
  where a provider gives it a plain public URL.
- **When.** Set when the group plays a track with a title, and again on a new track, a new
  cover URL or a seek. Cleared when it pauses or stops and when the server disconnects. Switching
  the setting off, or quitting, closes the connection, and Discord drops the activity with it.
  At most one update every 4 s, the latest winning: Discord takes five in twenty seconds.
  After a minute with nothing playing the connection is closed too.
- **No Discord is normal.** The app looks for the socket only while the setting is on and
  something plays; without one it looks again after 15 s, then twice as long each time up to
  5 min, and says nothing. A Discord that restarts is found the same way, and a socket that
  takes the handshake and does not answer within 15 s is given up on. All of it is
  asynchronous on the main loop.

## Timing

- **The speaker buffer is the library's.** The server computes the group's lead from what each
  member reports (`min_buffer_ms`, `output_delay_ms`), its pipeline and the input's write jitter
  (`server: src/sched/leads.h`). The app does not compute it; it reads
  `GroupInput::latency_us()`.
- It rises as soon as a joiner needs more. It comes back down by itself, inaudibly: the library
  plays 300 ppm fast until the excess is gone (`types.h`, `InputKind::LIVE`).
- **Sink latency.** The Sendspin output reports `latency_us()` as the node's latency, and updates
  it when it changes, so players that honour output latency keep lip sync. It adds no capture
  delay of its own: a frame's capture time is the start of the graph cycle that delivered it.
- **Write jitter.** Declare what the PipeWire quantum needs (`InputOptions::write_jitter_us`,
  default 20 ms). A write later than that is heard as a gap.
- **Clocks.** Both libraries count `CLOCK_MONOTONIC_RAW` on Linux (`server: src/clock.h`,
  `client: src/platform/time.h`). PipeWire stamps in `CLOCK_MONOTONIC`. Convert every PipeWire
  time before handing it to `write_audio()` or comparing it with `time_of()`; the two clocks
  differ in rate as well as offset.
- **Source.** The capture time is the graph time of the buffer's first sample, from
  `pw_stream_get_time_n()`, converted as above.
- **Player.** The library aligns decoded audio to server time; the app's part is an honest
  `notify_audio_played()` timestamp, which includes the delay PipeWire reports.

## Formats

- The Sendspin output is 32-bit float stereo at 48 kHz. PipeWire converts what apps play.
- To speakers: the input is `SampleFormat::F32`. The library gives each speaker PCM or FLAC in a
  format it lists, resampled and channel-mixed per speaker: the speaker's preferred format when
  the server can produce it, else its first producible one at the input's rate
  (`server: src/playback_policy.h`). A speaker isn't held back by another in the group.
- To Music Assistant: FLAC 48 kHz 16-bit, converted from the float capture with TPDF dither.
- From Music Assistant: whatever the output plays natively, as above.
- Other rates, and following what the playing app outputs, come later.

## Loop guards

1. **The player stream never plays into our own Sendspin output.** If Sendspin is the system
   default, the player stream and the play-along stream both target the remembered hardware
   output: the last default that was another output, else the best of the others, and with no
   other output they do not play. Otherwise MA's audio would come back in as the PC's input.
2. **Never capture our own output.** The only capture is the Sendspin sink's own input. No
   monitor of the default sink, no monitor of the hardware output.
3. **Our server never connects to our client.** The server browses `_sendspin._tcp` and would
   find the client's own advertisement. The app wraps the discovery provider
   (`ServerConfig::discovery`) and drops its own instance, and never approves, pairs or lists
   its own `client_id`. Our server taking the one client connection would also take it from MA.
4. **Captured audio is never played directly beside a speaker that plays it, or while a server
   is chosen.** This PC hears it only as a group member: through play-along, or through MA. The
   one exception is rule 10's: while no ticked speaker is there to play, this PC's ticked output
   plays directly, and goes back to the group's time when one is.
5. **Speakers never get source approval.** `ApprovalScope::PLAYBACK` only.
6. MA's auto-play default can still send a desktop's audio back to itself, delayed — open
   question 1.

## Platform

- **C++20**, on sendspin-server-cpp and sendspin-cpp, both linked statically.
- **Qt 6** (floor 6.8): Qt Quick for the picker, QtDBus for the tray and MPRIS.
- **PipeWire required** (floor 1.4.2). No PulseAudio or ALSA fallback:
  - Every supported release uses PipeWire by default.
  - The Sendspin output depends on it: a node that disappears with the app, can be marked as a
    network device, and stamps each buffer from the graph clock.
  - A PulseAudio version would leak its sink on a crash, need a second timing path, and rely on
    module loading, which is unsafe from a Flatpak.
- **Avahi** for mDNS, both for the server library and the client's advertisement.
- **App ID** `com.sendspin_audio.Sendspin`: the reverse of sendspin-audio.com, with the hyphen as
  an underscore, as D-Bus names and Flatpak IDs require. The Mac's bundle ID is
  `com.sendspin-audio.mac`.

### Logging

Through Qt's logging categories, all under `sendspin.`, to standard error or the journal as Qt
decides.

- **Info** is what a bug report needs and no more: the start, with the version; what plays where;
  a server or a pairing coming and going; a speaker joining or leaving the group; an update.
  Nothing that repeats on a timer or with each dial.
- **Debug** is the rest, and off by default. `--verbose` turns it on for every category,
  `QT_LOGGING_RULES` for any, and overrides both. `set_log_rules()` is the one place the
  default is set.
- **The libraries' info is the app's debug.** sendspin-server-cpp logs each dial and connection
  at info: `sendspin.server.lib` takes its lines, and asks it for them only when its debug is
  on. sendspin-cpp has no log callback and writes to standard error itself: `sendspin.client.lib`
  only sets its level. Their warnings and errors always show.
- No key, PSK or pairing code at any level.

### Install methods

Listed in this order in the README and on the website:

1. **Distro packages** — `.deb` for Debian and Ubuntu, `.rpm` for Fedora, `.pkg.tar.zst` for
   Arch, attached to each GitHub release. The `.deb` and `.rpm` are also served from apt and dnf
   repositories on GitHub Pages. Arch through the AUR too, from `arch/PKGBUILD`. Same problem as
   [backlog#52](https://github.com/Sendspin/backlog/issues/52) for `sendspin-cli`; solve it once.
   - The repositories hold every published release, rebuilt from the releases each time one is
     published. One apt suite per release (`debian13`, `ubuntu26.04`) and one dnf repository
     per Fedora release (`fedora44`, `fedora45`), since the packages are built against each
     release's own libraries.
   - Signed with one key, whose signing subkey is in an environment's secrets: apt's
     `InRelease`, and for dnf both the index and the packages. The public key is published
     beside them, and a machine keeps its own copy: neither apt nor dnf takes a key from the
     site again.
   - Only packages that match their release's `SHA256SUMS` and carry the Release workflow's
     build attestation are signed.
   - Built against the distro's Qt 6, libpipewire, avahi-client and OpenSSL 3. Everything else
     comes from the source tree; see [Building offline](#building-offline).
   - Installs an XDG autostart entry for every user, which starts the app with `--background`:
     the tray alone. Open at login in Settings switches it off with an entry of the user's own.
     The entry is a configuration file, so an upgrade keeps an admin's change to it.
   - Carries the licenses of everything linked into the binary, in `/usr/share/doc`, or
     `/usr/share/licenses` on Arch.
2. **Flatpak** (Flathub), on the KDE runtime.
   - `--socket=wayland`, `--socket=fallback-x11`, `--share=ipc`, `--device=dri`: its windows
   - `--share=network`
   - `--filesystem=xdg-run/pipewire-0` (not `--socket=pulseaudio`)
   - The PipeWire connection that sets the default output has `media.category = Manager`:
     WirePlumber refuses a sandboxed client's metadata writes without it.
   - `--talk-name=org.kde.StatusNotifierWatcher`
   - `--system-talk-name=org.freedesktop.Avahi`
   - MPRIS name is auto-granted — do not declare it
   - `--filesystem=xdg-run/discord-ipc-0` and
     `--filesystem=xdg-run/app/com.discordapp.Discord:create`: Discord's socket, a native
     Discord's and Flatpak Discord's, for the Rich Presence. `:create` so the directory is
     there for a Discord started after the app. Only reached with the setting on. A native
     Discord's socket is in the sandbox only if it was there when the app started: one started
     later is found the next time the app starts. Flatpak Discord Canary's directory is not
     granted: the Flatpak build reaches the stable Discord only.
   - Notification portal for the pairing notification and the track's, which needs no
     permission. The other builds talk to `org.freedesktop.Notifications` themselves.
   - Background portal for autostart. Only this build gets GNOME's Background Apps entry. The
     app asks again at each start, which is how it learns that the desktop's settings took the
     permission back. The portal's entry has the name of a package's own: with both installed,
     the package's build leaves it alone until its own switch is turned on.

### Building offline

Distro and Flathub builds have no network, and both libraries fetch their dependencies with
CMake FetchContent. So the release source tree carries them:

- sendspin-server-cpp and sendspin-cpp at their pinned commits.
- What they fetch: noise-c, ArduinoJson, micro-flac, micro-opus, pffft, IXWebSocket, and
  Boost.Beast and Boost.Asio (`server: cmake/dependencies.cmake`, `cmake/noise_c.cmake`;
  `client: cmake/host.cmake`).
  The server uses a system Boost 1.90 or later when there is one.
- The build runs with FetchContent disconnected and pointed at the vendored copies. A build that
  reaches for the network is a bug.
- Each release lists the vendored sources, their versions and licenses, as the server's
  `NOTICES.md` does. What is in the tree already is listed in `third_party/README.md`: the QR
  code encoder.
- Qt, PipeWire, Avahi and OpenSSL always come from the distro or the Flatpak runtime.

### Supported releases

As of 2026-09-10:

| Distro | Releases | Qt 6 | PipeWire |
|---|---|---|---|
| Fedora | current + one back: 44, 43 | 6.11 / 6.10 | 1.6 / 1.4 |
| Ubuntu | 26.04 LTS and later | 6.10 | 1.6 |
| Debian | 13 and later | 6.8 | 1.4 |
| Arch | rolling | current | current |

- **Floor: Qt 6.8 and PipeWire 1.4.2**, both set by Debian 13.
- Ubuntu 24.04 and Debian 12 are left out on purpose: both ship Qt 6.4.

### What these choices rule out

Each line is a choice made above and who it leaves without a package, or without a feature.
Keep it in step with them.

| Choice | Leaves out | What is left for them |
|---|---|---|
| Qt 6.8 floor | Everything built on Ubuntu 24.04 or Debian 12: Linux Mint 22, Pop!_OS 24.04, elementary OS 8 | The Flatpak, which brings its own Qt |
| PipeWire required, 1.4.2 floor | A session that still runs the PulseAudio daemon, or bare ALSA or JACK | Nothing: the app starts and says PipeWire can't be reached |
| Avahi for mDNS | A system with no avahi-daemon, or one where it is installed and not enabled (Arch), or where systemd-resolved answers mDNS instead | The picker's notice; speakers by URL (`speaker_urls`); a server has to be given this PC's address |
| Tray icon as a StatusNotifierItem | Stock GNOME (Fedora Workstation, Debian), which has no tray | The launcher opens the picker, and its gear Settings, which has Quit. Ubuntu's GNOME has the AppIndicator extension |
| Packages per release, x86_64 only | openSUSE, the RHEL family, anything on aarch64 | The Flatpak (Flathub builds aarch64), or a build from source |
| The updater keys on `ID` in `/etc/os-release` being `debian`, `ubuntu` or `fedora` | Derivatives with their own `ID` (LMDE, Linux Mint, Pop!_OS) even where the package installs, Arch, and an image-based Fedora (Silverblue, Kinoite), where `dnf` cannot upgrade a layered package | The newer release is announced with a link; the apt and dnf repositories still update a derivative that was pointed at a suite by hand |
| Little-endian only (`source_feed.cpp`) | Big-endian ports (s390x) | Nothing |
| Clipboard and window placement as the compositor allows | GNOME on Wayland takes no copy from the background; no Wayland compositor lets the picker open at the tray icon | "Music Assistant (we are the client)"; the picker is centred |

What this spec records of a running session is from GNOME (Mutter) and Plasma (KWin). Cinnamon,
Xfce and MATE have a StatusNotifierItem host and nothing above singles them out; no check on
them is recorded here.

## Updates

The app asks GitHub for the project's latest published release, at most once a day, and shows a
newer one in Settings and in the tray menu. It is the app's only request that nobody clicked
for. **Check for updates** in Settings turns it off (`updates/check`); the answer and its time
are kept in the settings file, so a restart asks nothing new.

Who installs the newer release depends on how this one was installed:

| Installed | The app |
|---|---|
| From the apt or dnf repository | Says so. The system's updates bring it. |
| Flatpak | Says so. Flatpak updates it. |
| From a release's `.deb` or `.rpm` | Offers **Install update**. |
| From a release's `.rpm`, layered on an image-based system (`/run/ostree-booted`: Silverblue, Kinoite) | Says so, and opens the release's page: `dnf upgrade` cannot work there. |
| Anything else: Arch, a build from source, a distro no package is built for | Says so, and opens the release's page. |

The package manager says which: `apt-cache policy` lists a repository under the installed
version, `dnf repoquery --installed` has the repository in `from_repo` (`@commandline` for a
file).

**Install update:**

1. Downloads the release's package for this system (`sendspin-for-linux-<version>-<ID><VERSION_ID>-<arch>`,
   from `/etc/os-release`), `SHA256SUMS` and `SHA256SUMS.asc`.
2. Verifies them: `SHA256SUMS` is signed with the package repositories' key, and lists the
   package under its name with its sum. The key is the file the installed package carries,
   `/usr/share/sendspin-for-linux/sendspin.asc` (`data/sendspin.asc`), and no other: none is
   ever downloaded, and a key elsewhere on the machine is not looked at. Its primary
   fingerprint is `85FF 9044 844F D44C 8BE6  98B9 C117 75C2 E4CA 1288`. The signing subkey
   expires on 2028-11-24: an installed app knows the key as its package has it, so a release
   that carries the extended key has to be out, and installed, before then.
3. Installs through `pkexec`, which asks for an administrator's password: `apt-get install` or
   `dnf upgrade` on the file, so new dependencies come with it.
4. Starts the new version in this one's place.

The app never runs as root. What does is one script, `install-update`, installed with the
package, and it trusts nothing it is handed: it copies the three files to a directory of its
own, verifies the copies exactly as step 2 does (the app's own check is the same script,
unprivileged, so a bad download is refused before anyone is asked for a password), and installs
the copy. So a download that is changed between the check and the install is refused, and
whoever calls the script directly gets nothing installed that the key did not sign. It also
refuses a package that is not this app, is not newer than the installed one, or is named for
another distro release than this machine's: an old signed release is not an update, and
another release's package is built against other libraries. On an image-based system it
installs nothing.

The check and the downloads go to GitHub over https and nowhere else, redirects included
(`api.github.com`, `github.com`, `*.githubusercontent.com`), and stop at a size no release
reaches. The signature is what is trusted; this only keeps the app from fetching what it would
refuse.

The release workflow signs `SHA256SUMS` in the `package-signing` environment, behind its
reviewer, before the draft is published, in a job that runs no action beside the key. It
verifies the signature against `data/sendspin.asc` as an installed app will, and fails when
they don't match. A release without the signature is only announced.

`sendspin-for-linux --update` does the same from a terminal: checks now, installs, exits.

Tests: the checker and the installer run against a stand-in release server on the loopback
interface, with a signature from a throwaway key (`src/update_test_data/`). CI installs each
`.deb` and `.rpm` from its file in a clean container and has it update itself to a later build
(`ci/update-test.sh`), with a stand-in for `pkexec`, which a container has no polkit for. It
also calls `install-update install` directly, with nothing having checked the files first.

## Depends on

- **sendspin-server-cpp** — early development, no release tags, API changes without deprecation:
  pin a commit. Needs C++20, CMake 3.25, OpenSSL 3, avahi-client. Missing for this spec:
  - **A floor on a live input's lead**, as `SourceRouteOptions::min_latency_us` gives a routed
    source, for when this PC's output is slower than every speaker.
  - **The format a speaker receives**, to show on hover as the Mac does. Nice to have.
- **sendspin-cpp** — v0.10.0 is the latest tag; pin a commit until the next one. Encryption,
  pairing, unpaired access and
  `source@v1` are all on `main`. Missing:
  - **Its pairing records, to the host.** No call lists them, none forgets one, and no callback
    reports a `server/unpair` or an eviction. The app keeps its own list from `on_paired()`,
    which can go stale, and Settings cannot offer Forget for a server.
  - **A new name while it runs.** The name is `SendspinClientConfig::name`, read when the client
    is made. A device name changed in Settings is kept at once and used from the next start.
  - mDNS, by design. The app advertises.
- **Both** fetch their dependencies with CMake FetchContent. The server's tests build the two
  libraries in one tree, so linking both works. The sources are vendored; see
  [Building offline](#building-offline).
- **sendspin-cpp-cli** — `src/pipewire_sink.cpp` and `src/pipewire_source.cpp` (with their
  headers) are copied into this repository for round 1, Apache-2.0, with a note of the commit
  they came from. The sink carries the two playback streams; the source is the starting point
  for the Sendspin output's capture side. Extracting a library both projects use comes later.
- **Music Assistant** — the line-in auto-play default, question 1.

## Open questions

Answered since the last draft, by the Mac or by the libraries: encryption in sendspin-cpp
(merged); key storage (files, 0600); source codec (FLAC); inputs (the Sendspin output only); the
app ID; where source audio plays (the app's own server lets the user choose; with MA, MA
chooses); per-speaker volume (not in v1: the group's volume only, which the server library
already sets); the sink's volume (PipeWire scales the captured audio, and it does not drive the
speakers); reuse from sendspin-cpp-cli (copy its PipeWire sink and source now, a shared library
later); offline builds (vendor the FetchContent dependencies); where the picker appears on
Wayland (the compositor places it, no layer-shell in v1; on X11 a click on the tray icon opens it
at the pointer, kept clear of the panels, and it is centred otherwise).

Still open:

1. **MA's line-in auto-play default.** For a client that is both player and source, MA
   pre-selects "This device". On a desktop that plays your own audio back out of your own
   speakers, delayed, until the user changes it. Ask MA to default it to Off or to ask during
   pairing; or point the user at the setting after pairing. Not re-checked since 2026-08-26.
2. **This PC's output slower than the group.** A Bluetooth output can need more than the speaker
   buffer. For now its row says "Can't play". Raising the lead instead needs the server library
   to take a floor for it from the host.
3. **Who honours the sink's latency.** Check mpv, Firefox, Chromium and GStreamer players through
   pipewire-pulse and natively, and what PipeWire does when the latency changes mid-stream.
4. **Switching the default output.** Ticking a speaker changes the system default, as the Mac
   does. Fedora users objected when AirPlay outputs took the default uninvited; this is the
   user's own click, but confirm it reads that way.
5. **More than one server.** One row, for the server that holds the connection. A second paired
   server displaces an idle first one (mac: `TODO.md` item 6). Show them all?
6. **How fast a dead speaker is noticed.** Measure it against real speakers; if it takes the
   write-stall limit, ask for a liveness check in sendspin-server-cpp.
