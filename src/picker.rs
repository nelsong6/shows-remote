//! A picker is fzt's in a popup over the remote's pane, drawn by the fzt-automate the world
//! keeps running (FZTA-25), so no program starts for it. The remote asks the world's sessions
//! role for it in the world's language (a typed `PickerOpen`, ATT-55): the choices go as typed
//! rows and the pick comes back as the row's number, so no shell or text format is between.
use at_language::{Caller, PickerAnswer, PickerOpen, Row, Target, World, picker_answer, target};

/// The program that draws the picker, by the capability that names it.
const CAPABILITY: &str = "fzt-automate";

pub struct Choice {
    pub id: String,
    pub name: String,
    pub description: String,
}

/// A row's text with its control characters made spaces, as the picker draws one line a row.
fn field(value: &str) -> String {
    value
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect()
}

/// The choices as the picker's rows, each numbered by its place in `choices`.
pub fn rows(choices: &[Choice]) -> Vec<Row> {
    choices
        .iter()
        .zip(0u32..)
        .map(|(c, id)| Row {
            depth: 0,
            name: field(&c.name),
            description: field(&c.description),
            hint: String::new(),
            id,
            tags: Vec::new(),
        })
        .collect()
}

/// The world the pickers open in, connected: the one this program's pane is in, found by
/// asking the worlds (the language's `World::connect_caller`), never named here.
pub fn world() -> Result<World, String> {
    World::connect_caller()
        .map(|mine| mine.world)
        .map_err(|e| format!("The pickers open through the world, and it isn't reachable: {e}"))
}

/// The picker the world shows over the caller's pane. fzt reads each row as depth, name,
/// description, hint, number and tags (the sessions role writes them so); it searches the
/// name and description and prints the number.
fn request(title: &str, choices: &[Choice]) -> PickerOpen {
    let args = [
        "pick",
        "--border",
        "--title",
        title,
        "--header",
        "Action\tDetails",
        "--tiered",
        "--nth",
        "1,2",
        "--accept-nth",
        "4",
    ];
    PickerOpen {
        target: Some(Target {
            target: Some(target::Target::Caller(Caller {})),
        }),
        border_lines: Some("none".into()),
        capability: CAPABILITY.into(),
        args: args.iter().map(|&arg| arg.to_owned()).collect(),
        rows: rows(choices),
        ..PickerOpen::default()
    }
}

/// The choice picked, by its id; `None` when the picker is cancelled.
fn picked(answer: &PickerAnswer, choices: &[Choice]) -> Result<Option<String>, String> {
    match answer.result {
        Some(picker_answer::Result::Row(row)) => usize::try_from(row)
            .ok()
            .and_then(|row| choices.get(row))
            .map(|choice| Some(choice.id.clone()))
            .ok_or_else(|| "The picker returned an unknown selection".into()),
        Some(picker_answer::Result::Cancelled(_)) | None => Ok(None),
    }
}

pub fn select(title: &str, choices: &[Choice]) -> Result<Option<String>, String> {
    let answer = world()?
        .picker_open(request(title, choices))
        .map_err(|e| format!("The picker failed: {e}"))?;
    picked(&answer, choices)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn choice(id: &str, name: &str, description: &str) -> Choice {
        Choice {
            id: id.into(),
            name: name.into(),
            description: description.into(),
        }
    }

    #[test]
    fn target_text_cannot_inject_picker_rows_or_actions() {
        let rows = rows(&[choice("play", "a\nquit", "x\ty\u{1b}[31m")]);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].name, "a quit");
        assert_eq!(rows[0].description, "x y [31m");
        assert_eq!(rows[0].id, 0);
    }

    #[test]
    fn a_pick_is_the_choice_at_its_row() {
        let choices = [choice("play", "Play", ""), choice("quit", "Quit", "")];
        let row = |row| PickerAnswer {
            result: Some(picker_answer::Result::Row(row)),
            ..PickerAnswer::default()
        };
        assert_eq!(picked(&row(1), &choices), Ok(Some("quit".into())));
        assert!(picked(&row(2), &choices).is_err());
        let cancelled = PickerAnswer {
            result: Some(picker_answer::Result::Cancelled(at_language::Done {})),
            ..PickerAnswer::default()
        };
        assert_eq!(picked(&cancelled, &choices), Ok(None));
    }

    #[test]
    fn the_picker_is_over_the_callers_pane_and_returns_the_row_number() {
        let request = request("Shows", &[choice("play", "Play", "now")]);
        assert_eq!(request.capability, "fzt-automate");
        assert!(matches!(
            request.target.and_then(|t| t.target),
            Some(target::Target::Caller(_))
        ));
        let accept = request
            .args
            .iter()
            .position(|a| a == "--accept-nth")
            .unwrap();
        assert_eq!(request.args[accept + 1], "4");
        assert_eq!(request.rows[0].name, "Play");
    }
}
