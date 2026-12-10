use super::{Layout, LayoutError, LayoutSize, Proposal, Subviews};
use crate::{Bounds, Key};
use std::collections::HashMap;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct AnchorPoint {
    pub x: f32,
    pub y: f32,
}

impl AnchorPoint {
    pub const TOP_LEADING: Self = Self { x: 0.0, y: 0.0 };
    pub const TOP_TRAILING: Self = Self { x: 1.0, y: 0.0 };
    pub const BOTTOM_LEADING: Self = Self { x: 0.0, y: 1.0 };
    pub const BOTTOM_TRAILING: Self = Self { x: 1.0, y: 1.0 };
    pub const CENTER: Self = Self { x: 0.5, y: 0.5 };
    pub const LEADING: Self = Self { x: 0.0, y: 0.5 };
    pub const TRAILING: Self = Self { x: 1.0, y: 0.5 };
    pub const TOP: Self = Self { x: 0.5, y: 0.0 };
    pub const BOTTOM: Self = Self { x: 0.5, y: 1.0 };
    fn valid(self) -> bool {
        self.x.is_finite() && self.y.is_finite()
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AnchorTarget {
    Container,
    Child(Key),
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Attachment {
    pub child: Key,
    pub target: AnchorTarget,
    pub target_point: AnchorPoint,
    pub child_point: AnchorPoint,
    pub offset: (f32, f32),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum AnchorError {
    DuplicateChild(Key),
    Cycle(Vec<Key>),
    InvalidGeometry,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Anchored {
    alignment: AnchorPoint,
    attachments: Vec<Attachment>,
    order: Vec<usize>,
}

#[derive(Default)]
pub struct AnchorCache {
    children: HashMap<Key, usize>,
    frames: Vec<Bounds>,
}

impl Anchored {
    pub fn new(alignment: AnchorPoint, attachments: Vec<Attachment>) -> Result<Self, AnchorError> {
        if !alignment.valid()
            || attachments.iter().any(|a| {
                !a.target_point.valid()
                    || !a.child_point.valid()
                    || !a.offset.0.is_finite()
                    || !a.offset.1.is_finite()
            })
        {
            return Err(AnchorError::InvalidGeometry);
        }
        let mut index = HashMap::new();
        for (i, attachment) in attachments.iter().enumerate() {
            if index.insert(attachment.child, i).is_some() {
                return Err(AnchorError::DuplicateChild(attachment.child));
            }
        }
        fn visit(
            i: usize,
            attachments: &[Attachment],
            index: &HashMap<Key, usize>,
            marks: &mut [u8],
            stack: &mut Vec<Key>,
            order: &mut Vec<usize>,
        ) -> Result<(), AnchorError> {
            if marks[i] == 2 {
                return Ok(());
            }
            if marks[i] == 1 {
                let start = stack
                    .iter()
                    .position(|key| *key == attachments[i].child)
                    .unwrap();
                let mut cycle = stack[start..].to_vec();
                cycle.push(attachments[i].child);
                return Err(AnchorError::Cycle(cycle));
            }
            marks[i] = 1;
            stack.push(attachments[i].child);
            if let AnchorTarget::Child(target) = attachments[i].target {
                if let Some(&parent) = index.get(&target) {
                    visit(parent, attachments, index, marks, stack, order)?;
                }
            }
            stack.pop();
            marks[i] = 2;
            order.push(i);
            Ok(())
        }
        let mut order = Vec::with_capacity(attachments.len());
        let mut marks = vec![0; attachments.len()];
        let mut stack = Vec::new();
        for i in 0..attachments.len() {
            visit(i, &attachments, &index, &mut marks, &mut stack, &mut order)?;
        }
        Ok(Self {
            alignment,
            attachments,
            order,
        })
    }

    pub fn attachments(&self) -> &[Attachment] {
        &self.attachments
    }

    /// Place already measured children, resolving dependencies in attachment order.
    /// The caller owns the frame storage and key lookup, not a layout tree.
    pub fn place_measured(
        &self,
        bounds: Bounds,
        frames: &mut [Bounds],
        index_of: impl Fn(Key) -> Option<usize>,
    ) -> Result<(), LayoutError> {
        for frame in frames.iter_mut() {
            frame.x = bounds.x + (bounds.width - frame.width) * self.alignment.x;
            frame.y = bounds.y + (bounds.height - frame.height) * self.alignment.y;
        }
        for &index in &self.order {
            let a = self.attachments[index];
            let Some(child) = index_of(a.child) else {
                continue;
            };
            let target = match a.target {
                AnchorTarget::Container => bounds,
                AnchorTarget::Child(key) => {
                    frames[index_of(key).ok_or(LayoutError::MissingChild(key))?]
                }
            };
            let f = &mut frames[child];
            f.x =
                target.x + target.width * a.target_point.x - f.width * a.child_point.x + a.offset.0;
            f.y = target.y + target.height * a.target_point.y - f.height * a.child_point.y
                + a.offset.1;
        }
        Ok(())
    }

    fn validate(&self, cache: &AnchorCache) -> Result<(), LayoutError> {
        for attachment in &self.attachments {
            if cache.children.contains_key(&attachment.child) {
                if let AnchorTarget::Child(target) = attachment.target {
                    if !cache.children.contains_key(&target) {
                        return Err(LayoutError::MissingChild(target));
                    }
                }
            }
        }
        Ok(())
    }
}

impl Layout for Anchored {
    type Cache = AnchorCache;

    fn update_cache(
        &self,
        cache: &mut AnchorCache,
        children: &mut Subviews<'_, '_>,
    ) -> Result<(), LayoutError> {
        cache.children.clear();
        cache
            .children
            .extend((0..children.len()).map(|index| (children.key(index).unwrap(), index)));
        cache.frames.resize(children.len(), Bounds::default());
        self.validate(cache)
    }

    fn measure(
        &self,
        proposal: Proposal,
        children: &mut Subviews<'_, '_>,
        _: &mut AnchorCache,
    ) -> Result<LayoutSize, LayoutError> {
        let mut size = LayoutSize::ZERO;
        for index in 0..children.len() {
            if self
                .attachments
                .iter()
                .any(|attachment| Some(attachment.child) == children.key(index))
            {
                continue;
            }
            let child = children.measure(index, proposal)?;
            size.width = size.width.max(child.width);
            size.height = size.height.max(child.height);
        }
        Ok(size)
    }

    fn place(
        &self,
        bounds: Bounds,
        children: &mut Subviews<'_, '_>,
        cache: &mut AnchorCache,
    ) -> Result<(), LayoutError> {
        for index in 0..children.len() {
            let size = children.measure(index, Proposal::bounded(bounds.width, bounds.height))?;
            cache.frames[index] = Bounds::new(0., 0., size.width, size.height);
        }
        self.place_measured(bounds, &mut cache.frames, |key| {
            cache.children.get(&key).copied()
        })?;
        for (index, frame) in cache.frames.iter().enumerate() {
            children.place(index, *frame)?;
        }
        Ok(())
    }
}
