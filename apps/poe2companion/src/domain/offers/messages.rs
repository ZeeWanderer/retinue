use super::{Event, Location, Offer};
use regex::Regex;
use std::sync::LazyLock;

static WHISPER: LazyLock<Regex> = LazyLock::new(|| {
    Regex::new(
    r"(?i)^@(?:(?<from>from|de|von|差出人|수신|от кого|จาก|來自|来自)|to|à|an|宛先|발신|para|кому|ถึง|向) (?:<[^>]*> )*(?<player>[^:]+): *(?<text>.+)$"
).unwrap()
});

const AREA: &[(&str, &str)] = &[
    (" has joined the area.", " has left the area."),
    (" a rejoint la zone.", " a quitté la zone."),
    (" hat das Gebiet betreten.", " hat das Gebiet verlassen."),
    (" entrou na área.", " saiu da área."),
    (" se ha unido al área.", " ha abandonado el área."),
    (" присоединился.", " покинул область."),
    (" bölgeye katıldı.", " bölgeden ayrıldı."),
    (" เข้าสู่ด่าน", " ออกจากด่าน"),
    (" 進入了此區域。", " 離開了此區域。"),
    (" 进入了此区域。", " 离开了此区域。"),
    (" 님이 지역에 들어왔습니다.", " 님이 지역에서 나갔습니다."),
    ("がエリアに参加しました。", "がエリアから退場しました。"),
];

// The sender's trade-site language is independent of the recipient's game language.
// Preserve bulk quantities, names, currency spellings and decimal separators as displayed.
static TEMPLATES: LazyLock<Vec<Regex>> = LazyLock::new(|| {
    [
        "Hi, I'd like to buy your {want} for my {have} in {league}",
        "Salut, je voudrais t'acheter {want} contre {have} (ligue {league})",
        "Hi, ich möchte dein {want} für mein {have} in der {league}-Liga kaufen",
        "Olá, eu gostaria de comprar seu {want} por meu(s) {have} na {league}",
        "Здравствуйте, хочу купить у вас {want} за {have} в лиге {league}",
        "สวัสดี เราต้องการแลก {have} ของเรากับ {want} ของคุณในลีก {league}",
        "Hola, quiero comprar tu(s) {want} por mi(s) {have} en la liga {league}",
        "안녕하세요, {league} 리그의 {want}(을)를 {have}(으)로 구매하고 싶습니다",
        "こんにちは、私は{league}であなたの{want}を私の{have}で購入したいです。",
        "嗨，我想在{league}用{have}購買你的{want}",
        "Hi, I would like to buy your {item} listed for {have} in {league}",
        "Bonjour, je souhaiterais t'acheter {item} pour {have} dans la ligue {league}",
        "Hi, ich möchte '{item}' zum angebotenen Preis von {have} in der {league}-Liga kaufen",
        "Olá, eu gostaria de comprar seu {item} listado por {have} na {league}",
        "Здравствуйте, хочу купить у вас {item} за {have} в лиге {league}",
        "สวัสดี เราต้องการซื้อ {item} ที่คุณตั้งขายไว้ในราคา {have} ในลีก {league}",
        "Hola, quisiera comprar tu {item} listado por {have} en {league}",
        "안녕하세요, {have}(으)로 올려놓은 {league} 리그의 {item}(을)를 구매하고 싶습니다",
        "こんにちは、{league} リーグで {have} で売っている、あなたの {item} を購入したいです",
        "你好，我想購買 {item} 標價 {have} 在 {league}",
        "你好，我希望购买你的{item} ，标价 {have} ，在 {league}区",
        "Hi, I would like to buy your {item} in {league}",
        "Bonjour, je souhaiterais t'acheter {item} dans la ligue {league}",
        "Hi, ich möchte '{item}' in der {league}-Liga kaufen",
        "Olá, eu gostaria de comprar seu {item} na {league}",
        "Здравствуйте, хочу купить у вас {item} в лиге {league}",
        "สวัสดี เราต้องการซื้อ {item} ในลีก {league}",
        "Hola, quisiera comprar tu {item} en {league}",
        "안녕하세요, {league} 리그의 {item}(을)를 구매하고 싶습니다",
        "こんにちは、{league} リーグであなたの {item} を購入したいです",
        "你好，我想購買 {item} 在 {league}",
        "您好，我想在{league}中购买您的{item}",
    ]
    .map(|template| {
        let pattern = regex::escape(template)
            .replace(r"\{item\}", r"(?<item>.+)")
            .replace(r"\{want\}", r"(?<item>[0-9]+(?:[.,][0-9]+)? .+)")
            .replace(r"\{have\}", r"(?<price>[0-9]+(?:[.,][0-9]+)? .+)")
            .replace(r"\{league\}", r"(?<league>[^()（）]+)");
        Regex::new(&format!("^{pattern}$")).unwrap()
    })
    .into()
});

static POSITION: LazyLock<Regex> = LazyLock::new(|| {
    Regex::new(
    r#"(?P<base>.+?)(?: \(|，（)(?:stash tab|onglet de réserve|Truhenfach|aba do baú:|секция|แท็บ|pestaña de alijo|보관함 탭|スタッシュタブ|倉庫頁|市集页|仓库标签：) ?"(?P<tab>.*)"[^0-9]+(?P<x>[0-9]+)[^0-9]+(?P<y>[0-9]+)[^0-9)）]*[)）]"#
).unwrap()
});

fn player_name(name: &str) -> bool {
    !name.is_empty()
        && name.chars().count() <= 48
        && name.chars().all(|c| c.is_alphanumeric() || c == '_')
}

pub(in crate::domain) fn decode(text: &str) -> Option<Event> {
    static MARKUP: LazyLock<Regex> = LazyLock::new(|| Regex::new("<<[^>]+>>").unwrap());
    let clean = MARKUP.replace_all(text, "");
    if let Some(system) = clean.strip_prefix(": ") {
        for &(join, leave) in AREA {
            for (suffix, here) in [(join, true), (leave, false)] {
                if let Some(player) = system.strip_suffix(suffix).filter(|s| player_name(s)) {
                    return Some(Event::Presence {
                        player: player.into(),
                        here,
                    });
                }
            }
        }
        return None;
    }
    let whisper = WHISPER.captures(&clean)?;
    let player = &whisper["player"];
    if !player_name(player) {
        return None;
    }
    let mut body = whisper["text"].trim();
    if body.len() > 1536 || body.chars().any(char::is_control) {
        return None;
    }
    let incoming = whisper.name("from").is_some();
    let mut request = body;
    let mut location = None;
    if let Some(pos) = POSITION.captures(body) {
        request = pos.get(0)?.as_str();
        body = pos.name("base")?.as_str();
        let column = pos["x"].parse().ok()?;
        let row = pos["y"].parse().ok()?;
        if column == 0 || row == 0 {
            return None;
        }
        location = Some(Location {
            tab: pos["tab"].into(),
            column,
            row,
        });
    }
    let fields = TEMPLATES.iter().find_map(|r| r.captures(body))?;
    if fields["league"].trim().is_empty() || fields["item"].trim().is_empty() {
        return None;
    }
    Some(Event::Offer(Offer {
        incoming,
        outgoing_request: (!incoming).then(|| request.to_owned()),
        player: player.into(),
        league: fields["league"].trim().into(),
        item: fields["item"].trim().into(),
        price: fields.name("price").map(|v| v.as_str().trim().into()),
        location,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(text: &str) -> Option<Event> {
        let line = format!("2026/12/19 11:30:44 111 abc [INFO Client 300] {text}");
        decode(crate::domain::client_log::payload(&line)?)
    }

    #[test]
    fn messages_are_anchored_and_unrelated_chat_is_discarded() {
        let request = "@From Name: Hi, I would like to buy your Ring in Standard";
        for text in [
            "@From Someone: hi",
            "@From Name: Trade accepted.",
            "#Other: : Name has joined the area.",
            &format!("Other: {request}"),
            &format!("@From A: {request}"),
            &format!("Other: [INFO Client 12] {request}"),
            &request.replace("Name", "Name /leave"),
        ] {
            assert_eq!(parse(text), None);
        }
        assert_eq!(
            parse(request),
            Some(Event::Offer(Offer {
                incoming: true,
                outgoing_request: None,
                player: "Name".into(),
                item: "Ring".into(),
                price: None,
                league: "Standard".into(),
                location: None
            }))
        );
        assert_eq!(
            parse(": 名がエリアに参加しました。"),
            Some(Event::Presence {
                player: "名".into(),
                here: true
            })
        );
        assert_eq!(
            parse(": Name has left the area."),
            Some(Event::Presence {
                player: "Name".into(),
                here: false
            })
        );
    }

    #[test]
    fn localized_trade_with_optional_stash_and_free_text_after_position() {
        let Some(Event::Offer(o)) = parse(
            r#"@From <Guild> <<tag>>Ник: Bonjour, je souhaiterais t'acheter Anneau pour 1,5 divine dans la ligue Standard (onglet de réserve "3 div" ; 12e en partant de la gauche, 1e en partant du haut) thanks"#,
        ) else {
            panic!()
        };
        assert!(o.incoming);
        assert_eq!(
            (
                o.player.as_str(),
                o.league.as_str(),
                o.item.as_str(),
                o.price.as_deref()
            ),
            ("Ник", "Standard", "Anneau", Some("1,5 divine"))
        );
        assert_eq!(
            o.location,
            Some(Location {
                tab: "3 div".into(),
                column: 12,
                row: 1
            })
        );
    }

    #[test]
    fn outgoing_bulk_preserves_both_sides() {
        let Some(Event::Offer(o)) = parse(
            "@To Seller: Hi, I'd like to buy your 2 Divine Orb, 3 Chaos Orb for my 20 Exalted Orb in Hardcore Standard",
        ) else {
            panic!()
        };
        assert!(!o.incoming);
        assert_eq!(o.item, "2 Divine Orb, 3 Chaos Orb");
        assert_eq!(o.price.as_deref(), Some("20 Exalted Orb"));
        assert_eq!(o.league, "Hardcore Standard");
    }
}
