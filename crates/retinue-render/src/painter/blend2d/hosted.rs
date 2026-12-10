use super::*;
use crate::work::Parallelism;

type Lane = unsafe extern "C" fn(*mut c_void, u32);
type Run = extern "C" fn(*mut c_void, u32, Lane, *mut c_void);

unsafe extern "C" {
    fn retinue_bl_painter_create_hosted(
        pixels: *mut u8,
        width: c_int,
        height: c_int,
        stride: isize,
        threads: u32,
        run: Run,
        result_out: *mut u32,
    ) -> *mut RetinueBlendPainter;
}

#[derive(Clone, Copy)]
struct Batch(*mut c_void);
// SAFETY: the fork assigns scratch/bands by logical lane, invokes one phase at a time,
// and keeps the batch alive until this callback has joined all the lane calls.
unsafe impl Send for Batch {}

impl Batch {
    fn run(self, body: Lane, lane: u32) {
        unsafe { body(self.0, lane) };
    }
}

extern "C" fn dispatch(_: *mut c_void, lanes: u32, body: Lane, data: *mut c_void) {
    let batch = Batch(data);
    if lanes == 1 {
        batch.run(body, 0);
        return;
    }
    rayon::in_place_scope(|scope| {
        for lane in 1..lanes {
            scope.spawn(move |_| batch.run(body, lane));
        }
        batch.run(body, 0);
    });
}

impl<'a> Context<'a> {
    pub(in crate::painter) fn hosted(
        pixels: &'a mut [u8],
        width: u32,
        height: u32,
        workers: &'a mut Parallelism,
    ) -> Result<Self, Error> {
        let image = image_data(
            pixels.len(),
            width as usize,
            height as usize,
            4,
            "hosted image",
        )?;
        let lanes = u32::try_from(workers.participants().get())
            .map_err(|_| Error::invalid("hosted width"))?;
        let mut result = BL_SUCCESS;
        // The token cannot leave its admitted pool task, nor can this context outlive it.
        let handle = unsafe {
            retinue_bl_painter_create_hosted(
                pixels.as_mut_ptr(),
                image.width,
                image.height,
                image.stride,
                lanes,
                dispatch,
                &mut result,
            )
        };
        Self::from_created(
            handle,
            result,
            width,
            height,
            #[cfg(feature = "issue-census")]
            pixels,
        )
    }
}
