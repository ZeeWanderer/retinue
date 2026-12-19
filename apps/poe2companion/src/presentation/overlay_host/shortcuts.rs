use super::{Binding, ModMask, Overlay, Target};
use crate::{
    domain::{
        notes::Book,
        preferences::keys::{Chord, Keys, Shortcut},
        presets::{FUNCTION_KEYS, Kind, Presets},
    },
    presentation::{
        evaluate::panel::keymap,
        notes::Notes,
        presets::{Action, Editor, Field},
        radial::Outcome,
    },
};
use retinue_client::reload::Interaction;
use retinue_ui::{
    clipboard_worker::{Clipboard, Operation},
    schedule::Ping,
    window_input::{HeldShortcut, Press},
};
use std::time::{Duration, Instant};
use tokio::sync::oneshot;

pub(super) const NOTE: usize = 5;
pub(super) const STASH: usize = 6;
pub(super) const COMMAND: usize = 7;
pub(super) const FIRST_KEY: usize = 8;
const FIRST_TRADE: usize = FIRST_KEY + FUNCTION_KEYS.len();
const COUNT: usize = FIRST_TRADE + Shortcut::TRADE.len();
const _: () = assert!(COUNT <= u32::BITS as usize);

fn binding(key: Chord) -> Binding {
    let mut modifiers = ModMask::default();
    if key.control {
        modifiers |= ModMask::CONTROL;
    }
    if key.alt {
        modifiers |= ModMask::M1;
    }
    if key.shift {
        modifiers |= ModMask::SHIFT;
    }
    Binding {
        keysym: key.symbol,
        modifiers,
    }
}

pub(super) fn bindings(keys: Keys) -> Vec<Binding> {
    chords(keys).map(binding).collect()
}

fn chords(keys: Keys) -> impl Iterator<Item = Chord> {
    use Shortcut::*;
    [
        keys.get(Evaluate),
        Chord::new(0xff1b, false, false, false),
        keys.get(Inspect),
        Chord::function(9),
        keys.get(Market),
        keys.get(Notes),
        keys.get(Stash),
        keys.get(Commands),
    ]
    .into_iter()
    .chain(FUNCTION_KEYS.map(Chord::function))
    .chain(Shortcut::TRADE.map(|key| keys.get(key)))
}

type Response = oneshot::Sender<Result<(), String>>;
struct Copy {
    name: String,
    result: oneshot::Receiver<Result<(), String>>,
    _hold: Interaction,
}

pub(super) struct Shortcuts {
    wake: Ping,
    clipboard: Option<Clipboard<Response>>,
    copying: Option<Copy>,
    pub held: Option<HeldShortcut>,
    failed: u32,
    last_window: Option<u32>,
}
impl Shortcuts {
    pub fn new(wake: Ping) -> Self {
        Self {
            wake,
            clipboard: None,
            copying: None,
            held: None,
            failed: 0,
            last_window: None,
        }
    }

    fn submit(&mut self, name: String, text: String, hold: Interaction) -> Result<(), String> {
        if self.copying.is_some() {
            return Err("Clipboard busy".into());
        }
        if self.clipboard.is_none() {
            let wake = self.wake.clone();
            self.clipboard = Some(Clipboard::new(move |tx: Response, result| {
                let _ = tx.send(result.map(|_| ()));
                wake.ping();
            })?);
        }
        let (tx, result) = oneshot::channel();
        self.clipboard
            .as_ref()
            .unwrap()
            .submit(tx, Operation::Write(text))?;
        self.copying = Some(Copy {
            name,
            result,
            _hold: hold,
        });
        Ok(())
    }

    fn poll(&mut self) -> Option<String> {
        let copy = self.copying.as_mut()?;
        let result = match copy.result.try_recv() {
            Ok(Ok(())) => format!("Copied: {}", copy.name),
            Err(oneshot::error::TryRecvError::Empty) => return None,
            _ => "Clipboard unavailable".into(),
        };
        self.copying = None;
        Some(result)
    }
}

fn shortcut_ids(
    book: &Presets,
    notes: bool,
    failed: u32,
    panel: bool,
    utilities: bool,
    offers: Option<&crate::presentation::offers::Inbox>,
) -> ([usize; COUNT], usize) {
    let mut ids = [0; COUNT];
    let mut len = 0;
    for i in 0..COUNT {
        if failed & (1 << i) != 0 {
            continue;
        }
        let on = match i {
            1 => panel,
            0 | 2 | 3 | 4 => true,
            _ if !utilities => false,
            NOTE => notes,
            STASH => book.stash_wheel,
            COMMAND => book.command_wheel,
            FIRST_TRADE.. => {
                offers.is_some_and(|q| q.shortcut(Shortcut::TRADE[i - FIRST_TRADE]).is_some())
            }
            _ => book.with_key(FUNCTION_KEYS[i - FIRST_KEY]).is_some(),
        };
        if on {
            ids[len] = i;
            len += 1;
        }
    }
    (ids, len)
}

impl Overlay {
    pub(super) fn bind_shortcuts(&mut self, window: Option<u32>, idle: bool) -> Result<(), String> {
        let Some(id) = window else {
            return self.window_input.bind(None, &[]);
        };
        if self.shortcuts.last_window != Some(id) {
            self.shortcuts.failed = 0;
            self.shortcuts.last_window = Some(id);
        }
        let wheel = self.interaction.radial.is_some();
        let (mut ids, len) = shortcut_ids(
            &self.preferences.presets,
            self.preferences.note_wheel,
            self.shortcuts.failed,
            self.panel_visible() && !wheel,
            idle || wheel,
            (idle && self.interaction.hud.offers).then_some(&self.model.offers),
        );
        let Err(error) = self.window_input.bind(window, &ids[..len]) else {
            return Ok(());
        };
        // Identify unavailable bindings once per window or configuration change.
        let mut accepted = 0;
        self.window_input.bind(window, &[])?;
        for i in 0..len {
            let candidate = ids[i];
            ids[accepted] = candidate;
            if self.window_input.bind(window, &ids[..accepted + 1]).is_ok() {
                accepted += 1;
            } else {
                self.shortcuts.failed |= 1 << candidate;
                self.window_input.bind(window, &ids[..accepted])?;
            }
        }
        self.copy_notice("Some shortcuts are unavailable".into());
        Err(error)
    }

    pub(super) fn keymap_action(&mut self, action: keymap::Action) {
        use keymap::Action::*;
        self.interaction.leave_panel();
        self.interaction.close_popup();
        self.return_focus_requested = self.presentation.keyboard;
        if action == Open {
            let error = (self.shortcuts.failed != 0).then(|| {
                let labels = chords(self.preferences.keys)
                    .enumerate()
                    .filter(|(i, _)| self.shortcuts.failed & (1 << i) != 0)
                    .map(|(_, k)| k.label())
                    .collect::<Vec<_>>();
                format!("Unavailable: {}", labels.join(", "))
            });
            self.interaction.keymap = Some(Box::new(keymap::Editor {
                draft: self.preferences.keys,
                error,
                ..Default::default()
            }));
            return;
        }
        let Some(editor) = self.interaction.keymap.as_mut() else {
            return;
        };
        editor.error = None;
        editor.listening = None;
        match action {
            Listen(key) => {
                editor.listening = Some(key);
                self.return_focus_requested = false;
            }
            Show(page) => editor.page = page,
            Reset => editor.draft = Keys::default(),
            Cancel => self.interaction.keymap = None,
            Save => {
                let draft = editor.draft;
                if let Err(message) = draft
                    .validate(&self.preferences.presets)
                    .and_then(|_| self.window_input.configure(&bindings(draft)))
                {
                    editor.error = Some(message);
                    return;
                }
                let old = std::mem::replace(&mut self.preferences.keys, draft);
                if let Err(message) = self.preferences.save() {
                    self.preferences.keys = old;
                    if let Err(e) = self.window_input.configure(&bindings(old)) {
                        eprintln!("poe2companion: restore shortcuts: {e}");
                    }
                    editor.error = Some(message);
                    return;
                }
                self.shortcuts.failed = 0;
                self.interaction.keys = draft;
                self.interaction.keymap = None;
            }
            Open => unreachable!(),
        }
    }

    pub(super) fn capture_key(&mut self, chord: Chord) {
        let Some(editor) = self.interaction.keymap.as_mut() else {
            return;
        };
        if (0xffe1..=0xffee).contains(&chord.symbol) {
            return;
        }
        let Some(action) = editor.listening.take() else {
            return;
        };
        if chord.symbol != 0xff1b {
            editor.error = editor
                .draft
                .assign(action, chord, &self.preferences.presets)
                .err();
        }
        self.return_focus_requested = true;
    }

    pub(super) fn close_presets(&mut self) {
        self.interaction.presets = None;
        self.interaction.radial = None;
        self.interaction.leave_panel();
        self.interaction.drag = None;
        self.return_focus_requested = self.presentation.keyboard;
    }

    pub(super) fn preset_action(&mut self, action: Action) {
        self.interaction.leave_panel();
        self.interaction.close_popup();
        self.return_focus_requested = self.presentation.keyboard;
        if self.interaction.presets.is_none() {
            if let Action::Open(kind) = action {
                self.interaction.presets =
                    Editor::open(&self.gate, &self.preferences.presets, kind).map(Box::new);
            }
            return;
        }
        let editor = self.interaction.presets.as_mut().unwrap();
        if let Action::Copy(i) = action {
            if let Some(entry) = editor.book.entries(editor.kind).get(i) {
                self.pointer_copy = Some(entry.text.clone());
                editor.copied = Some(i);
                editor.error = None;
            }
            return;
        }
        if let Err(e) = editor.act(action, |book| {
            self.preferences.keys.validate(book)?;
            let old = std::mem::replace(&mut self.preferences.presets, book.clone());
            if let Err(e) = self.preferences.save() {
                self.preferences.presets = old;
                return Err(e);
            }
            self.shortcuts.failed = 0;
            Ok(())
        }) {
            editor.error = Some(e);
        }
    }

    pub(super) fn preset_key(
        &mut self,
        symbol: u32,
        control: bool,
        alt: bool,
        shift: bool,
        text: Option<&str>,
    ) {
        match symbol {
            0xff1b => self.escape(),
            0xff0d | 0xff8d if control => self.preset_action(Action::Save),
            0xff0d | 0xff8d | 0xff09 | 0xfe20 => {
                let next = match self.interaction.focus {
                    Some(Target::PresetField(Field::Name)) => Field::Text,
                    Some(Target::PresetField(Field::Text))
                        if !matches!(symbol, 0xff09 | 0xfe20) =>
                    {
                        self.preset_action(Action::Save);
                        return;
                    }
                    _ => Field::Name,
                };
                self.begin_edit(Target::PresetField(next), false);
            }
            _ if self.interaction.focus.is_some() => {
                if self.view.editor.key(symbol, control, shift) {
                    self.sync_editor();
                } else if !control
                    && !alt
                    && let Some(text) = text
                {
                    self.insert_text(text);
                }
            }
            _ => {}
        }
    }

    fn copy_notice(&mut self, text: String) {
        self.interaction.notice = Some((text, Instant::now() + Duration::from_secs(2)));
    }
    fn copy_preset(&mut self, kind: Kind, index: usize) {
        let Some(entry) = self.preferences.presets.entries(kind).get(index) else {
            return;
        };
        let Some(hold) = self.gate.try_interaction() else {
            return;
        };
        if let Err(e) = self
            .shortcuts
            .submit(entry.name.clone(), entry.text.clone(), hold)
        {
            self.copy_notice(e);
        }
    }

    pub(super) fn utility_press(&mut self, press: &Press, pid: Option<u32>) -> bool {
        if self.model.copying
            || self.panel_visible()
            || self.shortcuts.held.is_some()
            || self.activate_requested.is_some()
            || self.game_window.is_none()
            || self.focus.as_ref().and_then(|f| f.active_game_window(pid)) != self.game_window
        {
            return false;
        }
        let Ok(hold) = self.window_input.begin_hold(press) else {
            return false;
        };
        if press.binding >= FIRST_TRADE {
            if !self.interaction.hud.offers {
                return false;
            }
            let key = Shortcut::TRADE[press.binding - FIRST_TRADE];
            let Some(action) = self.model.offers.shortcut(key) else {
                return false;
            };
            self.shortcuts.held = Some(hold);
            if let Some((player, message)) = self.model.offers.act_shortcut(action) {
                let Some(guard) = self.gate.try_interaction() else {
                    return false;
                };
                let name = format!("{} ({player})", key.title());
                if let Err(error) = self.shortcuts.submit(name, message, guard) {
                    self.copy_notice(error);
                }
            }
            return true;
        }
        if press.binding >= FIRST_KEY {
            let key = FUNCTION_KEYS[press.binding - FIRST_KEY];
            if let Some((kind, i)) = self.preferences.presets.with_key(key) {
                self.shortcuts.held = Some(hold);
                self.copy_preset(kind, i);
                return true;
            }
            return false;
        }
        self.interaction.leave_panel();
        self.interaction.keys = self.preferences.keys;
        if press.binding == NOTE {
            if !self.preferences.note_wheel {
                return false;
            }
            let book = self.notebook.clone().map(Ok).unwrap_or_else(Book::load);
            let Some(notes) = Notes::open(&self.gate, book, true) else {
                return false;
            };
            self.interaction
                .open_wheel(notes.sectors(), Target::Note, Some(hold));
            self.interaction.notes = Some(Box::new(notes));
        } else {
            let kind = if press.binding == STASH {
                Kind::Stash
            } else {
                Kind::Command
            };
            if !self.preferences.presets.wheel_enabled(kind) {
                return false;
            }
            let Some(editor) = Editor::open(&self.gate, &self.preferences.presets, kind) else {
                return false;
            };
            self.interaction
                .open_wheel(editor.sectors(), Target::Preset, Some(hold));
            self.interaction.presets = Some(Box::new(editor));
        }
        true
    }

    pub(super) fn cancel_wheel(&mut self) {
        if self.interaction.radial.take().is_some() {
            self.interaction.notes = None;
            self.interaction.presets = None;
            self.interaction.leave_panel();
        }
    }

    pub(super) fn update_utilities(&mut self, pid: Option<u32>) -> bool {
        let mut dirty = false;
        if self.shortcuts.held.as_ref().is_some_and(|hold| {
            !self.presentation.game_active
                || !self
                    .window_input
                    .sample_hold(hold)
                    .ok()
                    .flatten()
                    .is_some_and(|s| s.down)
        }) {
            self.shortcuts.held = None;
        }
        if let Some(message) = self.shortcuts.poll() {
            self.copy_notice(message);
            dirty = true;
        }
        if let Some(notes) = &mut self.interaction.notes {
            dirty |= notes.poll_picture();
        }
        let Some(wheel) = self.interaction.radial.as_mut() else {
            return dirty;
        };
        if wheel.next > Instant::now() {
            return dirty;
        }
        let sample = wheel
            .shortcut
            .as_ref()
            .filter(|_| self.game_window.is_some() && self.presentation.game_active)
            .and_then(|hold| self.window_input.sample_hold(hold).ok().flatten());
        let Some(sample) = sample else {
            self.cancel_wheel();
            return true;
        };
        match wheel.sample(sample, self.preferences.scale) {
            Outcome::Changed(changed) => dirty || changed,
            Outcome::Release(action) => {
                let active = self
                    .focus
                    .as_ref()
                    .and_then(|focus| focus.active_game_window(pid));
                if let Some(target) = action
                    && active == self.game_window
                {
                    self.interaction.radial = None;
                    if let Target::Preset(Action::Copy(index)) = target {
                        if let Some(editor) = &self.interaction.presets {
                            self.copy_preset(editor.kind, index);
                        }
                        self.close_presets();
                    } else {
                        self.click(target);
                    }
                } else {
                    self.cancel_wheel();
                }
                true
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::presets::Entry;
    #[test]
    fn only_bind_applicable_trade_actions_when_queue_is_visible() {
        use crate::presentation::offers::{Action as OfferAction, Inbox, List};
        let mut inbox = Inbox::preview();
        let bound = |q: &Inbox, key| {
            let (ids, n) = shortcut_ids(&Presets::default(), false, 0, false, true, Some(q));
            let index = Shortcut::TRADE.iter().position(|k| *k == key).unwrap();
            ids[..n].contains(&(FIRST_TRADE + index))
        };
        assert!(bound(&inbox, Shortcut::TradeWait));
        assert!(!bound(&inbox, Shortcut::TradeLocate));
        inbox.stash_open = true;
        assert!(bound(&inbox, Shortcut::TradeLocate));
        assert!(!bound(&inbox, Shortcut::TradeVisit));
        inbox.act(OfferAction::Direction(List::Outgoing));
        assert!(bound(&inbox, Shortcut::TradeVisit));
        assert!(!bound(&inbox, Shortcut::TradeWait));
        let (ids, n) = shortcut_ids(&Presets::default(), false, 0, true, false, Some(&inbox));
        assert!(ids[..n].iter().all(|&i| i < FIRST_TRADE));
        inbox.folded = true;
        assert!(Shortcut::TRADE.into_iter().all(|k| !bound(&inbox, k)));
    }
    #[test]
    fn remapping_changes_the_game_binding_and_leaves_the_wheels_independent() {
        let mut keys = Keys::default();
        keys.assign(
            Shortcut::Evaluate,
            Chord::new(75, true, true, true),
            &Presets::default(),
        )
        .unwrap();
        let list = bindings(keys);
        assert_eq!(list[0].keysym, b'k' as u32);
        assert_eq!(
            list[0].modifiers,
            ModMask::M1 | ModMask::CONTROL | ModMask::SHIFT
        );
        assert_eq!(list[1].keysym, 0xff1b);
        assert_eq!(list[3].keysym, super::super::F9);
        assert_eq!(list[COMMAND].modifiers, ModMask::M1 | ModMask::SHIFT);
        assert_eq!(list[NOTE].keysym, 32);
    }

    #[test]
    fn optional_grabs_are_explicit_and_conflicts_do_not_disable_other_slots() {
        let mut book = Presets::default();
        assert_eq!(bindings(Keys::default()).len(), COUNT);
        assert_eq!(shortcut_ids(&book, false, 0, false, true, None).1, 4);
        book.commands.push(Entry {
            name: "Home".into(),
            text: "/hideout".into(),
            key: Some(6),
        });
        book.stash_wheel = true;
        let (ids, n) = shortcut_ids(&book, true, 1 << STASH, false, true, None);
        assert_eq!(&ids[..n], &[0, 2, 3, 4, NOTE, FIRST_KEY + 1]);
        let (ids, n) = shortcut_ids(&book, true, 1 << 2, true, false, None);
        assert_eq!(&ids[..n], &[0, 1, 3, 4]);
    }
}
