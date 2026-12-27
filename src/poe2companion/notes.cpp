module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <md4c.h>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

module retinue.poe2.companion.presentation;
import retinue.files;

namespace retinue::poe2::companion
{
	namespace
	{
		using Kind = NoteBlock::Kind;

		// Render text only: link destinations, embedded images and raw HTML are inert.
		struct Markdown
		{
			std::vector<NoteBlock> blocks;
			NoteBlock line{};
			std::vector<std::optional<unsigned>> lists;
			bool code{};

			void flush()
			{
				if (!line.text.empty()) blocks.push_back(std::move(line));
				line = {code ? Kind::code : Kind::text, {}};
			}

			void begin(MD_BLOCKTYPE type, void* detail)
			{
				switch (type)
				{
				case MD_BLOCK_H:
					flush();
					line.kind = Kind::heading;
					break;
				case MD_BLOCK_UL: lists.emplace_back(); break;
				case MD_BLOCK_OL: lists.emplace_back(static_cast<MD_BLOCK_OL_DETAIL*>(detail)->start); break;
				case MD_BLOCK_LI:
					flush();
					if (!lists.empty())
					{
						line.text.assign(std::min<std::size_t>(lists.size() - 1, 7) * 2, ' ');
						auto& n = lists.back();
						line.text += n ? std::to_string((*n)++) + ". " : "- ";
					}
					break;
				case MD_BLOCK_CODE:
					flush();
					code = true;
					line.kind = Kind::code;
					break;
				case MD_BLOCK_HR:
					flush();
					blocks.push_back({Kind::rule, {}});
					break;
				default: break;
				}
			}

			void end(MD_BLOCKTYPE type)
			{
				switch (type)
				{
				case MD_BLOCK_UL:
				case MD_BLOCK_OL: lists.pop_back(); break;
				case MD_BLOCK_CODE: code = false; [[fallthrough]];
				case MD_BLOCK_LI:
				case MD_BLOCK_H:
				case MD_BLOCK_P:
				case MD_BLOCK_DOC: flush(); break;
				default: break;
				}
			}

			void append(MD_TEXTTYPE type, std::string_view value)
			{
				if (type == MD_TEXT_HTML) return;
				if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) return flush();
				while (!value.empty())
				{
					auto n = value.find('\n');
					line.text += value.substr(0, n);
					if (n == value.npos) break;
					flush();
					value.remove_prefix(n + 1);
				}
			}

			bool parse(std::string const& source)
			{
				MD_PARSER parser{};
				parser.enter_block = [](MD_BLOCKTYPE t, void* d, void* p)
				{
					static_cast<Markdown*>(p)->begin(t, d);
					return 0;
				};
				parser.leave_block = [](MD_BLOCKTYPE t, void*, void* p)
				{
					static_cast<Markdown*>(p)->end(t);
					return 0;
				};
				parser.enter_span = parser.leave_span = [](MD_SPANTYPE, void*, void*)
				{
					return 0;
				};
				parser.text = [](MD_TEXTTYPE t, MD_CHAR const* s, MD_SIZE size, void* p)
				{
					static_cast<Markdown*>(p)->append(t, {s, size});
					return 0;
				};
				return md_parse(source.data(), source.size(), &parser, this) == 0;
			}
		};

		bool local(Note const& n)
		{
			return n.lines.size() == 1 && n.lines.front().starts_with('/') && !n.lines.front().contains('\0');
		}
		Result<std::string> read_picture(std::string const& path)
		{
			constexpr std::size_t limit = 16 * 1024 * 1024;
			session::Fd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
			struct stat info{};
			if (fd.get() < 0 || ::fstat(fd.get(), &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
				std::uint64_t(info.st_size) > limit)
				return fail(Errc::invalid, "Choose a local image up to 16 MiB");
			return files::read(fd.get(), limit);
		}
	} // namespace

	std::string document(Note const& note)
	{
		std::string result;
		for (unsigned i = 0; i < note.lines.size(); ++i)
		{
			if (i) result += '\n';
			result += note.lines[i];
		}
		return result;
	}

	void Model::set_page(NotePage page)
	{
		primary.reset_fields();
		++generation;
		utility_focus.set(0);
		primary.rows.jump(0, 0);
		confirm = 0;
		content = {};
		content.page = page;
		if (!editing || page == NotePage::edit) return;
		if (editing->image)
		{
			if (!local(*editing)) content.error = "Enter an absolute path to a local image";
		}
		else
		{
			Markdown parser;
			if (parser.parse(document(*editing))) content.blocks = std::move(parser.blocks);
			else content.error = "Could not read Markdown";
		}
	}

	void Model::close_note()
	{
		active = 0;
		editing.reset();
		set_page(NotePage::edit);
	}

	void Model::back_note()
	{
		if (pending_notes) return;
		if (content.page == NotePage::preview) return set_page(NotePage::edit);
		if (content.page == NotePage::edit && active) return read_note(active - 1);
		close_note();
	}

	void Model::read_note(unsigned index)
	{
		if (index >= files.notes.size()) return;
		editing = files.notes[index];
		active = index + 1;
		set_page(NotePage::read);
	}

	void Model::edit_note(unsigned n)
	{
		if (!can_edit()) return;
		auto& notes = files.notes;
		if (!n) editing.emplace().lines.emplace_back();
		else if (n && n <= notes.size()) editing = notes[n - 1];
		else
		{
			status = "Note unavailable";
			return;
		}
		active = n;
		set_page(NotePage::edit);
	}

	void Model::update_note(NoteEdit operation)
	{
		if (!can_edit() || !editing || active > files.notes.size()) return;
		if (operation == NoteEdit::edit) return set_page(NotePage::edit);
		if (operation == NoteEdit::remove)
		{
			if (!active) return;
			if (confirm != active)
			{
				confirm = active;
				status = "Press Delete again to remove this note";
				return;
			}
			pending_notes.emplace(files.notes, std::nullopt);
			pending_notes->entries.erase(pending_notes->entries.begin() + active - 1);
			confirm = 0;
			return write(Document::notes);
		}
		auto& note = *editing;
		if (primary.fields.contains(note_title)) note.title = text(note_title);
		if (primary.fields.contains(note_icon)) note.icon = text(note_icon);
		if (primary.fields.contains(note_text))
		{
			std::string_view body = primary.fields.at(note_text)();
			std::vector<std::string> lines;
			std::size_t bytes = 0;
			for (;;)
			{
				auto n = body.find('\n');
				auto line = body.substr(0, n);
				bytes += line.size();
				if (line.size() > Note::max_line_bytes || lines.size() == Note::max_lines ||
					bytes > Note::max_text_bytes)
				{
					status = "Note too long";
					return;
				}
				lines.emplace_back(line);
				if (n == body.npos) break;
				body.remove_prefix(n + 1);
			}
			note.lines = std::move(lines);
		}
		if (operation == NoteEdit::kind)
		{
			if (!note.image && note.lines.size() != 1)
			{
				status = "Use one line for the image path";
				return;
			}
			note.image = !note.image;
			return set_page(NotePage::edit);
		}
		if (note.image && !local(note))
		{
			status = "Enter an absolute path to a local image";
			return;
		}
		if (operation == NoteEdit::preview) return set_page(NotePage::preview);
		if (auto error = note.problem(); !error.empty())
		{
			status = std::move(error);
			return;
		}
		auto index = active ? active - 1 : unsigned(files.notes.size());
		pending_notes.emplace(files.notes, index);
		if (active) pending_notes->entries[index] = note;
		else pending_notes->entries.push_back(note);
		write(Document::notes);
	}

	bool Panels::load_notes(Model& m, compute::Executor& pool)
	{
		if (m.primary.panel != Panel::notebook || m.editing)
		{
			// A reader or draft owns the rows it opened, including their save precondition.
			m.reload_notes = false;
			notebook_.reset();
			return false;
		}
		if (m.reload_notes) notebook_.reset();
		// Saves publish a complete Workspace. Accept the read after any such publication.
		if (m.saving || m.pending_notes) return false;
		if (std::exchange(m.reload_notes, false))
		{
			compute::Graph graph;
			auto read = graph.blocking([path = m.files.notes_path](std::stop_token) { return Notebook::read(path); });
			auto ok = notebook_.start(pool, std::move(graph), read);
			if (ok) return false;
			m.files.accept_notes(std::unexpected(ok.error()));
		}
		else
		{
			auto result = notebook_.take();
			if (!result) return false;
			m.files.accept_notes(std::move(*result));
		}
		++m.generation;
		return true;
	}

	bool Panels::load_picture(Model& m, compute::Executor& pool)
	{
		if (image_owner_ != m.generation) image_.reset();
		if (!m.editing || !m.editing->image || m.content.page == NotePage::edit || m.content.image ||
			!m.content.error.empty())
			return false;
		if (auto result = image_.take())
		{
			if (*result) m.content.image.emplace(std::move(**result));
			else m.content.error = result->error().operation;
			return true;
		}
		if (image_.busy()) return false;
		image_owner_ = m.generation;
		compute::Graph graph;
		auto bytes = graph.blocking([path = m.editing->lines.front()](std::stop_token) { return read_picture(path); });
		auto picture = graph.produce(
			[](compute::Team&, std::string const& data) -> Result<paint::Image>
			{
				auto decoded = paint::Image::decode(std::as_bytes(std::span(data)), 16 * 1024 * 1024, 8192);
				if (!decoded)
					return fail(Errc::decode, "Expected an image within 8192 pixels per side and 16 megapixels");
				return decoded;
			},
			bytes);
		if (auto ok = image_.start(pool, std::move(graph), picture); !ok)
		{
			m.content.error = ok.error().operation;
			return true;
		}
		return false;
	}
} // namespace retinue::poe2::companion
