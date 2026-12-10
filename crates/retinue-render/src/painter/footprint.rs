//! Conservative device-space footprints for native draws, including the
//! antialias fringe. Shared by native clipping and experimental source lowering.
pub(crate) type Edges = [f64; 4];

pub(crate) fn line(a: (f64, f64), b: (f64, f64), width: f64) -> Edges {
    let pad = width / 2. + 1.;
    [
        a.0.min(b.0) - pad,
        a.1.min(b.1) - pad,
        a.0.max(b.0) + pad,
        a.1.max(b.1) + pad,
    ]
}

pub(crate) fn outline(x: f64, y: f64, w: u32, h: u32, stroke: u32) -> (f64, Option<Edges>) {
    let half = f64::from(stroke) / 2.;
    let inset = half.min(f64::from(w.min(h)) / 2.);
    // Collapsing the inset path can produce extended native joins.
    if stroke >= w.min(h) {
        return (inset, None);
    }
    let pad = half - inset + 1.;
    (
        inset,
        Some([
            x - pad,
            y - pad,
            x + f64::from(w) + pad,
            y + f64::from(h) + pad,
        ]),
    )
}

pub(crate) fn ring(x: f64, y: f64, r: f64, stroke: f64) -> Edges {
    let pad = r + stroke / 2. + 1.;
    [x - pad, y - pad, x + pad, y + pad]
}

pub(crate) fn polygon(points: impl Iterator<Item = [f64; 2]>) -> Edges {
    points.fold(
        [
            f64::INFINITY,
            f64::INFINITY,
            f64::NEG_INFINITY,
            f64::NEG_INFINITY,
        ],
        |b, p| {
            [
                b[0].min(p[0] - 1.),
                b[1].min(p[1] - 1.),
                b[2].max(p[0] + 1.),
                b[3].max(p[1] + 1.),
            ]
        },
    )
}
