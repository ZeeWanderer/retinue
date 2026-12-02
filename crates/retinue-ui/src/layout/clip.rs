use super::values::LayoutValueKey;

#[derive(Clone, Copy, Debug, PartialEq)]
pub(crate) enum Axis {
    Vertical,
    Horizontal,
}
pub(crate) struct ClipAxis;
impl LayoutValueKey for ClipAxis {
    type Value = Option<Axis>;
    fn default_value() -> Self::Value {
        None
    }
}
