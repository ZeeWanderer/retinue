use super::*;
use std::sync::atomic::AtomicBool;

#[test]
fn edit_preview_cancel_and_multiline_paste_keep_previous_content() {
    let gate = Gate::default();
    let (tx, _) = mpsc::channel(1);
    let book = Book {
        notes: vec![Note {
            title: "Leveling".into(),
            lines: vec!["a123b".into()],
            ..Default::default()
        }],
    };
    let mut notes = Notes::open(&gate, Ok(Arc::new(book)), true).unwrap();
    notes.act(Action::Show(0), &tx).unwrap();
    notes.act(Action::Edit, &tx).unwrap();
    assert_eq!(notes.splice(0, 1..4, "row\r\nnext"), Some((1, 4)));
    assert_eq!(notes.draft.lines, ["arow", "nextb"]);
    assert_eq!(notes.join(0), Some((0, 4)));
    assert_eq!(notes.draft.lines, ["arownextb"]);
    let long = "a".repeat(MAX_LINE_BYTES);
    assert!(notes.splice(0, 0..0, &long).is_none());
    assert_eq!(notes.draft.lines, ["arownextb"]);
    notes.act(Action::Preview, &tx).unwrap();
    assert_eq!(notes.blocks[0].text, "arownextb");
    notes.act(Action::Back, &tx).unwrap();
    assert_eq!(notes.page, Page::Edit);
    notes.act(Action::Back, &tx).unwrap();
    assert_eq!(notes.draft.lines, ["a123b"]);
    notes.act(Action::Delete, &tx).unwrap();
    assert!(notes.confirm);
    assert_eq!(notes.book.notes.len(), 1);
    gate.request();
    let stop = AtomicBool::new(false);
    assert!(!gate.quiesce_if_idle(true, &stop));
    drop(notes);
    assert!(gate.quiesce_if_idle(true, &stop));
    assert!(Notes::open(&gate, Ok(Arc::default()), true).is_none());
}

#[test]
fn stale_images_and_wheel_overflow_do_not_replace_visible_note() {
    let mut book = Book::default();
    for i in 0..=PAGE_SIZE {
        book.notes.push(Note {
            title: format!("Chart {i}"),
            lines: vec![format!("/example/{i}.png")],
            image: true,
            ..Default::default()
        });
    }
    let mut notes = Notes::open(&Gate::default(), Ok(Arc::new(book)), true).unwrap();
    let slots = notes.sectors();
    assert_eq!(slots[0].action, Action::Show(0));
    assert_eq!(slots[PAGE_SIZE].action, Action::Open);
    assert_eq!(slots[PAGE_SIZE + 1].action, Action::New);
    let (tx, mut rx) = mpsc::channel(1);
    notes.act(Action::Show(0), &tx).unwrap();
    let (_, old) = rx.try_recv().unwrap();
    notes.act(Action::Show(1), &tx).unwrap();
    assert!(old.send(Err("old".into())).is_err());
    assert!(!notes.poll_picture());
    let (_, current) = rx.try_recv().unwrap();
    assert!(current.send(Err("missing file".into())).is_ok());
    assert!(notes.poll_picture());
    assert!(matches!(&notes.picture,Some(Err(message)) if message=="missing file"));
    notes.act(Action::Open, &tx).unwrap();
    assert!(notes.picture.is_none());
    notes.act(Action::Page(1), &tx).unwrap();
    assert_eq!(notes.start, PAGE_SIZE);
}

#[test]
fn broken_notebook_cannot_be_accidentally_overwritten() {
    let mut notes = Notes::open(&Gate::default(), Err("bad file".into()), false).unwrap();
    assert!(notes.sectors().is_empty());
    let (tx, _) = mpsc::channel(1);
    notes.act(Action::New, &tx).unwrap();
    assert_eq!(notes.page, Page::Unavailable);
}
