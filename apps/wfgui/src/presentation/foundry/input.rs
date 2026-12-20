use super::*;
use retinue_ui::{input::Button, input::PointerPhase};

impl Foundry {
    pub fn cursor(&self) -> retinue_ui::desktop::winit::cursor::CursorIcon {
        use retinue_ui::desktop::winit::cursor::CursorIcon;
        if self.drag.is_some() || self.filter_panel.drag.is_some() {
            return CursorIcon::Default;
        }
        match self.hit(self.pointer) {
            Some(Action::Search) if self.search_rect().contains(self.pointer.0, self.pointer.1) => {
                CursorIcon::Text
            }
            Some(Action::Scroll | Action::FilterScroll) | None => CursorIcon::Default,
            Some(action) if self.filter_enabled(action) => CursorIcon::Pointer,
            _ => CursorIcon::Default,
        }
    }

    pub(super) fn hit(&self, p: (f64, f64)) -> Option<Action> {
        self.route_hit(p)
            .filter(|action| self.filter_enabled(*action))
    }
    fn route_hit(&self, p: (f64, f64)) -> Option<Action> {
        match &self.publication {
            Some(input) => input.borrow().hit(self, p),
            None => self.input_composition().hit(p),
        }
    }
    fn route_pointer(
        &self,
        p: (f64, f64),
        phase: PointerPhase,
    ) -> (Option<Action>, Option<Action>) {
        match &self.publication {
            Some(input) => input.borrow_mut().pointer(self, p, phase),
            None if phase == PointerPhase::Cancel
                || (phase == PointerPhase::Move && self.dragging_control()) =>
            {
                self.composition.borrow_mut().pointer(p, phase)
            }
            None => self.input_composition_mut().pointer(p, phase),
        }
    }
    fn dragging_control(&self) -> bool {
        self.drag.is_some()
            || self.filter_panel.drag.is_some()
            || (!self.popup_open() && self.pressed == Some(Action::Search))
    }
    pub fn pointer_move(&mut self, p: (f64, f64)) -> Damage {
        let (old, hit) = if self.dragging_control() {
            self.route_pointer(p, PointerPhase::Move);
            (None, None)
        } else {
            let old = self
                .popup_open()
                .then(|| self.route_hit(self.pointer))
                .flatten();
            let (hit, _) = self.route_pointer(p, PointerPhase::Move);
            (old, hit)
        };
        self.pointer_moved(p, old, hit)
    }
    pub(super) fn pointer_moved(
        &mut self,
        p: (f64, f64),
        old: Option<Action>,
        hit: Option<Action>,
    ) -> Damage {
        let old = old.filter(|action| self.filter_enabled(*action));
        let hit = hit.filter(|action| self.filter_enabled(*action));
        if self.component_open() {
            self.pointer = p;
            return if old != hit {
                Damage::rect(self.component_panel.popup.bounds)
            } else {
                Damage::None
            };
        }
        if self.filters_open() {
            self.pointer = p;
            if let Some(grab) = self.filter_panel.drag {
                let v = self.filter_viewport();
                let travel = v
                    .height
                    .saturating_sub(self.filter_scrollbar().height)
                    .max(1);
                let now = Instant::now();
                self.filter_panel.scroll.to(
                    ((p.1 - v.y as f64 - grab) / travel as f64) as f32
                        * self.filter_panel.scroll.maximum(),
                    false,
                    now,
                );
                return self.tick(now);
            }
            let damage = if old != hit {
                Damage::rect(self.filter_panel.popup.bounds)
            } else {
                Damage::None
            };
            let hint = (hit == Some(Action::CloseFilters)).then(|| "Close filters".to_owned());
            return damage.union(self.track_hint(hint));
        }
        let before = self.hovered_card();
        self.pointer = p;
        let after = self.hovered_card();
        let damage = if before != after {
            before
                .into_iter()
                .chain(after)
                .fold(Damage::None, |damage, i| {
                    damage.union(Damage::rect(self.screen_card(i)))
                })
        } else {
            Damage::None
        };
        if let Some(grab) = self.drag {
            let thumb = self.scrollbar();
            let travel = self.viewport.height.saturating_sub(thumb.height).max(1);
            self.scroll.to(
                ((p.1 - self.viewport.y as f64 - grab) / travel as f64) as f32
                    * self.scroll.maximum(),
                false,
                Instant::now(),
            );
            return damage.union(self.tick(Instant::now()));
        }
        if self.pressed == Some(Action::Search) {
            let r = self.search_rect();
            self.search.borrow_mut().drag((p.0 - r.x as f64) as f32);
            return Damage::rect(self.search_rect());
        }
        let hint = self.hint(p, hit);
        damage.union(self.track_hint(hint))
    }
    fn track_hint(&mut self, hint: Option<String>) -> Damage {
        if hint != self.hover {
            self.hover = hint;
            self.hover_since = Instant::now();
            let was = self.tooltip;
            self.tooltip = false;
            if was {
                return Damage::Full;
            }
        }
        Damage::None
    }
    fn hint(&self, p: (f64, f64), hit: Option<Action>) -> Option<String> {
        if let Some(action) = hit {
            return Some(match action {
                Action::Category(i) => CATEGORIES[i].into(),
                Action::Refresh => "Refresh Foundry".into(),
                Action::Filters => "Filter Foundry".into(),
                Action::Search if self.search_rect().width == 0 => "Search Foundry (Ctrl+F)".into(),
                Action::ClearSearch => "Clear search".into(),
                Action::Favorite(i) => {
                    if self.preferences.is_favorite(&self.snapshot.items[i].id) {
                        "Remove from favorites"
                    } else {
                        "Add to favorites"
                    }
                    .into()
                }
                Action::ComponentRelic(_, _) => "Show this reward in Relic Planner".into(),
                Action::Component(r, p) => {
                    let part = &self.snapshot.items[r].components[p];
                    format!(
                        "{} | {} / {}{}{}",
                        part.full_name,
                        part.owned,
                        part.required,
                        if part.blueprint_owned > 0 {
                            " | Blueprint owned"
                        } else {
                            ""
                        },
                        if part.owned_relic {
                            " | In owned relics"
                        } else {
                            ""
                        }
                    )
                }
                _ => return None,
            });
        }
        if !self.viewport.contains(p.0, p.1) {
            return None;
        }
        for index in self.visible(0) {
            let r = self.card_rect(index);
            let c = &self.snapshot.items[self.filtered[index]];
            let x = p.0 - r.x as f64;
            let y = p.1 + self.offset as f64 - r.y as f64;
            if x >= 0.0 && x < self.grid.width as f64 && y >= 0.0 && y < self.grid.height as f64 {
                return Some(format!(
                    "{}{}{}{}",
                    c.name,
                    if c.mastered { " | Mastered" } else { "" },
                    if c.is_prime {
                        if c.vaulted {
                            " | Vaulted"
                        } else {
                            " | Unvaulted"
                        }
                    } else {
                        ""
                    },
                    if c.subsumed { " | Subsumed" } else { "" }
                ));
            }
        }
        None
    }
    pub fn pointer_button(&mut self, p: (f64, f64), down: bool) -> Damage {
        if down && self.component_open() && !self.component_panel.popup.bounds.contains(p.0, p.1) {
            self.close_component();
            return Damage::Full;
        }
        if down && self.filter_panel.popup.press(p) == retinue_ui::popover::Press::Dismissed {
            self.cancel_pointer();
            self.focus = Some(Action::Filters);
            return Damage::Full;
        }
        let (hit, activated) = self.route_pointer(
            p,
            if down {
                PointerPhase::Down(Button::Primary)
            } else {
                PointerPhase::Up(Button::Primary)
            },
        );
        if down {
            let hit = hit.filter(|action| self.filter_enabled(*action));
            self.pressed = hit;
            if !self.popup_open() || hit.is_some() {
                self.focus_action(hit);
            }
            if hit == Some(Action::FilterScroll) {
                let thumb = self.filter_scrollbar();
                self.filter_panel.drag = Some(if thumb.contains(p.0, p.1) {
                    p.1 - thumb.y as f64
                } else {
                    thumb.height as f64 / 2.0
                });
                return self.pointer_move(p);
            }
            if hit == Some(Action::Search) {
                let r = self.search_rect();
                if r.contains(p.0, p.1) {
                    self.search
                        .borrow_mut()
                        .click((p.0 - r.x as f64) as f32, false);
                }
            }
            if hit == Some(Action::Scroll) {
                let thumb = self.scrollbar();
                self.drag = Some(if thumb.contains(p.0, p.1) {
                    p.1 - thumb.y as f64
                } else {
                    thumb.height as f64 / 2.0
                });
                return self.pointer_move(p);
            }
        } else {
            self.drag = None;
            self.filter_panel.drag = None;
            let pressed = self.pressed.take();
            if let Some(action) =
                activated.filter(|action| Some(*action) == pressed && self.filter_enabled(*action))
            {
                self.activate(action);
            }
        }
        Damage::Full
    }
    pub fn activate(&mut self, action: Action) {
        match action {
            Action::Search => self.focus_action(Some(Action::Search)),
            Action::Component(r, p) => {
                if !self.component_market(r, p) {
                    self.open_component(r, p);
                }
            }
            Action::ComponentRelic(r, p) => self.component_relics(r, p),
            Action::ComponentFavorite
            | Action::ComponentSearch
            | Action::ComponentMarket
            | Action::ComponentRelics => self.component_activate(action),
            Action::ClearSearch => {
                self.search.borrow_mut().set_text("", false);
                self.focus_action(Some(Action::Search));
                self.filter(true);
            }
            Action::Category(i) => self.select_category(i, Instant::now()),
            Action::Filters => self.open_filters(),
            Action::CloseFilters => self.close_filters(),
            Action::FilterChoice(filter, value) if self.filter_enabled(action) => {
                self.filters.toggle(filter, value);
                self.filter(true);
            }
            Action::ClearFilters => {
                self.filters = Filters::default();
                self.filter(true);
                self.focus_filter(Action::FilterChoice(Filter::Prime, true));
            }
            Action::Refresh => {
                self.refresh += 1;
                self.error = None;
            }
            Action::Favorite(i) => {
                if let Some(card) = self.snapshot.items.get(i) {
                    self.preferences.toggle_favorite(&card.id);
                    let anchor = self.anchor();
                    self.filter(false);
                    self.restore_anchor(anchor);
                }
            }
            _ => (),
        }
    }
    pub fn cancel_pointer(&mut self) {
        self.route_pointer(self.pointer, PointerPhase::Cancel);
        self.pointer = (-1.0, -1.0);
        self.drag = None;
        self.filter_panel.drag = None;
        self.pressed = None;
        self.hover = None;
        self.tooltip = false;
    }
    pub fn scroll_by(&mut self, input: ScrollInput) {
        if self.component_open() {
            return;
        }
        if self.filters_open() {
            self.filter_panel.scroll.apply(input);
            return;
        }
        self.scroll.apply(input);
        self.hover = None;
        self.tooltip = false;
    }
    pub fn jump(&mut self, offset: f32) {
        self.scroll.to(offset, false, Instant::now());
        self.offset = self.scroll.offset(Instant::now()).round() as u32;
    }
    pub fn key(&mut self, key: InputKey<&str>, modifiers: ModifiersState) -> bool {
        if self.component_open() {
            self.component_key(key, modifiers);
            return true;
        }
        if self.filters_open() {
            self.filter_key(key, modifiers);
            return true;
        }
        if modifiers.control_key() && key == InputKey::Character("f") {
            self.focus_action(Some(Action::Search));
            self.search.borrow_mut().key(0x61, true, false);
            return true;
        }
        if self.focus != Some(Action::Search) {
            return false;
        }
        self.input_error = None;
        if modifiers.control_key()
            && let InputKey::Character(key @ ("c" | "x" | "v")) = key
        {
            self.request_clipboard(key);
            return true;
        }
        if key == InputKey::Named(NamedKey::Escape) {
            self.focus_action(None);
            return true;
        }
        let previous = self.search.borrow().text().to_owned();
        let changed = match key {
            InputKey::Character("a") if modifiers.control_key() => {
                self.search
                    .borrow_mut()
                    .key(0x61, true, modifiers.shift_key())
            }
            InputKey::Character(text) if !modifiers.control_key() && !modifiers.alt_key() => self
                .search
                .borrow_mut()
                .insert(text, |s| s.chars().count() <= 256),
            InputKey::Named(key) => {
                let symbol = match key {
                    NamedKey::Backspace => 0xff08,
                    NamedKey::Delete => 0xffff,
                    NamedKey::ArrowLeft => 0xff51,
                    NamedKey::ArrowRight => 0xff53,
                    NamedKey::Home => 0xff50,
                    NamedKey::End => 0xff57,
                    _ => return false,
                };
                self.search
                    .borrow_mut()
                    .key(symbol, modifiers.control_key(), modifiers.shift_key())
            }
            _ => false,
        };
        if self.search.borrow().text() != previous {
            self.layout_search(Instant::now(), true);
            self.filter(true);
        }
        changed
    }
    pub fn tick(&mut self, now: Instant) -> Damage {
        let offset = self.scroll.offset(now).round() as u32;
        let mut damage = Damage::None;
        if self.filters_open() {
            let offset = self.filter_panel.scroll.offset(now).round() as u32;
            if offset != self.filter_panel.offset {
                self.filter_panel.offset = offset;
                damage = Damage::rect(self.filter_panel.popup.bounds);
            }
        }
        let categories_changed = self.category_motion.sample(now);
        if self.layout_search(now, true) || categories_changed {
            damage = damage.union(Damage::rect(Rect {
                x: 0,
                y: 0,
                width: self.size.0,
                height: self.viewport.y,
            }));
        }
        if offset != self.offset {
            self.offset = offset;
            if self.component_open() {
                self.layout_component();
                damage = Damage::Full;
            }
            damage = damage.union(Damage::rect(Rect {
                x: 0,
                y: self.viewport.y,
                width: self.size.0,
                height: self.viewport.height,
            }));
        }
        if self.focus == Some(Action::Search) && self.search.borrow_mut().tick() {
            damage = damage.union(Damage::rect(self.search_rect()));
        }
        if self.hover.is_some()
            && !self.tooltip
            && now.saturating_duration_since(self.hover_since) >= Duration::from_millis(600)
        {
            self.tooltip = true;
            damage = Damage::Full;
        }
        damage
    }
    pub fn deadline(&self) -> Option<Instant> {
        let now = Instant::now();
        [
            self.category_motion.deadline(now),
            self.search_motion.deadline(now),
            self.scroll.deadline(now),
            self.filters_open()
                .then(|| self.filter_panel.scroll.deadline(now))
                .flatten(),
            (self.focus == Some(Action::Search)).then(|| self.search.borrow().next_blink(now)),
            (self.hover.is_some() && !self.tooltip)
                .then_some(self.hover_since + Duration::from_millis(600)),
        ]
        .into_iter()
        .flatten()
        .min()
    }
}
