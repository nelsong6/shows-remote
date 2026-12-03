#![forbid(unsafe_code)]

fn main() {
    std::process::exit(shows_remote::run(std::env::args_os().skip(1).collect()));
}
