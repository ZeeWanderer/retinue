module;

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <blend2d/blend2d.h>
#include <hb.h>
#include <SheenBidi/SheenBidi.h>
#include <graphemebreak.h>
#include <linebreak.h>

module retinue.media;

namespace retinue::paint
{

	Result<std::vector<std::uint32_t>> text_boundaries(std::string_view utf8, bool multiline)
	{
		if (utf8.size() > std::numeric_limits<int>::max()) return fail(Errc::invalid, "line length");
		auto const* bytes = reinterpret_cast<utf8_t const*>(utf8.data());
		for (SBUInteger i = 0; i < utf8.size();)
		{
			auto at = i;
			auto cp = SBCodepointDecodeNextFromUTF8(bytes, utf8.size(), &i);
			if (multiline && cp == '\n') continue;
			if ((cp == SBCodepointFaulty && utf8.substr(at, i - at) != "\xef\xbf\xbd") || cp == SBCodepointInvalid ||
				cp < 32 || (cp >= 127 && cp <= 159) || cp == 0x2028 || cp == 0x2029)
				return fail(Errc::invalid, "text input", unsigned(at));
		}
		std::vector<std::uint32_t> positions{0};
		if (utf8.empty()) return positions;
		std::vector<char> breaks(utf8.size());
		set_graphemebreaks_utf8(bytes, utf8.size(), nullptr, breaks.data());
		for (std::uint32_t i = 1; i < utf8.size(); ++i)
			if (breaks[i - 1] == GRAPHEMEBREAK_BREAK) positions.push_back(i);
		positions.push_back(utf8.size());
		return positions;
	}

	std::size_t Paragraph::row_at(std::uint32_t byte) const
	{
		auto it = std::ranges::upper_bound(lines, byte, {}, &TextLine::begin);
		return it == lines.begin() ? 0 : std::size_t(it - lines.begin() - 1);
	}

	TextLine const& Paragraph::line_at(double y) const
	{
		auto it = std::ranges::upper_bound(lines, y, {}, &TextLine::top);
		return it == lines.begin() ? lines.front() : *--it;
	}

	std::uint32_t TextLine::hit(double x) const
	{
		auto result = begin;
		double best = std::numeric_limits<double>::infinity();
		for (auto const& c : clusters)
		{
			if (auto d = std::abs(x - c.leading); d < best)
			{
				best = d;
				result = c.begin;
			}
			if (auto d = std::abs(x - c.trailing); d < best)
			{
				best = d;
				result = c.end;
			}
		}
		return result;
	}

	double TextLine::caret(std::uint32_t byte) const
	{
		auto i = std::ranges::upper_bound(clusters, byte, {}, &Cluster::end);
		if (i != clusters.end()) return i->leading;
		return clusters.empty() ? 0 : clusters.back().trailing;
	}

	namespace
	{

		template <auto Release, class T>
		auto own(T* p)
		{
			return std::unique_ptr<T, decltype(Release)>(p, Release);
		}

		struct Grapheme
		{
			std::uint32_t first, end;
			std::size_t face;
			hb_script_t script;
			bool can_break;
		};

		// Keep a grapheme on one face. Joiners and variation selectors shape a
		// sequence but do not require standalone glyphs in its font.
		bool requires_glyph(SBCodepoint cp)
		{
			return cp != 0x200d && cp != 0x200c && !(cp >= 0xfe00 && cp <= 0xfe0f) &&
			       !(cp >= 0xe0100 && cp <= 0xe01ef) &&
			       hb_unicode_general_category(hb_unicode_funcs_get_default(), cp) !=
			           HB_UNICODE_GENERAL_CATEGORY_FORMAT;
		}

		struct Composer
		{
			std::string_view text;
			Typography style;
			Paragraph& output;
			std::vector<BLFont> fonts;
			std::vector<Grapheme> cells;
			decltype(own<hb_buffer_destroy>(hb_buffer_create())) buffer = own<hb_buffer_destroy>(hb_buffer_create());

			void segment(
				std::uint32_t begin, std::uint32_t end, std::span<char const> breaks, std::span<char const> wrap)
			{
				SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), end};
				cells.clear();
				hb_script_t active = HB_SCRIPT_COMMON;
				for (auto first = begin; first < end;)
				{
					auto last = first + 1;
					while (last < end && breaks[last - 1] != GRAPHEMEBREAK_BREAK) ++last;
					auto pos = SBUInteger(first);
					auto next = SBCodepointSequenceGetCodepointAt(&sequence, &pos);
					auto script = hb_unicode_script(hb_unicode_funcs_get_default(), next);
					if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED) active = script;
					auto face = std::ranges::find_if(style.faces,
						[&](Face const& f)
						{
							if (requires_glyph(next) && !f.covers(next)) return false;
							for (auto at = pos; at < last;)
							{
								auto cp = SBCodepointSequenceGetCodepointAt(&sequence, &at);
								if (requires_glyph(cp) && !f.covers(cp)) return false;
							}
							return true;
						});
					if (face == style.faces.end())
					{
						for (auto at = SBUInteger(first); at < last;)
						{
							auto cp = SBCodepointSequenceGetCodepointAt(&sequence, &at);
							if (requires_glyph(cp)) output.missing.push_back(cp);
						}
						face = style.faces.begin();
					}
					cells.push_back({first, last, std::size_t(face - style.faces.begin()), active,
						!wrap.empty() && wrap[last - 1] == LINEBREAK_ALLOWBREAK});
					first = last;
				}
				auto first_script = std::ranges::find_if(cells, [](auto c) { return c.script != HB_SCRIPT_COMMON; });
				if (first_script != cells.end())
					for (auto it = cells.begin(); it != first_script; ++it) it->script = first_script->script;
			}

			Status emit(std::size_t start, std::size_t end, bool rtl, std::size_t line_start, TextLine& line)
			{
				auto const& first = cells[start];
				auto const& face = style.faces[first.face];
				auto* hb = buffer.get();
				hb_buffer_reset(hb);
				hb_buffer_set_direction(hb, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
				hb_buffer_set_script(hb, first.script);
				hb_buffer_set_language(hb, hb_language_get_default());
				hb_buffer_add_utf8(hb, text.data(), int(text.size()), first.first, cells[end - 1].end - first.first);
				hb_shape(face.shaper(), hb, nullptr, 0);
				if (!hb_buffer_allocation_successful(hb)) return fail(Errc::allocation, "glyph buffer");
				unsigned count = 0;
				auto* info = hb_buffer_get_glyph_infos(hb, &count);
				auto* offsets = hb_buffer_get_glyph_positions(hb, nullptr);
				auto& run = output.runs.emplace_back(fonts[first.face], std::vector<Glyph>{});
				run.glyphs.reserve(count);
				auto scale = style.size / hb_face_get_upem(hb_font_get_face(face.shaper()));
				auto const& m = run.font.metrics();
				double x0 = std::numeric_limits<double>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
				auto limit = end;
				auto at = start;
				for (unsigned i = 0; i < count;)
				{
					auto cluster = info[i].cluster;
					double left = line.width;
					do
					{
						auto const& pos = offsets[i];
						auto x = line.width + pos.x_offset * scale;
						auto y = line.baseline - pos.y_offset * scale;
						run.glyphs.push_back({info[i].codepoint, cluster, {x, y}});
						x0 = std::min(x0, x);
						y0 = std::min(y0, y);
						x1 = std::max(x1, x);
						y1 = std::max(y1, y);
						line.width += pos.x_advance * scale;
					} while (++i < count && info[i].cluster == cluster);

					// A ligature can consume multiple editable graphemes. Split its
					// advance only for the caret map; the original glyph is drawn once.
					if (rtl)
					{
						at = limit;
						while (at > start && cells[at - 1].first >= cluster) --at;
					}
					else
					{
						auto until = i == count ? cells[end - 1].end : info[i].cluster;
						limit = at;
						while (limit < end && cells[limit].first < until) ++limit;
					}
					for (auto j = at; j < limit; ++j)
					{
						auto edge = [&](auto boundary)
						{
							double fraction = double(boundary - at) / (limit - at);
							return std::lerp(left, line.width, rtl ? 1 - fraction : fraction);
						};
						line.clusters[j - line_start] = {cells[j].first, cells[j].end, edge(j), edge(j + 1)};
					}
					if (rtl) limit = at;
					else at = limit;
				}
				// Blend2D has already converted the font box to y-down coordinates.
				if (count)
					output.ink = output.ink.enclosing(
						{x0 + m.x_min, y0 + m.y_min, x1 - x0 + m.x_max - m.x_min, y1 - y0 + m.y_max - m.y_min});
				return {};
			}

			Status row(SBParagraphRef para, std::uint32_t offset, std::size_t start, std::size_t end)
			{
				auto first = start == end ? offset : cells[start].first;
				auto last = start == end ? first : cells[end - 1].end;
				auto& m = fonts.front().metrics();
				auto ascent = m.ascent, descent = m.descent;
				for (auto i = start; i < end; ++i)
				{
					auto const& metrics = fonts[cells[i].face].metrics();
					ascent = std::max(ascent, metrics.ascent);
					descent = std::max(descent, metrics.descent);
				}
				auto& line = output.lines.emplace_back(
					TextLine{first, last, output.height, output.height + ascent, ascent + descent + m.line_gap, 0, {}});
				output.height += line.height;
				if (first == last) return {};
				line.clusters.resize(end - start);
				auto visual = own<SBLineRelease>(SBParagraphCreateLine(para, first - offset, last - first));
				if (!visual) return fail(Errc::invalid, "bidirectional line");
				auto runs = std::span(SBLineGetRunsPtr(visual.get()), SBLineGetRunCount(visual.get()));
				for (auto run : runs)
				{
					auto index = [&](auto byte)
					{
						return std::size_t(
							std::ranges::lower_bound(cells, offset + byte, {}, &Grapheme::first) - cells.begin());
					};
					auto a = index(run.offset), b = index(run.offset + run.length);
					bool rtl = run.level & 1;
					while (a < b)
					{
						auto compatible = [&](std::size_t i, std::size_t j)
						{
							return cells[i].face == cells[j].face && cells[i].script == cells[j].script;
						};
						auto left = a, right = b;
						if (rtl)
						{
							left = b - 1;
							while (left > a && compatible(left - 1, b - 1)) --left;
							b = left;
						}
						else
						{
							right = a + 1;
							while (right < b && compatible(right, a)) ++right;
							a = right;
						}
						if (auto result = emit(left, right, rtl, start, line); !result) return result;
					}
				}
				output.width = std::max(output.width, line.width);
				return {};
			}

			Status paragraph(std::uint32_t first, std::uint32_t end)
			{
				if (first == end) return row(nullptr, first, 0, 0);
				SBCodepointSequence sequence{SBStringEncodingUTF8, text.data() + first, end - first};
				auto algorithm = own<SBAlgorithmRelease>(SBAlgorithmCreate(&sequence));
				if (!algorithm) return fail(Errc::allocation, "bidirectional input");
				auto para = own<SBParagraphRelease>(
					SBAlgorithmCreateParagraph(algorithm.get(), 0, end - first, SBLevelDefaultLTR));
				if (!para) return fail(Errc::allocation, "bidirectional paragraph");

				auto initial = output.runs.size();
				auto old_width = output.width;
				auto ink = output.ink;
				if (auto result = row(para.get(), first, 0, cells.size()); !result) return result;
				if (output.lines.back().width <= style.wrap || cells.size() == 1) return {};

				// Use shaped advances to choose line boundaries, then resolve visual
				// order and contextual forms for the actual lines.
				auto measured = std::move(output.lines.back());
				output.lines.pop_back();
				output.width = old_width;
				output.height = measured.top;
				output.ink = ink;
				output.runs.resize(initial);
				for (std::size_t a = 0; a < cells.size();)
				{
					std::size_t b = a, opportunity = a;
					double width = 0;
					while (b < cells.size())
					{
						auto c = measured.clusters[b];
						width += std::abs(c.trailing - c.leading);
						if (width > style.wrap && b != a) break;
						if (cells[b++].can_break) opportunity = b;
					}
					if (b < cells.size() && opportunity != a) b = opportunity;
					if (auto result = row(para.get(), first, a, b); !result) return result;
					a = b;
				}
				return {};
			}
		};

	} // namespace

	Result<Text> shape(std::string_view text, Typography style)
	{
		if (style.faces.empty() || !(style.size > 0 && std::isfinite(style.size)) || !(style.wrap > 0) ||
			!(style.line_alignment >= 0 && style.line_alignment <= 1) || text.size() > std::numeric_limits<int>::max())
			return fail(Errc::invalid, "typography");
		auto output = std::make_shared<Paragraph>();
		Composer compose{text, style, *output, {}, {}};
		for (auto const& face : style.faces)
		{
			auto result = compose.fonts.emplace_back().create_from_face(face.native(), float(style.size));
			if (result != BL_SUCCESS) return fail(Errc::font, "scaled font", unsigned(result));
		}
		auto bytes = reinterpret_cast<utf8_t const*>(text.data());
		std::vector<char> breaks(text.size()), wrap(text.size());
		if (bytes && !text.empty())
		{
			set_graphemebreaks_utf8(bytes, text.size(), nullptr, breaks.data());
			set_linebreaks_utf8(bytes, text.size(), nullptr, wrap.data());
		}
		std::uint32_t start = 0;
		for (std::uint32_t i = 0; i <= text.size(); ++i)
		{
			if (i < text.size() && wrap[i] != LINEBREAK_MUSTBREAK) continue;
			auto end = i;
			if (i < text.size())
			{
				while (end > start && breaks[end - 1] != GRAPHEMEBREAK_BREAK) --end;
			}
			compose.segment(start, end, breaks, wrap);
			auto status = compose.paragraph(start, end);
			if (!status) return std::unexpected(status.error());
			start = i + 1;
		}
		// Align final visual lines, not the preliminary unwrapped shaping pass.
		// Runs are in visual order within a line; cluster offsets are UTF-8 bytes.
		if (style.line_alignment && output->lines.size() > 1)
		{
			auto run = output->runs.begin();
			double maximum = 0;
			for (auto& line : output->lines)
			{
				auto dx = (output->width - line.width) * style.line_alignment;
				maximum = std::max(maximum, dx);
				for (auto& cluster : line.clusters)
				{
					cluster.leading += dx;
					cluster.trailing += dx;
				}
				while (run != output->runs.end() && (run->glyphs.empty() || run->glyphs.front().cluster < line.end))
				{
					for (auto& glyph : run->glyphs) glyph.position.x += dx;
					++run;
				}
			}
			if (!output->ink.empty()) output->ink.width += maximum;
		}
		return output;
	}

} // namespace retinue::paint
