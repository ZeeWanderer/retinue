#[cfg(feature = "profiling")]
#[derive(Clone, Copy, Debug, Default)]
pub struct UpdateProfile {
    pub evaluation: std::time::Duration,
    pub bodies: std::time::Duration,
    pub lowering: std::time::Duration,
    pub existing_nodes_materialized: usize,
    pub removal_plans: usize,
    pub full_plans: usize,
    pub topology_visits: usize,
    pub scene: std::time::Duration,
    pub input: std::time::Duration,
}

macro_rules! timed {
    ($tree:ident, $field:ident, $expression:expr) => {{
        #[cfg(feature = "profiling")]
        let started = std::time::Instant::now();
        let result = $expression;
        #[cfg(feature = "profiling")]
        {
            $tree.profile.$field += started.elapsed();
        }
        result
    }};
}

pub(crate) use timed;
