use pulldown_cmark::{Event, Parser, Tag, TagEnd};

#[derive(Default, Debug, PartialEq, Eq)]
pub struct Block {
    pub text: String,
    pub heading: bool,
    pub code: bool,
}

// Reference notes are inert. Keep link labels and image alt text, never fetch their destinations.
pub fn parse(markdown: &str) -> Vec<Block> {
    let mut blocks = Vec::new();
    let mut line = Block::default();
    let mut lists: Vec<Option<u64>> = Vec::new();
    let flush = |blocks: &mut Vec<Block>, line: &mut Block| {
        if !line.text.trim().is_empty() {
            blocks.push(std::mem::take(line));
        }
    };
    for event in Parser::new(markdown) {
        match event {
            Event::Start(Tag::Heading { .. }) => {
                flush(&mut blocks, &mut line);
                line.heading = true;
            }
            Event::Start(Tag::List(start)) => lists.push(start),
            Event::End(TagEnd::List(_)) => {
                lists.pop();
            }
            Event::Start(Tag::Item) => {
                flush(&mut blocks, &mut line);
                line.text = "  ".repeat(lists.len().min(8).saturating_sub(1));
                if let Some(Some(n)) = lists.last_mut() {
                    line.text.push_str(&format!("{n}. "));
                    *n = n.saturating_add(1);
                } else {
                    line.text.push_str("- ");
                }
            }
            Event::Start(Tag::CodeBlock(_)) => {
                flush(&mut blocks, &mut line);
                line.code = true;
            }
            Event::Text(text) if line.code => {
                for row in text.lines() {
                    blocks.push(Block {
                        text: row.into(),
                        code: true,
                        heading: false,
                    });
                }
            }
            Event::End(TagEnd::CodeBlock) => line = Block::default(),
            Event::Text(text) | Event::Code(text) => line.text.push_str(&text),
            Event::SoftBreak
            | Event::HardBreak
            | Event::End(TagEnd::Paragraph | TagEnd::Heading(_) | TagEnd::Item) => {
                flush(&mut blocks, &mut line)
            }
            Event::Rule => {
                flush(&mut blocks, &mut line);
                blocks.push(Block::default());
            }
            _ => {}
        }
    }
    flush(&mut blocks, &mut line);
    blocks
}

#[cfg(test)]
mod tests {
    #[test]
    fn maps_text_and_order_without_embedded_resources() {
        let rows = super::parse(
            "# Act 2\n\n3. **Find** [camp](https://example.com)\n4. ![Map](file:///tmp/map.png)\n\n```\nabc\n```",
        );
        assert!(rows[0].heading);
        assert_eq!(rows[1].text, "3. Find camp");
        assert_eq!(rows[2].text, "4. Map");
        assert!(rows[3].code);
    }
}
