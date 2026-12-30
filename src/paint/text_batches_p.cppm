module;

#include <cstddef>
#include <span>
#include <vector>

module retinue.raster:text_batches_p;
import retinue.scene;

namespace retinue::paint::detail
{
	struct TextBatch
	{
		std::span<Glyph const> glyphs;
		Color color;
	};

	// Compare and issue the same visual runs. A cluster (including ligatures)
	// stays intact even when the logical byte offsets run backwards.
	inline TextBatch next_batch(Glyphs const& run, TextInk const& ink, std::size_t first)
	{
		auto glyphs = std::span{run.glyphs}.subspan(first);
		if (ink.uniform()) return {glyphs, ink};
		auto color = ink.at(glyphs.front().cluster);
		std::size_t n = 1;
		while (n < glyphs.size() && ink.at(glyphs[n].cluster) == color) ++n;
		return {glyphs.first(n), color};
	}
} // namespace retinue::paint::detail
