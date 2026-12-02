use super::{
    item_view::item_view,
    panel::{CONTENT, MAIN, Node, RAIL},
    slots::slot,
};
use retinue_render::Key;
use retinue_ui::{
    authoring::*,
    layout::Insets,
    state::{State, with_animation},
    transition::Animation,
};
use std::time::Duration;

const SEARCH: &[(Node, f32)] = &[(Node::Search, 40.0)];
const RESULTS: &[(Node, f32)] = &[
    (Node::Status, 21.0),
    (Node::ResultFilters, 33.0),
    (Node::Table, 32.0),
    (Node::Listings, 268.0),
];

fn trade_sections(sections: &'static [(Node, f32)], s: f32) -> impl Body {
    ui! { VStack(0.0) {
        ForEach(sections.iter().copied(), |(node,_)|Key::from(*node)) { |(node,height)|
            slot(node,CONTENT*s,height*s).padding(Insets {top: if node==Node::Listings {0.0} else {8.0*s},..Insets::default()})
        }
    } }
}

#[derive(Default, PartialEq)]
pub(super) struct EvaluateView {
    pub scale: f32,
    pub origin: (u32, u32),
    pub rows: Vec<(usize, f32)>,
    pub viewport: [f32; 2],
    pub expanded: bool,
    pub header: f32,
    pub estimate: f32,
    pub error: f32,
    pub budget: bool,
    pub unlisted: bool,
}

impl EvaluateView {
    pub(super) fn publish(self, state: &State<Self>) {
        if state.read().expanded != self.expanded {
            let animation = Animation::spring(Duration::from_millis(550));
            with_animation(animation, || state.set(self));
        } else {
            state.set(self);
        }
    }
}

#[view]
impl View for EvaluateView {
    fn body(&self, _cx: &mut ViewContext<'_>) -> impl Body {
        let s = self.scale;
        let viewport = self.viewport[usize::from(self.expanded)];
        let mut used = 0.0;
        let count = self
            .rows
            .iter()
            .take_while(|(_, h)| {
                used += h;
                used <= viewport - 6.0 * s
            })
            .count();
        ui! {
            HStack(0.0) {
                VStack(0.0) {
                    slot(Node::Bar, MAIN * s, 28.0 * s)
                    VStack(0.0) {
                        VStack(0.0) {
                            slot(Node::Header, CONTENT * s, self.header)
                            item_view(s, &self.rows[..count], viewport).named(Key::from(Node::Item))
                            slot(Node::Profiles, CONTENT * s, 41.0 * s)
                        }.named(Key::from(Node::Card))
                        if self.estimate > 0.0 {
                            slot(Node::Estimate, CONTENT * s, self.estimate)
                                .padding(Insets { top: 8.0 * s, ..Insets::default() })
                        }
                        if self.error > 0.0 {
                            slot(Node::Error, CONTENT * s, self.error)
                                .padding(Insets { top: 8.0 * s, ..Insets::default() })
                        }
                        if !self.expanded {
                            trade_sections(SEARCH,s).named(Key::from(Node::SearchBranch))
                        } else {
                            trade_sections(RESULTS,s).named(Key::from(Node::ResultsBranch))
                        }
                        if self.budget {
                            slot(Node::RateBudget, CONTENT * s, 3.0 * s)
                                .padding(Insets { top: 8.0 * s, ..Insets::default() })
                        }
                        if self.unlisted {
                            slot(Node::Footer, CONTENT * s, 40.0 * s)
                        }
                    }.alignment(HorizontalAlignment::Leading).padding(12.0 * s).named(Key::from(Node::Content))
                }.alignment(HorizontalAlignment::Leading).named(Key::from(Node::Main))
                empty().frame(Frame::new().width(RAIL * s).height(0.0))
            }.alignment(VerticalAlignment::Top).offset(self.origin.0 as f32, self.origin.1 as f32)
                .named(Key::from(Node::Root))
        }
    }
}
