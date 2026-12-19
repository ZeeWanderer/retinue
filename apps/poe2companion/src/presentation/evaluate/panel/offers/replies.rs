use super::*;
use crate::domain::offers::{
    Offer,
    replies::{Group, LIMIT},
};
use crate::presentation::offers::replies::{Action as Edit, Editor};

impl PanelArtwork {
    pub(super) fn paint_replies(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        input: &Interaction,
        inbox: &Inbox,
        editor: &Editor,
        s: f32,
    ) {
        let row = |i: u32| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(4 + i * 30, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(30, s),
        };
        let button = |this: &mut Self, p: &mut Canvas, r, action, text: &str| {
            this.button(p, r, Target::Offer(Action::Replies(action)), text, input, s)
        };
        let entries = inbox.replies.entries(editor.group);
        let Some(d) = &editor.draft else {
            self.item_label(p, row(0), "Trade replies", 16. * s, ACCENT);
            for (i, (group, name)) in [
                (Group::Quick, "Quick replies"),
                (Group::Incoming, "Incoming"),
                (Group::Outgoing, "Outgoing"),
            ]
            .into_iter()
            .enumerate()
            {
                let tab = cell(row(1), i as f32 / 3., (i + 1) as f32 / 3.);
                button(self, p, tab, Edit::Tab(group), name);
                if editor.group == group {
                    frame(p, tab.inset(px(2, s)), ACCENT, u(s));
                }
            }
            for (i, text) in entries.iter().enumerate() {
                let line = row(2 + i as u32);
                let prefix = if editor.group == Group::Quick {
                    let label = cell(line, 0., 0.22);
                    self.label(p, label, Quick::ALL[i].title(), 12. * s, ACCENT, true);
                    0.22
                } else {
                    0.
                };
                button(self, p, cell(line, prefix, 1.), Edit::Edit(i), text);
            }
            let custom = editor.group != Group::Quick;
            if custom {
                let target = if editor.group == Group::Incoming {
                    "buyers"
                } else {
                    "sellers"
                };
                self.label(
                    p,
                    row(10),
                    &format!("Whisper replies to {target} ({}/{LIMIT})", entries.len()),
                    12. * s,
                    MUTED,
                    false,
                );
            }
            button(self, p, cell(row(12), 0., 0.32), Edit::Back, "Back");
            if custom && entries.len() < LIMIT {
                button(
                    self,
                    p,
                    cell(row(12), 0.52, 1.),
                    Edit::Edit(entries.len()),
                    "New reply",
                );
            }
            return;
        };

        let title = match editor.group {
            Group::Quick => Quick::ALL[d.index].title(),
            Group::Incoming => "Incoming reply",
            Group::Outgoing => "Outgoing reply",
        };
        self.item_label(p, row(0), title, 16. * s, ACCENT);
        self.text_field(
            p,
            row(1).inset(px(2, s)),
            Target::ReplyField,
            &d.text,
            "Message",
            true,
            input,
            s,
        );
        self.label(
            p,
            row(2),
            "{trader}    {itemname}    {price}    {area}    {player}",
            12. * s,
            MUTED,
            false,
        );
        let example = inbox.selected().filter(|e| {
            e.outcome.is_none()
                && match editor.group {
                    Group::Quick => e.offer.incoming || Quick::ALL[d.index] == Quick::Thanks,
                    group => group == Group::direction(e.offer.incoming),
                }
        });
        let (heading, example) = match example {
            Some(e) => (
                "Preview",
                format!(
                    "@{} {}",
                    e.offer.player,
                    inbox.context.expand(&d.text, &e.offer)
                ),
            ),
            None => ("Message", d.text.clone()),
        };
        self.label(p, row(3), heading, 12. * s, ACCENT, true);
        for (i, line) in wrap(
            &self.ui,
            &example,
            13. * s,
            rect.width.saturating_sub(px(26, s)),
        )
        .iter()
        .take(7)
        .enumerate()
        {
            self.label(
                p,
                Rect {
                    y: row(4).y + px(18 * i as u32, s),
                    height: px(18, s),
                    ..row(4)
                },
                line,
                13. * s,
                INK,
                true,
            );
        }
        if editor.group == Group::Quick {
            button(
                self,
                p,
                cell(row(9), 0., 0.48),
                Edit::Reset,
                "Restore default",
            );
        } else if d.index < entries.len() {
            if d.index > 0 {
                button(self, p, cell(row(9), 0., 0.3), Edit::Move(-1), "Move up");
            }
            if d.index + 1 < entries.len() {
                button(self, p, cell(row(9), 0.3, 0.65), Edit::Move(1), "Move down");
            }
            button(
                self,
                p,
                cell(row(9), 0.65, 1.),
                Edit::Delete,
                if editor.confirm {
                    "Confirm delete"
                } else {
                    "Delete"
                },
            );
        }
        if let Some(error) = &editor.error {
            self.label(p, row(11), error, 12. * s, ACCENT, false);
        }
        button(self, p, cell(row(12), 0., 0.48), Edit::Back, "Cancel");
        button(self, p, cell(row(12), 0.52, 1.), Edit::Save, "Save");
    }

    pub(super) fn whisper_menu<'a>(
        &self,
        input: &Interaction,
        inbox: &'a Inbox,
        rect: Rect,
        top: u32,
        bottom: u32,
        s: f32,
    ) -> Option<Whispers<'a>> {
        let Target::Offer(Action::Copy(id, Command::Reply | Command::Custom(_))) = input.hover?
        else {
            return None;
        };
        let entry = inbox.active(id)?;
        let items = inbox
            .replies
            .entries(Group::direction(entry.offer.incoming));
        if items.is_empty() {
            return None;
        }
        let trigger = self
            .hits
            .iter()
            .find(|hit| hit.target == Target::Offer(Action::Copy(id, Command::Reply)))?
            .rect;
        let above = trigger.y.saturating_sub(top);
        let below = bottom.saturating_sub(trigger.y + trigger.height);
        let n = items.len() as u32;
        let desired = px(27, s) * n;
        let height = desired.min(above.max(below));
        if height < n {
            return None;
        }
        let y = if below >= desired || below >= above {
            trigger.y + trigger.height
        } else {
            trigger.y - height
        };
        Some(Whispers {
            bounds: Rect { y, height, ..rect },
            id,
            offer: &entry.offer,
            items,
        })
    }
}

pub(super) struct Whispers<'a> {
    pub bounds: Rect,
    id: u64,
    offer: &'a Offer,
    items: &'a [String],
}

impl Whispers<'_> {
    pub fn paint(
        &self,
        art: &mut PanelArtwork,
        p: &mut Canvas,
        input: &Interaction,
        inbox: &Inbox,
        s: f32,
    ) {
        fill(p, self.bounds, PANEL);
        let y = |i: usize| self.bounds.y + self.bounds.height * i as u32 / self.items.len() as u32;
        for (i, item) in self.items.iter().enumerate() {
            let r = Rect {
                y: y(i),
                height: y(i + 1) - y(i),
                ..self.bounds
            };
            let cmd = Command::Custom(i);
            let label = if inbox.copied == Some((self.id, cmd)) {
                "Copied".into()
            } else {
                inbox.context.expand(item, self.offer)
            };
            art.button(
                p,
                r,
                Target::Offer(Action::Copy(self.id, cmd)),
                &label,
                input,
                s,
            );
        }
    }
}
