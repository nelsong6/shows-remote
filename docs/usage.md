# Shows Remote

Control Shows on this PC from a terminal. Shows must already be open here; the
remote never starts a player. The menu invokes its installed
binary directly and the app sets its own window title to **Shows remote**.

```powershell
shows-remote
```

Open **apps → shows remote** in the at menu, or run the command above. It connects to
Shows on this PC; when Shows isn't open, it shows Disconnected and why, and `r` tries
again. No player starts as a side effect.

**Another PC's player can no longer be driven from here** (SES-1020: ix reaches no
outside system). The instance picker, the `TARGET` argument and `--local` are gone with the
player's network port and its OpenBao sign-in: to drive the TV on another PC, run the
remote on that PC.

The remote is one copy
([FP-17](https://openproject.home.romaine.life/wp/FP-17)): the at menu brings its one
window back, and a picker started any other way while it is open (typed in a shell, a
script) prints `shows-remote is already open` and exits 1 at once. Only a remote that is
ending is waited for, up to 5 seconds. The commands below run whenever, with the remote
open or not.

Press `/` in the controller for its fzt command palette: playback controls,
**Toggle fullscreen** on the controlled TV (`f` is the shortcut),
**Play the … playlist** to switch the TV to another playlist (it resumes where that
playlist was left, and works with nothing loaded), play a show from the current round, reconnect, **info**, or quit.
Arrows select a show; Enter plays it. Space sets play/pause, `s` plays, `p` pauses,
`n` skips **and marks watched**, `b` goes back, `d` defers without marking watched,
left/right seek 10 seconds, and `+`/`-` change volume. `q` leaves Shows running;
`r` reconnects after a disconnect.

**info** shows this build's repo and link, its release and when it was built, the
running executable's path, and its checkout under `D:\repos` if this PC has one.
It also names the log, and says so if the log isn't being written.
Drag to select text as usual; any key closes the panel. A local build says
"development build, not from CI" for the values only CI can stamp.

Press **v** or choose **Show ASCII video** in the palette to replace the round
list with a live monochrome rendering of the player's video. Press **v** again
or choose **Show playlist** to return. Playback controls and connection messages
remain visible; choosing a show is still available through the palette.

The visualizer samples the existing GPU video surface, downscales to 160×90
before readback, and transfers at most four frames per second (about 60 KB/s
before transport overhead). It starts no decoder and saves no images. Turning it off,
opening the palette or info panel or quitting stops requests. Only one
preview request is outstanding; failures back off and remain visible without
disabling playback controls. Frames older than two seconds are hidden. A
minimized or fully covered player window reports that its video is unavailable
rather than showing the stale surface from before it was hidden.

Every session logs what it tried, sent and got back to
`%LOCALAPPDATA%\shows-remote\shows-remote.log`. `happened [<pc>] [<day>] [<HH:MM>] [<minutes>m]`
in ix shows its lines from any PC as `shows-remote`; the player's half is in its own log on the same PC.

```powershell
shows-remote status
shows-remote queue
shows-remote play
shows-remote pause
shows-remote fullscreen
shows-remote playlist background
shows-remote preview
shows-remote play "The Simpsons"
shows-remote seek -30
shows-remote volume 50
shows-remote status --json
```

`--restore` opens the remote as its save left it (the video view and the selected show);
entry uses it after a release or a crash. Commands act on this PC's Shows. Failures exit
nonzero and print to stderr. The interactive remote shows the player's alerts and disables
controls while disconnected or waiting for a reply. A timed-out
command may already have applied; inspect status before retrying.

## Installation

home-sync installs each signed release from main on every home PC, at
`C:\Program Files\at-home\shows-remote\current\shows-remote.exe`, and puts that
folder on PATH. The at menu runs it as `system:shows-remote tool:shows-remote`, one window in the
`system` session that relaunches on exit, directly, with no
PowerShell or batch wrapper. A release reaches every PC without anyone running an
installer; the remote does not check for updates on every opening. Defender skips
that folder through home-sync's exclusion for every managed tool, and home-sync
refuses a release not signed by the at-terminal certificate.

The command palette opens as a popup of the world over the remote's
pane, drawn by the fzt-automate the world keeps running (`picker open`,
FZTA-25), so no program starts for it. Outside the world it says so and fails.

This PC's player answers on loopback, port 45831; leave `SHOWS_CONTROL_PORT` unset
normally. Another PC's player, at its network port 45832 with a five-minute token OpenBao
signed for this PC, is no longer reached (SES-1020).

The player's requests log to `%APPDATA%\shows\shows.log`. The remote stores no
library, history, playback state or secrets.

## Home-service checklist applicability

- Tickets, source, CI and releases belong to the independent shows-remote project.
- Installation is home-sync's signed managed-tool release, with no desktop bundle.
- There is no sign-in: the player is on loopback. No new hosted service, browser login, identity
  issuer, secret store, DNS record, TLS listener or homepage URL is introduced.
- No new durable business state needs backup; the NAS database stays authoritative.
- The app is on demand. Connection state and exit status report unavailability;
  an always-on down alert would flag a normally closed TV app as a fault.

See the [remote-control contract](remote-control.md).
