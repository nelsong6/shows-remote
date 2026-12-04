#![forbid(unsafe_code)]
//! The Shows remote: its command line, its terminal UI and the connection to a Shows
//! desktop. `run` is the whole program; the `shows-remote` binary and ordos's
//! `shows-remote` role both call it.

mod discovery;
mod info;
pub mod log;
mod picker;
mod ready;
pub mod token;
pub mod transport;
mod ui;

use clap::{Parser, Subcommand};
use serde_json::Value;
use shows_control::{Command, resolve_show};
use std::ffi::OsString;
use std::io::IsTerminal;
use transport::Session;

#[derive(Parser)]
#[command(
    version = info::version(),
    about = "Control a running Shows desktop on this PC or another home PC.",
    after_help = "Examples:\n  shows-remote\n  shows-remote upstairspc play\n  shows-remote upstairspc play \"The Simpsons\"\n  shows-remote upstairspc status --json\n\nNo arguments opens the instance picker. The target must already have Shows open."
)]
struct Args {
    target: Option<String>,
    #[arg(
        long,
        global = true,
        help = "Print the result as JSON (requires a command)"
    )]
    json: bool,
    #[arg(long, help = "Control Shows on this PC")]
    local: bool,
    #[command(subcommand)]
    command: Option<Action>,
}

#[derive(Subcommand)]
enum Action {
    /// Capture one ASCII video frame without changing playback.
    Preview,
    /// Show the target's current playback state.
    Status,
    /// List the target's current round and show IDs.
    Queue,
    /// Resume playback, or navigate to a show in the current round.
    Play { show: Option<String> },
    /// Pause playback (safe to repeat).
    Pause,
    /// Toggle fullscreen on the controlled TV, leaving playback unchanged.
    Fullscreen,
    /// Play another playlist, from where it was left.
    Playlist { name: String },
    /// Mark the current episode watched and move forward.
    Skip,
    /// Navigate back without marking watched.
    Previous,
    /// Move this episode to the back of its show's queue without marking watched.
    Defer,
    /// Seek by a relative number of seconds.
    Seek {
        #[arg(allow_hyphen_values = true)]
        seconds: f64,
    },
    /// Set volume from 0 to 130.
    Volume { level: f64 },
}

fn remote(args: Vec<OsString>) -> Result<(), String> {
    let args = Args::parse_from(std::iter::once(OsString::from("shows-remote")).chain(args));
    log::open("client");
    let mode = if args.command.is_some() {
        "command"
    } else {
        "interactive"
    };
    log::info(
        "start",
        &[
            ("version", &info::version()),
            ("mode", &mode),
            ("target", &args.target.as_deref().unwrap_or("-")),
            ("local", &args.local),
        ],
    );
    if args.command.is_none()
        && (args.json || !std::io::stdin().is_terminal() || !std::io::stdout().is_terminal())
    {
        return Err("The interactive remote needs a terminal. Use a command such as status --json for scripts.".into());
    }
    if args.command.is_none() {
        // One remote at a time (FP-17): the at menu brings its one window back, and a
        // picker opened some other way says so and exits before it touches the
        // terminal. Commands (`status --json`, `play`, ...) never take the lock: scripts
        // and Claude sessions run them while the remote is open.
        one_copy::claim_or_exit("shows-remote");
        crossterm::execute!(
            std::io::stdout(),
            crossterm::terminal::SetTitle("Shows remote")
        )
        .map_err(|e| format!("Could not set the Shows remote window title: {e}"))?;
        let mut target = args.target.map(|host| discovery::Target {
            host,
            local: args.local,
        });
        if args.local && target.is_none() {
            target = Some(discovery::Target {
                host: "local".into(),
                local: true,
            });
        }
        loop {
            let selected = match target.take() {
                Some(target) => Some(target),
                None => discovery::choose()?,
            };
            let Some(selected) = selected else {
                return Ok(());
            };
            let session = Session::connect(&selected.host, selected.local)?;
            if !ui::run(session, &selected.host, selected.local)? {
                return Ok(());
            }
        }
    }
    let target = args.target.as_deref().or(if args.local { Some("local") } else { None })
        .ok_or("Commands require a target: shows-remote <computer> status. Run shows-remote with no arguments to choose an instance.")?;
    let mut session = Session::connect(target, args.local)?;
    let Some(action) = args.command else {
        unreachable!();
    };
    let command = match action {
        Action::Status => Command::Status {},
        Action::Queue => Command::Queue {},
        Action::Preview => Command::Preview {},
        Action::Play { show: Some(query) } => Command::PlayShow {
            show_id: resolve_show(&session.call(Command::Status {})?, &query)?,
        },
        Action::Play { show: None } => Command::Play {},
        Action::Pause => Command::Pause {},
        Action::Fullscreen => Command::Fullscreen {},
        Action::Playlist { name } => Command::SelectPlaylist { playlist: name },
        Action::Skip => Command::Skip {},
        Action::Previous => Command::Previous {},
        Action::Defer => Command::Defer {},
        Action::Seek { seconds } => Command::Seek { seconds },
        Action::Volume { level } => Command::Volume { level },
    };
    command.validate()?;
    let result = session.call(command.clone())?;
    if args.json {
        println!(
            "{}",
            serde_json::to_string_pretty(&result).map_err(|e| e.to_string())?
        );
    } else {
        println!("{}", if args.local { "Local Shows" } else { target });
        match command {
            Command::Status {} => print_status(&result),
            Command::Preview {} => {
                let preview: shows_control::preview::VideoPreview =
                    serde_json::from_value(result).map_err(|e| e.to_string())?;
                preview.validate()?;
                for line in preview.fit(100, 40) {
                    println!("{line}");
                }
            }
            Command::Queue {} => {
                if let Some(round) = result.as_array() {
                    for (i, entry) in round.iter().enumerate() {
                        println!(
                            "{:>2}. {}  [{}]",
                            i + 1,
                            text(&entry["show_name"]),
                            text(&entry["show_id"])
                        );
                    }
                }
            }
            _ => println!("{}", text(&result["message"])),
        }
    }
    Ok(())
}

pub fn text(value: &Value) -> &str {
    value.as_str().unwrap_or("—")
}

pub fn current(status: &Value) -> &Value {
    let pos = status["round_pos"].as_u64().unwrap_or(0) as usize;
    &status["round"][pos]
}

pub fn clock(value: &Value) -> String {
    let seconds = value
        .as_f64()
        .filter(|v| v.is_finite() && *v >= 0.0)
        .unwrap_or(0.0) as u64;
    format!("{}:{:02}", seconds / 60, seconds % 60)
}

fn print_status(status: &Value) {
    let playback = &status["playback"];
    println!("{} — {}", text(&status["phase"]), text(&status["message"]));
    println!(
        "{} | {} / {} | {} | volume {}",
        text(&current(status)["show_name"]),
        clock(&playback["time_pos"]),
        clock(&playback["duration"]),
        if playback["paused"] == true {
            "paused"
        } else {
            "playing"
        },
        playback["volume"]
    );
    if let Some(alerts) = status["alerts"].as_array() {
        for alert in alerts {
            println!("{}", text(&alert["message"]));
        }
    }
}

/// The remote as its command line asks: `main` of the `shows-remote` binary, and the
/// `shows-remote` role of ordos, the world's one executable (ATT-55). `args` is the command
/// line after the program name; the result is the exit code.
#[must_use]
pub fn run(args: Vec<OsString>) -> i32 {
    match remote(args) {
        Ok(()) => {
            log::info("exit", &[]);
            0
        }
        Err(message) => {
            log::error("exit", &[("error", &message)]);
            eprintln!("shows-remote: {message}");
            1
        }
    }
}
