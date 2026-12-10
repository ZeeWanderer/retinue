use retinue_frame::frame_projection;

#[derive(Debug, PartialEq)]
struct Published {
    width: u32,
    label: String,
}

#[frame_projection(Program)]
fn frame(size: &(u32, u32), text: &String) -> Published {
    let width: u32 = size.0 / 10;
    let label: String = text.to_uppercase();
    Published {
        width,
        label: label.clone(),
    }
}

#[test]
fn projection_tracks_reads_and_stops_at_an_equal_result() {
    let mut program = Program::new((100, 80), "a".into());
    for (size, text, expected_work) in [
        ((100, 80), "a", 3),
        ((100, 80), "a", 0),
        ((100, 99), "A", 2),
        ((104, 99), "A", 1),
        ((111, 99), "A", 2),
        ((111, 99), "b", 2),
        ((90, 80), "c", 3),
    ] {
        let text = text.to_owned();
        program.set_size(size);
        program.set_text(text.clone());
        let (out, work) = program.resolve();
        assert_eq!(out, &frame(&size, &text));
        assert_eq!(work, expected_work);
    }
}
