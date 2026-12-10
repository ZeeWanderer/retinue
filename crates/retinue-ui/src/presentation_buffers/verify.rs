//! Full-render oracle for mapped benchmark runs, never enabled in shipping builds.

use super::*;

#[derive(Default)]
pub(super) struct Oracle {
    pub pending: Option<Vec<u8>>,
    pub tolerance: u8,
    last: Option<Vec<u8>>,
}

impl Oracle {
    pub fn check(
        &mut self,
        target: &[u8],
        size: (u32, u32),
        format: wl_shm::Format,
        damage: Option<&Region>,
    ) -> Result<(), String> {
        let Some(reference) = &self.pending else {
            return Ok(());
        };
        let mask = match format {
            wl_shm::Format::Xrgb8888 => 0x00ff_ffff,
            wl_shm::Format::Argb8888 => u32::MAX,
            _ => return Err(format!("unsupported oracle format: {format:?}")),
        };
        let value = |pixel: &[u8]| u32::from_ne_bytes(pixel.try_into().unwrap()) & mask;
        let compare = |actual: &[u8], stage| {
            if actual.len() != reference.len()
                || actual.len() != size.0 as usize * size.1 as usize * 4
            {
                return Err(format!("{stage}: size mismatch"));
            }
            if let Some(i) = actual
                .chunks_exact(4)
                .zip(reference.chunks_exact(4))
                .position(|(a, b)| {
                    let a = value(a).to_ne_bytes();
                    let b = value(b).to_ne_bytes();
                    a.iter().zip(b).any(|(a, b)| a.abs_diff(b) > self.tolerance)
                })
            {
                return Err(format!(
                    "{stage}: pixel mismatch at {},{}: {:?} vs {:?}",
                    i % size.0 as usize,
                    i / size.0 as usize,
                    &actual[i * 4..i * 4 + 4],
                    &reference[i * 4..i * 4 + 4]
                ));
            }
            Ok(())
        };
        compare(target, "SHM target")?;
        if let (Some(previous), Some(damage)) = (&self.last, damage) {
            let mut display = previous.clone();
            for r in damage.rects() {
                let r = r.intersection(retinue_render::Rect {
                    width: size.0,
                    height: size.1,
                    ..Default::default()
                });
                for y in r.y..r.y + r.height {
                    let start = (y * size.0 + r.x) as usize * 4;
                    let end = start + r.width as usize * 4;
                    display[start..end].copy_from_slice(&target[start..end]);
                }
            }
            compare(&display, "committed surface damage")?;
            self.pending = Some(display);
        } else {
            self.pending = Some(target.to_vec());
        }
        Ok(())
    }

    pub fn committed(&mut self) {
        self.last = self.pending.take();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_independent_raster_reference_cannot_hide_accumulating_stale_pixels() {
        let mut oracle = Oracle {
            tolerance: 2,
            ..Default::default()
        };
        let full = Region::from(retinue_render::Rect {
            width: 1,
            height: 1,
            ..Default::default()
        });
        let none = Region::default();
        for (value, damage, accepted) in [(0, &full, true), (2, &none, true), (4, &none, false)] {
            let rgba = vec![value, 0, 0, 255];
            oracle.pending = Some(rgba.clone());
            let result = oracle.check(&rgba, (1, 1), wl_shm::Format::Argb8888, Some(damage));
            assert_eq!(result.is_ok(), accepted);
            if accepted {
                oracle.committed();
            }
        }
    }

    #[test]
    fn damage_is_relative_to_last_commit_and_only_ignores_undefined_channels() {
        let mut oracle = Oracle {
            pending: Some(vec![0; 8]),
            ..Default::default()
        };
        oracle.committed();
        let current = [0xff00_0000_u32, 0xff09_0807]
            .into_iter()
            .flat_map(u32::to_ne_bytes)
            .collect::<Vec<_>>();
        oracle.pending = Some(current.clone());
        let changed = Region::from(retinue_render::Rect {
            x: 1,
            y: 0,
            width: 1,
            height: 1,
        });
        assert!(
            oracle
                .check(&current, (2, 1), wl_shm::Format::Xrgb8888, Some(&changed))
                .is_ok()
        );
        assert!(
            oracle
                .check(&current, (2, 1), wl_shm::Format::Argb8888, Some(&changed))
                .is_err()
        );
        assert!(
            oracle
                .check(
                    &current,
                    (2, 1),
                    wl_shm::Format::Xrgb8888,
                    Some(&Region::default())
                )
                .is_err()
        );
        assert!(
            oracle
                .check(&[0; 8], (2, 1), wl_shm::Format::Xrgb8888, None)
                .is_err()
        );
    }
}
