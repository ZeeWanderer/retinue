// Match the system envelope and delimiters. Never retain the custom autoreply.
const MESSAGES: &[(&str, &str, &str)] = &[
    (
        "AFK mode is now ON. Autoreply \"",
        "\"",
        "AFK mode is now OFF.",
    ),
    (
        "AFK modu artık AÇIK. Otomatik yanıt: \"",
        "\"",
        "AFK modu artık KAPALI.",
    ),
    ("暫離模式啟動。自動回覆 「", "」", "暫離模式關閉。"),
    ("เปิดโหมด AFK แล้ว ตอบกลับอัตโนมัติ \"", "\"", "ปิดโหมด AFK แล้ว"),
    (
        "El modo Ausente está habilitado. Autorespuesta \"",
        "\"",
        "El modo Ausente está deshabilitado.",
    ),
    ("暂离模式启动。将自动回复 \"", "\"", "暂离模式关闭。"),
    (
        "Режим \"отошёл\" включён. Авто-ответ \"",
        "\".",
        "Режим \"отошёл\" выключен.",
    ),
    (
        "Modo LDT ativado. Resposta automática: \"",
        "\"",
        "Modo LDT desativado.",
    ),
    (
        "자리 비움 모드를 설정했습니다. \"",
        "\"을(를) 자동으로 답신합니다.",
        "자리 비움 모드를 해제했습니다.",
    ),
    (
        "AFKモードがONになっています。自動応答 \"",
        "\"",
        "AFKモードはOFFになっています。",
    ),
    (
        "AFK-Modus ist nun AN. Automatische Antwort: '",
        "'",
        "AFK-Modus ist nun AUS.",
    ),
    (
        "Le mode Absent (AFK) est désormais activé. Réponse automatique : «",
        "»",
        "Le mode Absent (AFK) est désactivé.",
    ),
];

pub(super) fn parse(text: &str) -> Option<bool> {
    let line = text.strip_prefix(": ")?;
    for &(prefix, suffix, off) in MESSAGES {
        if line == off {
            return Some(false);
        }
        if line
            .strip_prefix(prefix)
            .is_some_and(|body| body.ends_with(suffix))
        {
            return Some(true);
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::client_log::{Changes, Interest};

    #[test]
    fn only_system_afk_messages_are_accepted() {
        for &(start, end, off) in MESSAGES {
            assert_eq!(parse(&format!(": {start}test{end}")), Some(true));
            assert_eq!(parse(&format!(": {off}")), Some(false));
            assert_eq!(parse(&format!("@From Test: {off}")), None);
        }
        assert_eq!(parse(": AFK mode is now ON. Autoreply \""), None);
        assert_eq!(parse(": AFK mode is now OFF. More"), None);
    }

    #[test]
    fn independent_subscriptions_filter_before_dispatch() {
        let on = "2026/12/19 11:30:44 111 abc [INFO Client 300] : AFK mode is now ON. Autoreply \"hello\"";
        let offer = "2026/12/19 11:30:44 111 abc [INFO Client 300] @From A: Hi, I would like to buy your Ring in Standard";
        for afk in [true, false] {
            for offers in [true, false] {
                let mut changes = Changes::default();
                changes.observe(
                    on,
                    Interest {
                        afk,
                        offers,
                        area: false,
                    },
                );
                changes.observe(
                    offer,
                    Interest {
                        afk,
                        offers,
                        area: false,
                    },
                );
                assert_eq!(changes.afk, afk.then_some(true));
                assert_eq!(changes.offers.len(), usize::from(offers));
            }
        }
    }
}
