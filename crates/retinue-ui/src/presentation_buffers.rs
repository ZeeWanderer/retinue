//! Wayland presentation storage with disjoint read-only source and writable target leases.

mod lease;
pub mod mapped;
#[cfg(feature = "desktop")]
pub mod readiness;
pub mod render;
#[cfg(feature = "benchmark")]
mod verify;
pub use lease::Lease;

use retinue_render::damage::Region;
use smithay_client_toolkit::shm::{
    Shm,
    slot::{Buffer, SlotPool},
};
use std::sync::{Arc, Mutex};
use wayland_client::{
    Proxy,
    protocol::{wl_shm, wl_surface},
};

/// Convert logical surface dimensions and output scale to bounded physical pixels.
pub fn buffer_size(size: (u32, u32), scale: u32) -> Result<(u32, u32), &'static str> {
    let width = size.0.checked_mul(scale).ok_or("surface width overflow")?;
    let height = size.1.checked_mul(scale).ok_or("surface height overflow")?;
    let pixels = u64::from(width) * u64::from(height);
    if pixels == 0 || pixels > 40_000_000 {
        return Err("unsupported presentation size");
    }
    Ok((width, height))
}

struct Slot {
    buffer: Buffer,
    pool: SlotPool,
    serial: Option<u64>,
}

pub struct Buffers {
    slots: Vec<Option<Slot>>,
    latest: Option<usize>,
    serial: u64,
    geometry: Option<((u32, u32), wl_shm::Format)>,
    returned: Arc<Mutex<Vec<(usize, Slot)>>>,
    allocated: usize,
    #[cfg(feature = "benchmark")]
    oracle: verify::Oracle,
}

impl Default for Buffers {
    fn default() -> Self {
        Self {
            slots: Vec::new(),
            latest: None,
            serial: 0,
            geometry: None,
            returned: Arc::default(),
            allocated: 0,
            #[cfg(feature = "benchmark")]
            oracle: Default::default(),
        }
    }
}

pub struct Pixels<'a> {
    pub age: u8,
    pub target: &'a mut [u8],
    pub source: Option<(usize, &'a [u8])>,
}

impl Buffers {
    #[cfg(feature = "benchmark")]
    pub(crate) fn reference(&mut self, image: Vec<u8>, tolerance: u8) {
        self.oracle.tolerance = tolerance;
        self.oracle.pending = Some(image);
    }

    #[cfg(feature = "benchmark")]
    pub(crate) fn latest_writable(
        &mut self,
        size: (u32, u32),
        format: wl_shm::Format,
    ) -> Option<usize> {
        self.collect();
        if self.geometry != Some((size, format)) {
            return None;
        }
        self.latest.filter(|i| {
            self.slots[*i]
                .as_ref()
                .is_some_and(|s| !s.buffer.slot().has_active_buffers())
        })
    }
    pub fn len(&self) -> usize {
        self.slots.len()
    }
    pub fn is_empty(&self) -> bool {
        self.slots.is_empty()
    }
    /// Mapped pool capacity, not resident memory.
    pub fn allocated_bytes(&self) -> usize {
        self.allocated
    }
    pub fn clear(&mut self) {
        *self = Self::default();
    }
    pub fn drawable(&self) -> bool {
        self.slots.len() < 3
            || !self.returned.lock().unwrap().is_empty()
            || self
                .slots
                .iter()
                .flatten()
                .any(|s| !s.buffer.slot().has_active_buffers())
    }
    pub fn buffer(&self, index: usize) -> &Buffer {
        &self.slots[index]
            .as_ref()
            .expect("presentation slot is leased")
            .buffer
    }
    pub fn acquire(
        &mut self,
        shm: &Shm,
        size: (u32, u32),
        format: wl_shm::Format,
        preserve_source: bool,
    ) -> Result<Option<usize>, String> {
        self.collect();
        if self
            .geometry
            .is_some_and(|geometry| geometry != (size, format))
        {
            return Err("presentation geometry changed without resetting history".into());
        }
        let mut fallback = None;
        for (index, slot) in self.slots.iter().enumerate() {
            let Some(slot) = slot else { continue };
            if slot.buffer.slot().has_active_buffers() {
                continue;
            }
            if !preserve_source || Some(index) != self.latest {
                return Ok(Some(index));
            }
            fallback = Some(index);
        }
        if self.slots.len() < 3 {
            let (width, height) = buffer_size(size, 1)?;
            let stride = width as i32 * 4;
            let len = stride as usize * height as usize;
            // SCTK rounds slots to 64 bytes; missing that padding doubles its pool.
            let mut pool =
                SlotPool::new(len.next_multiple_of(64), shm).map_err(|e| e.to_string())?;
            let (buffer, _) = pool
                .create_buffer(width as i32, height as i32, stride, format)
                .map_err(|e| e.to_string())?;
            self.allocated += pool.len();
            self.slots.push(Some(Slot {
                buffer,
                pool,
                serial: None,
            }));
            self.geometry = Some((size, format));
            return Ok(Some(self.slots.len() - 1));
        }
        Ok(fallback)
    }

    pub fn pixels(&mut self, index: usize) -> Option<Pixels<'_>> {
        self.collect();
        let age = self.slots[index]
            .as_ref()?
            .serial
            .and_then(|last| self.serial.checked_sub(last)?.checked_add(1))
            .and_then(|age| u8::try_from(age).ok())
            .unwrap_or(0);
        let previous = self
            .latest
            .filter(|from| *from != index && self.slots[*from].is_some());
        let (target, source) = if let Some(from) = previous {
            let (target, source) = if index < from {
                let (left, right) = self.slots.split_at_mut(from);
                (&mut left[index], &mut right[0])
            } else {
                let (left, right) = self.slots.split_at_mut(index);
                (&mut right[0], &mut left[from])
            };
            let source = source.as_mut()?;
            let length = source.buffer.height() as usize * source.buffer.stride() as usize;
            // The compositor only reads this slot. Its pool cannot resize during this lease.
            let pixels = &source.pool.raw_data_mut(&source.buffer.slot())[..length];
            (target, Some((from, pixels)))
        } else {
            (&mut self.slots[index], None)
        };
        Some(Pixels {
            age,
            target: {
                let target = target.as_mut()?;
                target.buffer.canvas(&mut target.pool)?
            },
            source,
        })
    }

    /// Queue attachment, physical damage and host state in one native commit.
    /// The host still owns flushing and commits its renderer submission on success.
    pub fn present(
        &mut self,
        index: usize,
        surface: &wl_surface::WlSurface,
        damage: &Region,
        before_commit: impl FnOnce(),
    ) -> Result<(), String> {
        #[cfg(feature = "benchmark")]
        if self.oracle.pending.is_some() {
            let (size, format) = self.geometry.ok_or("missing target geometry")?;
            let slot = self.slots[index]
                .as_mut()
                .ok_or("leased target at commit")?;
            let target = slot
                .buffer
                .canvas(&mut slot.pool)
                .ok_or("busy target at commit")?;
            self.oracle.check(
                target,
                size,
                format,
                (surface.version() >= 4).then_some(damage),
            )?;
        }
        self.buffer(index)
            .attach_to(surface)
            .map_err(|e| e.to_string())?;
        if surface.version() < 4 {
            surface.damage(0, 0, i32::MAX, i32::MAX);
        } else {
            for rect in damage.rects() {
                surface.damage_buffer(
                    rect.x as i32,
                    rect.y as i32,
                    rect.width as i32,
                    rect.height as i32,
                );
            }
        }
        before_commit();
        surface.commit();
        #[cfg(feature = "benchmark")]
        self.oracle.committed();
        self.submitted(index);
        Ok(())
    }

    pub fn submitted(&mut self, index: usize) {
        if self.serial == u64::MAX {
            self.serial = 0;
            for slot in self.slots.iter_mut().flatten() {
                slot.serial = None;
            }
        }
        self.serial += 1;
        self.slots[index]
            .as_mut()
            .expect("presentation slot is leased")
            .serial = Some(self.serial);
        self.latest = Some(index);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn physical_size_checks_scale_overflow_and_allocation_bounds() {
        assert_eq!(buffer_size((1920, 1080), 2), Ok((3840, 2160)));
        assert_eq!(buffer_size((40_000_000, 1), 1), Ok((40_000_000, 1)));
        for (size, scale) in [
            ((0, 1080), 1),
            ((1920, 0), 1),
            ((1920, 1080), 0),
            ((u32::MAX, 1080), 2),
            ((1920, u32::MAX), 2),
            ((8000, 8000), 1),
            ((40_000_001, 1), 1),
        ] {
            assert!(buffer_size(size, scale).is_err());
        }
    }
}
