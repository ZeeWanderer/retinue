use super::*;

fn put32(bytes: &mut [u8], at: usize, value: u32) {
    bytes[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

fn relative(bytes: &mut [u8], at: usize, target: usize) {
    put32(bytes, at, (target as i32 - at as i32 - 4) as u32);
}

fn emit(bytes: &mut [u8], at: usize, code: &str) {
    for (i, word) in code.split_whitespace().enumerate() {
        bytes[at + i] = u8::from_str_radix(word, 16).unwrap();
    }
}

fn fixture(code_shift: usize, data_shift: usize, fields: u32) -> Vec<u8> {
    let mut bytes = vec![0; 0x4000];
    emit(&mut bytes, 0, "4d 5a");
    put32(&mut bytes, 0x3c, 0x80);
    emit(&mut bytes, 0x80, "50 45 00 00 64 86 03 00");
    emit(&mut bytes, 0x94, "f0 00 00 00 0b 02");
    put32(&mut bytes, 0x9c, 0x1000);
    put32(&mut bytes, 0xac, 0x1000);
    put32(&mut bytes, 0xd0, 0x4000);
    put32(&mut bytes, 0xd4, 0x1000);
    for (i, flags) in [0x6000_0020, 0x4000_0040, 0xc000_0040]
        .into_iter()
        .enumerate()
    {
        let header = 0x188 + i * 40;
        let rva = (i as u32 + 1) * 0x1000;
        for (offset, value) in [(8, 0x1000), (12, rva), (16, 0x1000), (20, rva), (36, flags)] {
            put32(&mut bytes, header + offset, value);
        }
    }
    let root = 0x1100 + code_shift;
    emit(
        &mut bytes,
        root,
        "57 48 83 ec 40 48 8b f1 33 ed 48 39 2d 00 00 00 00
        0f 85 22 01 00 00 b9 48 01 00 00 e8 00 00 00 00 48 8b f8",
    );
    relative(&mut bytes, root + 13, 0x3100 + data_shift);
    let ingame = root + 0x100;
    emit(
        &mut bytes,
        ingame,
        "48 8b 8e 90 02 00 00 ba 27 05 00 00 48 81 c1 28 01 00 00
        e8 00 00 00 00 85 c0 0f 85 11 01 00 00",
    );
    put32(&mut bytes, ingame + 3, 0x290 + fields);
    let server = root + 0x200;
    emit(
        &mut bytes,
        server,
        "48 c1 e9 20 49 d3 e0 49 03 d0 48 f7 da f0 48 01 15 00 00 00 00
        4d 2b c8 49 8b c9 e8 00 00 00 00 84 db 0f 84 22 11 00 00 49 8b 87 b0 05 00 00",
    );
    put32(&mut bytes, server + 43, 0x5b0 + fields);
    let gold = root + 0x300;
    emit(
        &mut bytes,
        gold,
        "81 79 08 fb d6 a0 dd 75 11 48 8b 82 b0 01 00 00
        8b 88 d0 39 00 00 eb 09 c7 42 10 00 00 00 00",
    );
    put32(&mut bytes, gold + 12, 0x1b0 + fields);
    put32(&mut bytes, gold + 18, 0x39d0 + fields);
    bytes[gold + 31..gold + 40].fill(0xcc);
    let visibility = root + 0x400;
    emit(
        &mut bytes,
        visibility,
        "66 0f 6e c0 8b 82 68 01 00 00 0f 5b c0 c1 e8 07 f3 0f 59 c1 a8 01 74 09",
    );
    put32(&mut bytes, visibility + 6, 0x168 + fields);
    let area = root + 0x600;
    emit(
        &mut bytes,
        area,
        "83 3d 00 00 00 00 ff 75 12 48 8d 05 00 00 00 00 48 89 05 00 00 00 00
        48 8d 0d 00 00 00 00 33 c0 48 89 05 00 00 00 00 48 89 05 00 00 00 00 e8 00 00 00 00
        48 8d 0d 00 00 00 00 e8 00 00 00 00 48 8d 05 00 00 00 00 48 83 c4 28 c3",
    );
    relative(&mut bytes, area + 66, 0x3300 + data_shift);
    let social = root + 0x700;
    emit(
        &mut bytes,
        social,
        "48 8b 81 e0 27 00 00 48 8b a9 d8 27 00 00 48 89 84 24 88 00 00 00
          48 3b e8 0f 84 11 00 00 00 48 83 7d 58 07",
    );
    put32(&mut bytes, social + 3, 0x27e0 + fields);
    put32(&mut bytes, social + 10, 0x27d8 + fields);
    let party = root + 0x780;
    emit(
        &mut bytes,
        party,
        "49 8b 88 08 23 00 00 49 8b 90 00 23 00 00 48 3b d1 74 12 48 8b c2
          0f 1f 80 00 00 00 00 83 38 00 74 11 48 83 c0 50 48 3b c1 75 12",
    );
    put32(&mut bytes, party + 3, 0x2308 + fields);
    put32(&mut bytes, party + 10, 0x2300 + fields);
    let entities = root + 0x800;
    emit(&mut bytes, entities,
        "48 8b 86 f0 06 00 00 48 8b 18 48 3b d8 0f 84 11 00 00 00 66 90
         48 8b 7b 28 f6 87 8c 00 00 00 01 75 12 81 bf 88 00 00 00 00 00 00 40 73 12 f6 87 8d 00 00 00 04");
    put32(&mut bytes, entities + 3, 0x6f0 + fields);
    put32(&mut bytes, entities + 27, 0x8c + fields);
    put32(&mut bytes, entities + 36, 0x88 + fields);
    let confirm = root + 0x880;
    emit(
        &mut bytes,
        confirm,
        "48 8b 87 f0 06 00 00 48 8b 18 48 3b d8 0f 84 11 00 00 00
         0f 1f 80 00 00 00 00 48 8b 73 28 f6 86 8c 00 00 00 01 75 12 48 8b ce e8 11 00 00 00 84 c0",
    );
    put32(&mut bytes, confirm + 3, 0x6f0 + fields);
    put32(&mut bytes, confirm + 32, 0x8c + fields);
    let zone = root + 0x900;
    emit(
        &mut bytes,
        zone,
        "48 8b 88 00 00 00 00 48 8b 81 00 00 00 00 48 85 c0 74 01 80 78 14 00 75 01 80 b8 2a 01 00 00 00",
    );
    put32(&mut bytes, zone + 3, 0x290 + fields);
    put32(&mut bytes, zone + 10, 0x98 + fields);
    let hash = root + 0x940;
    emit(
        &mut bytes,
        hash,
        "48 8d 15 00 00 00 00 48 8d 4c 24 18 e8 00 00 00 00 8b 93 00 00 00 00 48 8b c8 e8 00 00 00 00",
    );
    relative(&mut bytes, hash + 3, 0x2400 + data_shift);
    for (i, u) in "Tile hash: \0".encode_utf16().enumerate() {
        let at = 0x2400 + data_shift + 2 * i;
        bytes[at..at + 2].copy_from_slice(&u.to_le_bytes());
    }
    put32(&mut bytes, hash + 19, 0x114 + fields);
    let iter = root + 0xa00;
    emit(
        &mut bytes,
        iter,
        "48 8b b1 00 00 00 00 48 8b 99 00 00 00 00 48 3b de 74 20
        48 83 7b 50 00 74 0d 80 bb 00 00 00 00 00 74 04 48 8d 53 40
        48 81 c3 00 00 00 00 48 3b de 75 e0",
    );
    put32(&mut bytes, iter + 3, 0x27e0 + fields);
    put32(&mut bytes, iter + 10, 0x27d8 + fields);
    put32(&mut bytes, iter + 28, 0x202 + fields);
    put32(&mut bytes, iter + 42, 0x210 + fields);
    bytes
}

fn current_fixture(code: usize, fields: u32) -> Vec<u8> {
    let mut bytes = fixture(code, 0, fields);
    let root = 0x1100 + code;
    for (offset, id) in [(0x100, 117), (0x160, 8001)] {
        let at = root + offset;
        emit(
            &mut bytes,
            at,
            "48 8b 8b 00 00 00 00 ba 00 00 00 00 48 81 c1 40 01 00 00
             e8 00 00 00 00 85 c0 0f 85 50 00 00 00
             48 8b 83 00 00 00 00 48 8b 88 00 00 00 00",
        );
        put32(&mut bytes, at + 3, 0x290 + fields);
        put32(&mut bytes, at + 8, id + fields);
        relative(&mut bytes, at + 20, 0x1f00);
        put32(&mut bytes, at + 35, 0x290 + fields);
        put32(&mut bytes, at + 42, 0x98 + fields);
    }
    emit(&mut bytes, root + 0x300 + 24, "c7 44 24 30 00 00 00 00");
    let party = root + 0x780;
    bytes.copy_within(party + 29..party + 43, party + 22);
    let tree = root + 0x800;
    for (offset, byte) in [(23, 0x53), (26, 0x82), (35, 0xba), (47, 0x82)] {
        bytes[tree + offset] = byte;
    }
    bytes
}

// Two visibility tests share the same instruction pattern, and two stash
// instances share a factory. Only the intersection identifies the main one.
fn panel_initializers(bytes: &mut [u8], shift: u32) {
    for (site, first, second) in [(0x1d40, 0x280, 0x270), (0x1d80, 0x880, 0x820)] {
        emit(
            bytes,
            site,
            "48 8b 81 00 00 00 00 48 8b d9 48 85 c0 74 30
            8b 80 00 00 00 00 c1 e8 0b a8 01 74 20 48 8b 81 00 00 00 00
            48 85 c0 74 0d 8b 80 00 00 00 00 c1 e8 0b a8 01",
        );
        put32(bytes, site + 3, first + shift);
        put32(bytes, site + 17, 0x168 + shift);
        put32(bytes, site + 31, second + shift);
        put32(bytes, site + 42, 0x168 + shift);
    }
    put32(bytes, 0x104, 16);
    put32(bytes, 0x120, 0x2700);
    put32(bytes, 0x124, 12 * 12);
    let function = |bytes: &mut [u8], i, start, size| {
        put32(bytes, 0x2700 + i * 12, start as u32);
        put32(bytes, 0x2704 + i * 12, (start + size) as u32);
    };
    function(bytes, 0, 0x1de0, 6 * 12);
    for (i, offset) in [0x880, 0x820, 0x8a0, 0x790, 0x6c0, 0x990]
        .into_iter()
        .enumerate()
    {
        let at = 0x1de0 + i * 12;
        emit(bytes, at, "e8 00 00 00 00 48 89 83 00 00 00 00");
        relative(bytes, at + 1, 0x1e50 + 16 * if i == 5 { 1 } else { i });
        put32(bytes, at + 8, offset + shift);
    }
    for (i, label) in [
        "Art/2DArt/UIImages/InGame/InventoryPanel/Inventory",
        "stash_control",
        "Art/2DArt/UIImages/Common/FourIconPassivePointRefundAll",
        "Art/2DArt/UIImages/InGame/CharacterPanel/CharacterPanelFrame",
        "EshopMainPage",
    ]
    .iter()
    .enumerate()
    {
        let factory = 0x1e50 + i * 16;
        let constructor = 0x1f00 + i * 32;
        let table = 0x2800 + shift as usize + i * 16;
        let data = 0x2a00 + i * 128;
        function(bytes, i + 1, factory, 6);
        emit(bytes, factory, "e8 00 00 00 00 c3");
        relative(bytes, factory + 1, constructor);
        function(bytes, i + 6, constructor, 18);
        emit(bytes, constructor, "48 8d 05 00 00 00 00 48 89 07");
        relative(bytes, constructor + 3, table);
        put32(bytes, table, factory as u32);
        let init = if i == 3 {
            emit(bytes, constructor + 10, "e8 00 00 00 00 90 90 c3");
            relative(bytes, constructor + 11, 0x1fe0);
            function(bytes, 11, 0x1fe0, 8);
            0x1fe0
        } else {
            constructor + 10
        };
        emit(bytes, init, "48 8d 15 00 00 00 00 c3");
        relative(bytes, init + 3, data);
        for (n, unit) in label.encode_utf16().enumerate() {
            let at = data + n * 2;
            bytes[at..at + 2].copy_from_slice(&unit.to_le_bytes());
        }
    }
}

#[test]
fn panel_discovery_rejects_aliases_and_unverified_types() {
    use retinue_native::compatibility::State;
    let mut bytes = fixture(0, 0, 0);
    panel_initializers(&mut bytes, 0);
    let result = |bytes: &[u8]| {
        crate::reader::compatibility(bytes)
            .0
            .into_iter()
            .find(|c| c.id == "panels")
            .unwrap()
            .state
    };
    assert_eq!(result(&bytes), State::Verified);
    let mut missing = bytes.clone();
    missing[0x2a00] = 0;
    let partial = Layout::discover(&missing).unwrap().panels.unwrap();
    assert!(!partial.slots.contains_key("inventory"));
    assert_eq!(partial.slots.len(), 4);
    assert_eq!(result(&missing), State::Failed);
    for at in [0x1d80 + 42, 0x2800 + 4 * 16 + 1, 0x2a00 + 2 * 128] {
        let mut changed = bytes.clone();
        changed[at] ^= 0x80;
        assert_eq!(result(&changed), State::Failed, "changed field at {at:x}");
    }
    put32(&mut bytes, 0x1d40 + 3, 0x880);
    put32(&mut bytes, 0x1d40 + 31, 0x990);
    let panels = Layout::discover(&bytes).unwrap().panels.unwrap();
    assert!(!panels.slots.contains_key("stash"));
    assert!(panels.slots.contains_key("inventory"));
    assert_eq!(result(&bytes), State::Failed);
}

#[test]
fn current_area_queries_survive_new_ids_fields_and_code_generation() {
    for (code, fields) in [(0, 0), (0x100, 0x38)] {
        let layout = Layout::discover(&current_fixture(code, fields)).unwrap();
        assert_eq!(layout.ingame_data_offset, 0x290 + fields);
        assert_eq!(layout.area.unwrap().zone, 0x98 + fields);
        assert_eq!(layout.gold.unwrap().value_offset, 0x39d0 + fields);
        assert_eq!(layout.social.unwrap().party_offset, 0x2300 + fields);
        assert_eq!(layout.entities.unwrap().tree_offset, 0x6f0 + fields);
    }
}

#[test]
fn area_queries_require_independent_ids_same_chain_and_town_agreement() {
    for at in [
        0x1260, 0x1263, 0x126f, 0x1274, 0x1282, 0x1283, 0x128a, 0x1a0a,
    ] {
        let mut bytes = current_fixture(0, 0);
        bytes[at] ^= 8;
        assert!(
            Layout::discover(&bytes).is_err(),
            "changed operand at {at:x}"
        );
    }
    let mut bytes = current_fixture(0, 0);
    put32(&mut bytes, 0x1268, 117);
    assert!(Layout::discover(&bytes).is_err());
    let mut bytes = current_fixture(0, 0);
    bytes[0x1c00..0x1c20].copy_from_slice(&fixture(0, 0, 8)[0x1200..0x1220]);
    assert!(
        Layout::discover(&bytes)
            .unwrap_err()
            .contains("conflicting")
    );
}

#[test]
fn discovers_relocated_code_data_and_fields() {
    for (code, data, fields) in [(0, 0, 0), (0x200, 0x180, 16)] {
        let mut bytes = fixture(code, data, fields);
        panel_initializers(&mut bytes, fields);
        let layout = Layout::discover(&bytes).unwrap();
        assert_eq!(layout.root_rva, 0x3100 + data as u64);
        let panels = layout.panels.unwrap();
        assert_eq!(panels.root_rva, 0x3300 + data as u64);
        assert_eq!(panels.flags_offset, 0x168 + fields);
        panels.check().unwrap();
        assert_eq!(panels.slots["inventory"].offset, 0x880 + fields);
        assert_eq!(panels.slots["stash"].offset, 0x820 + fields);
        assert_eq!(panels.slots["character_sheet"].vtable_rva, 0x2830 + fields);
        assert_eq!(layout.ingame_data_offset, 0x290 + fields);
        let area = layout.area.unwrap();
        assert_eq!(
            (area.zone, area.change_key),
            (0x98 + fields, 0x114 + fields)
        );
        assert_eq!(layout.local_entities_offset.unwrap(), 0x5b8 + fields);
        let gold = layout.gold.unwrap();
        assert_eq!(gold.server_offset, 0x5b0 + fields);
        assert_eq!(gold.data_offset, 0x1b0 + fields);
        assert_eq!(gold.value_offset, 0x39d0 + fields);
        let social = layout.social.unwrap();
        assert_eq!(social.server_offset, 0x5b0 + fields);
        assert_eq!(social.records_offset, 0x27d8 + fields);
        assert_eq!(social.party_offset, 0x2300 + fields);
        assert_eq!(
            (social.record_stride, social.online_offset),
            (0x210 + fields, 0x202 + fields)
        );
        let entities = layout.entities.unwrap();
        assert_eq!(entities.tree_offset, 0x6f0 + fields);
        assert_eq!(entities.id_offset, 0x88 + fields);
    }
}

#[test]
fn server_witnesses_allow_either_site_but_not_disagreement() {
    let mut bytes = fixture(0, 0, 0);
    panel_initializers(&mut bytes, 0);
    let suffix = 0x1300 + 47;
    emit(
        &mut bytes,
        suffix,
        "4c 8d 4d f0 4c 89 4d d8 48 8d 4d f0 48 89 4d e0 48 8d 55 00 48 89 55 e8 48 8b 70 50 48 8b 58 48",
    );
    bytes[0x1300] = 0;
    assert_eq!(
        Layout::discover(&bytes)
            .unwrap()
            .local_entities_offset
            .unwrap(),
        0x5b8
    );
    bytes.copy_within(0x1300 + 32..suffix + 32, 0x1c00);
    bytes[suffix] = 0;
    bytes[0x1300] = 0x48;
    put32(&mut bytes, 0x1c00 + 11, 0x620);
    assert!(
        Layout::discover(&bytes)
            .unwrap()
            .local_entities_offset
            .unwrap_err()
            .contains("conflicting")
    );
    use retinue_native::compatibility::State;
    let report = crate::reader::compatibility(&bytes);
    let state = |name: &str| {
        report
            .0
            .iter()
            .find(|check| check.id == name)
            .unwrap()
            .state
    };
    assert_eq!(state("server"), State::Failed);
    for id in ["local", "player", "social", "gold", "entities"] {
        assert_eq!(state(id), State::Blocked);
    }
    assert_eq!(state("panels"), State::Verified);
}

#[test]
fn zone_witnesses_agree_on_the_field_not_the_code_address() {
    let mut bytes = fixture(0, 0, 0);
    bytes.copy_within(0x1a00..0x1a20, 0x1c00);
    assert!(Layout::discover(&bytes).unwrap().area.is_ok());
    put32(&mut bytes, 0x1c0a, 0xa8);
    assert!(
        Layout::discover(&bytes)
            .unwrap()
            .area
            .unwrap_err()
            .contains("conflicting")
    );
    put32(&mut bytes, 0x1c03, 0x320);
    assert!(Layout::discover(&bytes).unwrap().area.is_ok());
    bytes[0x2400] = b'X';
    let layout = Layout::discover(&bytes).unwrap();
    assert!(layout.area.unwrap_err().contains("tile hash"));
    assert!(layout.local_entities_offset.is_ok());
}

#[test]
fn social_iterator_needs_its_own_back_edge_and_valid_fields() {
    for fault in 0..3 {
        let mut bytes = fixture(0, 0, 0);
        match fault {
            0 => bytes[0x1b00 + 50] = 0,
            1 => put32(&mut bytes, 0x1b00 + 28, 0x210),
            _ => put32(&mut bytes, 0x1b00 + 42, 0x211),
        }
        assert!(Layout::discover(&bytes).unwrap().social.is_err());
    }
    let mut bytes = fixture(0, 0, 0);
    bytes[0x1800] = 0;
    assert!(Layout::discover(&bytes).unwrap().social.is_ok());
}

// Give the Player getter several unrelated neighbors and a real .pdata
// boundary. The three offsets deliberately need not move by the same delta.
fn player_printer(bytes: &mut [u8], index: usize, fields: [u32; 3]) {
    put32(bytes, 0x104, 16);
    put32(bytes, 0x120, 0x2700);
    put32(bytes, 0x124, (index as u32 + 1) * 12);
    let row = 0x2700 + index * 12;
    let start = 0x1c00 + index * 0x80;
    let slot = 0x2800 + index * 0x100;
    put32(bytes, slot, 0x1e10);
    put32(bytes, slot + 8 * (index + 1), start as u32);
    put32(bytes, row, start as u32);
    emit(bytes, start, "4c 8b f1");
    let mut at = start + 3;
    for (i, (label, op)) in [
        ("Character Name: ", "49 8d 9e"),
        ("Experience: ", "41 8b 96"),
        ("Level: ", "41 0f b6 96"),
    ]
    .into_iter()
    .enumerate()
    {
        let data = 0x2c00 + i * 0x40;
        for (j, unit) in label.encode_utf16().enumerate() {
            let pos = data + j * 2;
            bytes[pos..pos + 2].copy_from_slice(&unit.to_le_bytes());
        }
        emit(bytes, at, "48 8d 15 00 00 00 00 e8 00 00 00 00");
        relative(bytes, at + 3, data);
        at += 12;
        emit(bytes, at, op);
        at += op.split_whitespace().count();
        put32(bytes, at, fields[i]);
        at += 4;
    }
    bytes[at] = 0xc3;
    put32(bytes, row + 4, at as u32 + 1);
}

#[test]
fn player_fields_follow_their_labels_and_owner() {
    let mut bytes = fixture(0, 0, 0);
    bytes[0x2200..0x2207].copy_from_slice(b"Player\0");
    emit(&mut bytes, 0x1e10, "48 8d 05 00 00 00 00 c3");
    relative(&mut bytes, 0x1e13, 0x2200);
    let discover = |bytes: &[u8]| Layout::discover(bytes).unwrap().player;
    player_printer(&mut bytes, 0, [0x198, 0x238, 0x249]);
    let p = discover(&bytes).unwrap();
    assert_eq!((p.name, p.experience, p.level), (0x198, Ok(0x238), 0x249));
    player_printer(&mut bytes, 1, [0x198, 0x238, 0x249]);
    assert!(discover(&bytes).unwrap().experience.is_ok());
    player_printer(&mut bytes, 1, [0x198, 0x218, 0x249]);
    assert!(
        discover(&bytes)
            .unwrap()
            .experience
            .unwrap_err()
            .contains("ambiguous")
    );
    bytes[0x2c40] = b'X';
    assert!(
        discover(&bytes)
            .unwrap()
            .experience
            .unwrap_err()
            .contains("not found")
    );
    player_printer(&mut bytes, 1, [0x198, 0x238, 0x24a]);
    assert!(discover(&bytes).is_err());
    // Same output labels on a different type do not identify Player.
    put32(&mut bytes, 0x2800, 0);
    put32(&mut bytes, 0x2900, 0);
    assert!(discover(&bytes).is_err());
}

#[test]
fn compatibility_checks_consumer_requirements_not_just_layout_success() {
    use retinue_native::compatibility::State;
    let mut bytes = fixture(0, 0, 0);
    let report = crate::reader::compatibility(&bytes);
    let check = |r: &retinue_native::compatibility::Checks, id: &str| {
        r.0.iter().find(|c| c.id == id).unwrap().state
    };
    assert_eq!(check(&report, "root"), State::Verified);
    assert_eq!(check(&report, "player"), State::Failed);
    assert_eq!(check(&report, "entities"), State::Blocked);
    for (i, name) in [
        "Stats",
        "Player",
        "NPC",
        "Monster",
        "Life",
        "Render",
        "ObjectMagicProperties",
        "Positioned",
    ]
    .iter()
    .enumerate()
    {
        let at = 0x1e00 + i * 16;
        let data = 0x2200 + i * 48;
        bytes[data..data + name.len()].copy_from_slice(name.as_bytes());
        bytes[data + name.len()] = 0;
        emit(&mut bytes, at, "48 8d 05 00 00 00 00 c3");
        relative(&mut bytes, at + 3, data);
    }
    player_printer(&mut bytes, 0, [0x1b0, 0x1e0, 0x20c]);
    let report = crate::reader::compatibility(&bytes);
    assert_eq!(check(&report, "player"), State::Verified);
    assert_eq!(check(&report, "experience"), State::Verified);
    assert_eq!(check(&report, "entities"), State::Verified);
    bytes[0x1e70] = 0;
    let report = crate::reader::compatibility(&bytes);
    assert_eq!(check(&report, "entities"), State::Failed);
    assert_eq!(check(&report, "player"), State::Verified);
}

#[test]
fn component_names_are_decoded_from_literal_return_getters() {
    let mut bytes = fixture(0, 0, 0);
    bytes[0x2200..0x2207].copy_from_slice(b"Player\0");
    emit(&mut bytes, 0x1e00, "48 8d 05 00 00 00 00 c3");
    relative(&mut bytes, 0x1e03, 0x2200);
    assert_eq!(
        Layout::discover(&bytes)
            .unwrap()
            .component_getters
            .get(&0x1e00)
            .unwrap(),
        "Player"
    );
    bytes[0x1e07] = 0x90;
    assert!(
        Layout::discover(&bytes)
            .unwrap()
            .component_getters
            .is_empty()
    );
}

#[test]
fn rejects_missing_ambiguous_or_invalid_bindings() {
    let mut bytes = fixture(0, 0, 0);
    bytes[0x1100] = 0;
    assert!(
        Layout::discover(&bytes)
            .unwrap_err()
            .contains("game root signature not found")
    );
    let mut bytes = fixture(0, 0, 0);
    bytes.copy_within(0x1100..0x1124, 0x1d00);
    assert!(Layout::discover(&bytes).unwrap_err().contains("ambiguous"));
    for target in [0x1100, 0x2100, 0x3101, 0x4000] {
        let mut bytes = fixture(0, 0, 0);
        relative(&mut bytes, 0x110d, target);
        assert!(Layout::discover(&bytes).is_err());
    }
}

#[test]
fn excessive_fields_are_rejected() {
    for field in [0, 1, 0x10000, u32::MAX] {
        let mut bytes = fixture(0, 0, 0);
        put32(&mut bytes, 0x1203, field);
        assert!(Layout::discover(&bytes).is_err());
    }
}

#[test]
fn unrelated_bindings_do_not_disable_state_and_player_observation() {
    let mut bytes = fixture(0, 0, 0);
    bytes[0x1300] = 0;
    bytes[0x1500] = 0;
    let layout = Layout::discover(&bytes).unwrap();
    assert_eq!(layout.root_rva, 0x3100);
    assert!(layout.gold.unwrap_err().contains("server data"));
    assert!(layout.panels.unwrap_err().contains("UI visibility"));
}

#[test]
fn social_operands_must_be_unique_and_describe_adjacent_vector_bounds() {
    for fault in 0..3 {
        let mut bytes = fixture(0, 0, 0);
        match fault {
            0 => bytes[0x1b00] = 0,
            1 => bytes.copy_within(0x1800..0x1824, 0x1c00),
            _ => put32(&mut bytes, 0x1883, 0x2310),
        }
        let layout = Layout::discover(&bytes).unwrap();
        assert!(layout.social.is_err());
        assert!(layout.gold.is_ok());
    }
}

#[test]
fn entity_bindings_require_independent_agreement() {
    for fault in 0..5 {
        let mut bytes = fixture(0, 0, 0);
        match fault {
            0 => bytes[0x1900] = 0,
            1 => bytes.copy_within(0x1900..0x1936, 0x1c00),
            2 => put32(&mut bytes, 0x1983, 0x700),
            3 => put32(&mut bytes, 0x1924, 0x90),
            _ => put32(&mut bytes, 0x19a0, 0x90),
        }
        let layout = Layout::discover(&bytes).unwrap();
        assert!(layout.entities.is_err(), "fault {fault}");
        assert!(layout.social.is_ok());
        assert!(layout.gold.is_ok());
    }
}
