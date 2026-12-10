// shows-remote: a terminal remote for Shows, the TV player, on this PC or another home PC. With no
// arguments it opens the instance picker and then the full-screen remote; with a command it runs
// that one command and prints the answer, for scripts and agents:
//
//     shows-remote                              # choose an instance, then the remote
//     shows-remote upstairspc play "The Simpsons"
//     shows-remote upstairspc status --json
//     shows-remote --local thispc pause
//
// shows_remote_run is the world's shows-remote role; src/main.c is the remote as its own program,
// for this repo's tests. Exit codes: 0 done, 1 failed (said on stderr and logged), 2 a command
// line it couldn't read.
#ifndef SHOWS_REMOTE_H
#define SHOWS_REMOTE_H

#include <stddef.h>

#include <base.h>

// The role's name: what the world starts it by.
#define SHOWS_REMOTE_ROLE "shows-remote"

// The shows-remote role: args are the count words after the role's name; the exit code.
int shows_remote_run(const str *args, size_t count);

// Reads the home inventory (the PCs the picker lists) from path instead of the NAS's copy: the
// tests' own file. The world hands it in after the role starts (ORD-166) once it can; until then
// the default is the NAS's state.json.
void shows_remote_inventory_use(str path);

// For entry (ORD-701): whether the remote's save (path, or "" for the world's saves folder) says a
// remote was open, not quit by the person, so one is started again with `shows-remote --restore`.
// False with none; fails when there are saves and none is whole, or another world holds the file.
STATUS enum status shows_remote_saved_open(str path, bool *open, struct error *err);

#endif
