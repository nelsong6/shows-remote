# shows-remote

Control an already running Shows player from a terminal. This repository owns
the terminal UI, fzt instance picker and palette, CLI, builds and releases. The [Shows desktop](https://forgejo.romaine.life/ix/shows) owns
playback, video capture and the authoritative NAS database.

Run `shows-remote`, or **apps → shows remote** in the at menu. `/` opens commands;
`v` switches between the playlist and live ASCII video. Quitting leaves the TV
running. See [usage](docs/usage.md) and the [client contract](docs/remote-control.md).

It reaches another PC's player directly on port 45832, signing in with a token OpenBao
signs for this PC, so the target needs only the player. No player, libmpv, database,
shell wrapper or NAS media is part of this package.

In C (ported from Rust in ORD-239), it is the world's `shows-remote` role
(`shows_remote_run`); `src/main.c` runs it as its own program for this repo's tests.

| File | What it is |
| --- | --- |
| `src/remote.c` | The command line (ix/decl), one-shot commands and their output, the interactive run |
| `src/transport.c` | One connection to a player (ix/shows-control): a worker runs commands in order, a watcher follows the status stream; what the log records about replies |
| `src/token.c` | The sign-in for another PC: an OpenBao home token for audience `shows` through ix/auth-client (what `romaine-auth home-token` asks), and its renewal |
| `src/discovery.c` | The instance picker: the house's PCs (ix/house), every PC probed at once |
| `src/picker.c` | The world's pickers (ix/language's PickerOpen), drawn by fzt-automate over this pane |
| `src/ui.c` | The full-screen remote on ix/tui, its palette and the info panel |
| `src/saved.c` | The remote's save (ix/save, declared in `gen/save/`): restored by `--restore`, written after each change, asked by entry |
| `src/ready.c` | Telling the world this copy is up, once its interface is on the terminal |
| `src/info.c`, `src/log.c`, `src/json.c` | The info panel (ix/buildinfo), the app log (ix/logline), JSON values (yyjson) |

## The save (ORD-701)

The full-screen remote declares its save in the language (`gen/save/save.proto`, kb
c-world-app-save-in-the-language), and ix/save keeps it as `shows-remote.save` in the world's saves
folder: whether a remote was open, the PC it controls (`local` for this PC's Shows, empty in the
instance picker), the ASCII video or the round, and the show selected in the round by its ID.
Playback is the player's and is never in it. The connection to the player isn't kept: it is
dialed again.

The remote writes it after each turn that changed it (a key, a palette choice, a new round), and
as it ends; never on a timer. Quitting (q, Esc, Ctrl+C, the palette's quit, or cancelling the
picker) clears "open". A release, a crash or a failure keeps it, and the next start then brings the
remote back (`--restore` does so in any case). As ix moves to a new build it closes the picker, which is
no quitting: the remote waits on one line, and the new build starts it again in its tab. A
target on the command line wins over the saved one. The save is opened once this copy holds the
one-copy lock.

Nothing in it names this PC (house world §0.2), and a restore never fails on it:

- a PC that can't be reached, or a target that isn't a computer's name, opens the instance picker;
- a show gone from the round leaves the selection where the player is;
- a save that can't be read is logged, and the remote opens as launched.

The test kit's kept saves are in `test/<declaration hash>.save`.

## Build and verify

anvil/builder builds it and its tests, under ASan and UBSan. In an ix/ix checkout (its ix.md, §8.1):

```powershell
bootstrap test ix/shows-remote=<this checkout>
.\out\debug\bin\ix.shows-remote.exe upstairspc status --json
```

The libraries it uses are listed in `uses`. Protocol changes are checked against the desktop's
`/remote/info` before controls; client and player release SHAs can differ while both implement
protocol 1, which ix/shows-control holds.

Windows and Linux CI run the C suite: the build and tests under the sanitizers, clang-tidy and
c-checker. Until the C world is born no release is published from this repository (kb
`c-world-birth-playbook`); home-sync keeps installing the last Rust release, `v0.1.N`, which the
paragraphs below describe.

home-sync installs it like every managed home tool: `shows-remote` in
`machine/state.json`'s `tools`, checked against the at-terminal certificate, under
`C:\Program Files\at-home\shows-remote\<tag>` with a `current` junction that running
copies don't block. That folder is covered by home-sync's Defender exclusion
(HOMECFG-130), so the client needs no exclusion of its own. Installing never
restarts the player; an open remote is updated as [TESTING.md](TESTING.md) describes.
Roll back by pinning a tag in `state.json`. It adds no service, credential store or
durable playback state.

The earlier per-user channel installer, its NAS channel
(`\\NelsonNAS\files\shows-remote-app`) and its `%LOCALAPPDATA%\shows-remote` Defender
exclusion (SHREMOTE-3) are retired; the log stays in that folder.

## Source history

The client was extracted from `ordos/shows` at
`8fe9064e031e6f0893c9de134b972776c46a5eea`. The permanent
[`history/from-shows`](https://forgejo.romaine.life/ix/shows-remote/src/branch/history/from-shows)
branch preserves the subtree's authors, commits and file history; main follows
the normal squash-merged PR workflow. The desktop no longer carries a client copy.
