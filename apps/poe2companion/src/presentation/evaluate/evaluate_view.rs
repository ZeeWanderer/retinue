use super::{
    item_view::item_view,
    panel::{CONTENT, MAIN, Node, RAIL},
    slots::slot,
};
use retinue_render::Key;
use retinue_ui::{authoring::*, layout::Insets, transition::Animation};
use std::time::Duration;

pub(super) const STATUS_HEIGHT: f32 = 21.0;
pub(super) const FILTER_HEIGHT: f32 = 33.0;
pub(super) const TABLE_HEADER: f32 = 32.0;
pub(super) const SECTION_GAP: f32 = 8.0;

#[derive(Default, PartialEq)]
pub(super) struct EvaluateView {
    pub scale: f32,
    pub origin: (u32, u32),
    pub rows: Vec<(usize, f32)>,
    pub viewport: [f32; 2],
    pub listings: f32,
    pub expanded: bool,
    pub inspect: bool,
    pub market: bool,
    pub waystone: bool,
    pub header: f32,
    pub profiles: bool,
    pub estimate: f32,
    pub error: f32,
    pub budget: bool,
    pub unlisted: bool,
}

impl EvaluateView {
    pub(super) fn animation(&self, previously_expanded: bool) -> Option<Animation> {
        (previously_expanded != self.expanded)
            .then(|| Animation::spring(Duration::from_millis(550)))
    }
}

#[retinue_frame::lower_body(super::lowering => direct_body)]
#[view]
impl View for EvaluateView {
    fn body(&self, _cx: &mut ViewContext<'_>) -> impl Body {
        let s = self.scale;
        let viewport = self.viewport[usize::from(self.expanded)];
        let gap = Insets {
            top: SECTION_GAP * s,
            ..Insets::default()
        };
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
                        if self.market {
                            slot(Node::Finder, CONTENT * s, self.header)
                        } else {
                            VStack(0.0) {
                                slot(Node::Header, CONTENT * s, self.header)
                                item_view(s, &self.rows[..count], viewport).named(Key::from(Node::Item))
                                if self.profiles {
                                    slot(Node::Profiles, CONTENT * s, 41.0 * s)
                                }
                            }.named(Key::from(Node::Card))
                        }
                        if self.estimate > 0.0 {
                            slot(Node::Estimate, CONTENT * s, self.estimate)
                                .padding(Insets { top: 8.0 * s, ..Insets::default() })
                        }
                        if self.error > 0.0 {
                            slot(Node::Error, CONTENT * s, self.error)
                                .padding(Insets { top: 8.0 * s, ..Insets::default() })
                        }
                        if self.inspect {
                            if self.waystone {
                                slot(Node::Waystone, CONTENT * s, 24.0 * s).padding(gap)
                            }
                            slot(Node::Wiki, CONTENT * s, 40.0 * s).padding(gap)
                        } else if !self.expanded {
                            VStack(0.0) {
                                slot(Node::Search, CONTENT * s, 40.0 * s).padding(gap)
                            }.named(Key::from(Node::SearchBranch))
                        } else {
                            VStack(0.0) {
                                slot(Node::Status, CONTENT * s, STATUS_HEIGHT * s).padding(gap)
                                if !self.market {
                                    slot(Node::ResultFilters, CONTENT * s, FILTER_HEIGHT * s).padding(gap)
                                }
                                slot(Node::Table, CONTENT * s, TABLE_HEADER * s).padding(gap)
                                slot(Node::Listings, CONTENT * s, self.listings)
                            }.named(Key::from(Node::ResultsBranch))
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
                if !self.inspect && !self.market {
                    empty().frame(Frame::new().width(RAIL * s).height(0.0))
                }
            }.alignment(VerticalAlignment::Top).offset(self.origin.0 as f32, self.origin.1 as f32)
                .named(Key::from(Node::Root))
        }
    }
}
