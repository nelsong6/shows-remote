//! A picker is fzt's in a tmux popup over the remote's pane, drawn by the fzt-automate tmux
//! keeps running (tmux's display-picker, FZTA-25), so no program starts for it; no shell
//! interprets its output.
use std::io::Write;
use std::process::{Command, Stdio};

pub struct Choice {
    pub id: String,
    pub name: String,
    pub description: String,
}

fn field(value: &str) -> String {
    value
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect()
}

pub fn rows(choices: &[Choice]) -> String {
    choices
        .iter()
        .map(|c| {
            format!(
                "{}\t{}\t{}\n",
                field(&c.name),
                field(&c.description),
                field(&c.id)
            )
        })
        .collect()
}

/// The tmux pane the pickers open over: they open through tmux.
pub fn pane() -> Result<String, String> {
    std::env::var("TMUX_PANE")
        .map_err(|_| "The pickers open through tmux, and this isn't running in tmux".into())
}

pub fn select(title: &str, choices: &[Choice]) -> Result<Option<String>, String> {
    let pane = pane()?;
    let mut child = Command::new("tmux")
        .args([
            "display-picker",
            "-t",
            &pane,
            "-b",
            "none",
            "#{@fzt-automate}",
            "pick",
        ])
        .args([
            "--border",
            "--title",
            title,
            "--header",
            "Action\tDetails",
            "--nth",
            "1,2",
            "--accept-nth",
            "3",
        ])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| format!("Could not open the picker through tmux: {e}"))?;
    let written = child
        .stdin
        .take()
        .unwrap()
        .write_all(rows(choices).as_bytes());
    let output = child.wait_with_output().map_err(|e| e.to_string())?;
    if output.status.code() == Some(130) {
        return Ok(None);
    }
    written.map_err(|e| format!("Could not send choices to the picker: {e}"))?;
    if !output.status.success() {
        let said = String::from_utf8_lossy(&output.stderr);
        return Err(match said.trim() {
            "" => format!("The picker exited with {}", output.status),
            said => format!("The picker failed: {said}"),
        });
    }
    let id = String::from_utf8(output.stdout)
        .map_err(|e| e.to_string())?
        .trim()
        .to_owned();
    if !choices.iter().any(|c| c.id == id) {
        return Err("The picker returned an unknown selection".into());
    }
    Ok(Some(id))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn target_text_cannot_inject_picker_rows_or_actions() {
        let rows = rows(&[Choice {
            id: "play".into(),
            name: "a\nquit".into(),
            description: "x\ty\u{1b}[31m".into(),
        }]);
        assert_eq!(rows, "a quit\tx y [31m\tplay\n");
    }
}
