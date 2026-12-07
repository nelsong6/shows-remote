//! Telling the world this copy of the remote is up (its readiness `told` in ix/ix's src/main.rs): the move
//! counts a new copy moved only once it is up (kb ordos-move-moved-means-running), and up is
//! the moment the remote's interface is first on the terminal: the instance search's first
//! line, or the remote's first frame when a target was given. Never earlier, never on a timer.
use std::io::{self, Write};
use std::sync::Once;

use at_language::{RoleReady, World};

use crate::log;

static TOLD: Once = Once::new();

/// The remote's interface is on the terminal: the world is told, once per process, on a
/// thread of its own so the interface never waits on the world. A copy a person typed in a
/// pane is no start of the world's, which the world says; that is logged, never shown.
pub fn drawn() {
    TOLD.call_once(|| {
        std::thread::spawn(tell);
    });
}

fn tell() {
    match World::connect_caller() {
        Ok(mine) => {
            if let Err(e) = mine.world.role_ready(RoleReady {}) {
                log::info("ready-untold", &[("why", &e)]);
            }
        }
        Err(e) => log::info("ready-untold", &[("why", &e)]),
    }
}

/// Writes a line the remote shows, and once it is on the terminal (flushed) says so through
/// `drawn`.
pub fn say(out: &mut impl Write, line: &str, drawn: impl FnOnce()) -> io::Result<()> {
    writeln!(out, "{line}")?;
    out.flush()?;
    drawn();
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;
    use std::rc::Rc;

    /// A terminal that keeps what reached it only once flushed.
    struct Screen {
        pending: Vec<u8>,
        shown: Rc<Cell<usize>>,
    }

    impl Write for Screen {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            self.pending.extend_from_slice(buf);
            Ok(buf.len())
        }
        fn flush(&mut self) -> io::Result<()> {
            self.shown
                .set(self.shown.get() + std::mem::take(&mut self.pending).len());
            Ok(())
        }
    }

    #[test]
    fn a_line_is_told_only_once_it_is_on_the_terminal() {
        let shown = Rc::new(Cell::new(0));
        let mut screen = Screen {
            pending: Vec::new(),
            shown: shown.clone(),
        };
        let mut at_tell = None;
        say(
            &mut screen,
            "Looking for running Shows instances…",
            || {
                at_tell = Some(shown.get());
            },
        )
        .unwrap();
        assert!(
            at_tell.is_some_and(|n| n > 0),
            "told with {at_tell:?} bytes on the terminal"
        );
    }
}
