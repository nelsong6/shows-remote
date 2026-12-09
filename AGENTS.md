# shows-remote

Independent terminal client for Shows, in C (ported from Rust in ORD-239). The player lives in
`ix/shows`; it owns playback, the NAS SQLite database, video capture and the versioned HTTP/SSE
protocol. This app never starts a player or reads that database. Read README.md for its files and
build, and [TESTING.md](TESTING.md) before verifying a change or updating the remote Nelson has
open.

- `src/` owns the CLI, terminal UI (ix/tui), the world's pickers for discovery and the palette,
  and the direct HTTP transport. Another PC's player is reached on its network port with a token
  OpenBao signed (`src/token.c`, through `romaine-auth home-token`, a role of the world). The
  target PC needs no remote installed.
- ix/shows-control holds the protocol. Protocol 1 is checked before any action; independent
  release SHAs do not have to match. Keep the protocol and behavior contract in
  [docs/remote-control.md](docs/remote-control.md).
- Scripts and agents read the commands' output, exit codes and stderr, and log-ship reads the log:
  keep them as they are. Preserve the command, at-menu entry, palette, info panel, playback state,
  visible failures, bounded requests and the bounded, secret-free app log
  ([contract L1–L5](docs/remote-control.md)). The info panel's repo, link, version and build time
  come only from CI's build stamp ([contract C7](docs/remote-control.md)).
- Nothing outside the world is started: the pickers are the world's (ix/language), and
  romaine-auth runs as the world's role. Every thread is joined before the run ends.

## Development

- Point `LOCALAPPDATA` (`XDG_CACHE_HOME` on Linux) at a temporary folder for any manual run: the
  real log is sent to the NAS, and a test line must never reach it. The tests use
  `shows_remote_log_use` and `shows_remote_inventory_use`.
- Never point a test at one of Nelson's players.
- Keep local builds to four cores. Before handing over changes, build and test with Ammon (`-j 4`,
  README's Build and verify) under ASan and UBSan, and run clang-tidy with the C suite's checks and
  c-checker, the house checker. The C suite runs all of them.
- getenv only through platform; no escape sequences outside ix/tui.
- Until the C world is born no release is published from here; home-sync keeps installing the last
  Rust release. A behavior change reaches Nelson's open window as TESTING.md describes once releases
  resume.
