# Local testing and updating the running app

The app is C, built by ix/builder into one native executable. ix/tui draws the controller; the
instance picker and the `/` command palette are the world's pickers, drawn by fzt-automate over
the remote's pane. PowerShell below is development tooling only.

## Build and automated checks

From the feature worktree, at most four jobs (this is a gaming PC):

```powershell
bootstrap test ix/shows-remote=<this checkout>   # in an ix/ix checkout (ix.md §8.1)
```

The builder builds the program and each `test/*.c` and runs them under ASan and UBSan; a test's
result is in `out\test-address\logs\<test>.log`. The C suite also runs LeakSanitizer and
ThreadSanitizer on Linux, clang-tidy and c-checker: run those too before pushing, and check each
exit code.

| Tests | Behavior covered |
| --- | --- |
| `test/cli_test.c` | One-shot commands, run in-process against a fake player on loopback (`test/server.h`): JSON output, rejected controls, playlists, fullscreen, ambiguous show names sending nothing, no implicit target, no interactive mode without a terminal, commands while the remote is open, sign-in before anything goes to another PC, what the log records, an unwritable log |
| `test/ui_test.c` | Palette actions, controls disabled while disconnected or waiting, the video view and its failures, the info panel, readiness after the first frame, small resizes |
| `test/info_test.c` | The info panel's lines (the stamp, Pacific time and age are ix/buildinfo's, tested there) |
| `test/log_test.c` | The standard logline line with its role, masking through logline's `redact`, the value cap, a log that can't be opened |
| `test/discovery_test.c`, `test/picker_test.c` | Inventory parsing, picker rows that target text can't forge, the picker request and its answer |
| `test/transport_test.c`, `test/token_test.c`, `test/ready_test.c` | Reply logging without bodies, token renewal, readiness told only once a line is shown |
| `test/text_test.c` | A log value capped at 1024 characters, never inside one, and a picker row's control characters (C0, DEL, C1) made spaces: both read through ix/base's UTF-8 |
| `test/saved_test.c` | The remote's save (ORD-701): ix/save's kit (every field set by a sample, save → restore → save the same bytes, every kept save in `test/` restored); this PC saved as local, a target that isn't a computer's name, a show gone from the round; the checkpoint through a save file in the temporary folder (nothing yet, written, unchanged writes nothing, restored by `--restore`, quit clears "open", a second remote gets none) |

A change to `gen/save/save.proto` changes the declaration's hash: the kit then fails, writing the
new kept save to `out/saves/`. Copy it into `test/` and commit it beside the old ones, which stay.

The tests log to files of their own (`shows_remote_log_use`) and never start a program: the
sign-in test passes because a test program is no world's, so romaine-auth can't start. Add a
focused test when interaction, protocol or logging behavior changes.

## Isolated terminal check

Never point a test at one of Nelson's players: a key in the controller changes what is on his
TV. The Rust's stand-in player (`examples/fake_player.rs`) was not ported (ORD-239); until it is,
the controller is checked against no player, which still draws the remote, its Disconnected
state, the palette, the info panel and resizes. Give the target on the command line (`--local
thispc`): the picker reads the home inventory on the NAS, which lists his real PCs.

Point `LOCALAPPDATA` at a temporary folder first, so the run's lines go there and not to the real
log (which is sent to the NAS), and `SHOWS_CONTROL_PORT` at a port nothing listens on:

```powershell
$qa = Join-Path ([IO.Path]::GetTempPath()) ('shows-remote-qa-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $qa
$exe = (Resolve-Path .\out\debug\bin\ix.shows-remote.exe).Path
tmux-throwaway start srqa -- -d -s system -x 120 -y 35
ordos -L srqa environment set -g LOCALAPPDATA $qa
ordos -L srqa environment set -g SHOWS_CONTROL_PORT 47911
ordos -L srqa tab new -d -M shows-remote -t system: -o remain-on-exit=relaunch $exe --local thispc
ordos -L srqa pane capture -p -t system:shows-remote
```

The test's variables go in the server's environment, not `-e`: a `tab reopen` rerun drops `-e`
variables and would reach his real log. The one-copy lock is per user with no scope of its own (the
Rust's `ONE_COPY_SCOPE` was dropped: one-copy reads no environment, and the world will hand the
scope in, ORD-166), so while his remote is open the test copy says `shows-remote is already open`;
commands run regardless. Keys go to whatever program has the pane, so capture before every key.

Check what the change affects:

- **Controller:** the title reads `Shows Remote → thispc`, the key line shows, and the window title
  is `Shows remote`. With no player it shows Disconnected; `r` tries again.
- **Palette:** `/` opens it (through the world's picker) with info, reconnect, change instance and
  quit; type `info`, Enter. Outside a world it says the pickers open through the world and fail.
- **Info:** Repo, Link, Version, Built, Installed, Checkout and Log. A local build reads
  `development build, not from CI` on the stamped lines. Any key closes it.
- **Resize:** `ordos -L srqa tab resize -t system:shows-remote -x 40 -y 12`, then back.
- **Log:** `$qa\shows-remote\shows-remote.log` has `start`, `connect-failed` or `connect`, and
  `disconnected` lines, each the standard logline line with `role=client`.
- **Quit:** `q` ends the app and its process is gone; the window stays with `remain-on-exit`.

### Cleanup

`tmux-throwaway end srqa`, then remove this run's `shows-remote-qa-*` folder by its full path.
Never end the `at` server or every `shows-remote.exe`.

## Previewing a change for Nelson

A change to what he sees is shown to him before it ships, in his own window: run the
test build on the throwaway server from the isolated check above, then put it in the
bottom half of his pane with `tmux-throwaway show <server>` (its `-t` names a session
on that server, not his pane). Before telling him what it shows, read what he
will see: the shown pane is alive (`message show -p -t <shown pane> '#{pane_dead}'`
prints `0`), `ordos -L <server> pane capture -p` shows the case you're describing, and
every pane of your own window on `at` is captured and read. The turn his answer
settles it, end the server with `tmux-throwaway end <server>` and close the shown pane
if it stays (AHT-114).

## Updating the window Nelson has open

A merge's release is installed on every PC by home-sync, but the remote already open
in his window keeps running the old program. A behavior change is finished only when
that window runs the new release, without him closing or reopening it.
Documentation-only changes need no restart.

1. Confirm the install: `home-sync tools` lists `shows-remote` at the new
   `v0.1.N`, and on the managed program `--version` prints that version and
   `Get-AuthenticodeSignature` is `Valid`, `CN=at-terminal`.
2. Find his pane and its process. Match `pane_pid` to the process or its parent; never
   reuse a pane ID from an earlier session.

   ```powershell
   pane list -a -F '#{pane_id}|#{pane_current_command}|#{pane_pid}|#{pane_start_command}'
   Get-CimInstance Win32_Process -Filter "Name='shows-remote.exe'" |
       Select-Object ProcessId, ParentProcessId, ExecutablePath, CreationDate
   ```

3. Capture it (`pane capture -e -p -t <pane>`) and note his place: the picker or
   the controller, which PC (`Shows Remote → <name>`), and whether the video view is on.
   If the palette, a search or the info panel is open, he is in the middle of
   something: leave the pane until it is closed.
4. Replace only that pane, with the program and no arguments, as the menu starts it,
   so a later restore still opens the picker. Give the path as its own argument;
   one string goes through a shell, which splits it at the space.

   ```powershell
   pane respawn -k -t <pane> 'C:\Program Files\at-home\shows-remote\current\shows-remote.exe'
   ```

   Ending the remote never touches the player, so the TV keeps playing. (A release that
   has the save (ORD-701) can be respawned with `--restore` as its own argument instead:
   it comes back on the same PC and view with the same show selected, and step 5 isn't
   needed.)
5. Put him back: on the picker, `Down`, type the PC's name, confirm the highlighted row
   with `pane capture -e`, Enter; then `v` if the video view was on. Send no playback
   key: those change his TV.
6. Read it back: the process's `ExecutablePath` and `CreationDate` are the new program,
   started after the install, and the capture shows the controller on the same PC and
   view.

Use the live `at` server only for these steps and reading back his window: never for
QA keys.
