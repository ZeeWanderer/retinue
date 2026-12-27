module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>

module retinue.wfgui.app:cache_storage_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline std::string byte_count(std::uint64_t bytes)
	{
		if (bytes < 1024) return std::to_string(bytes) + " B";
		if (bytes < (1u << 20)) return std::format("{:.1f} KiB", bytes / 1024.);
		if (bytes < (1u << 30)) return std::format("{:.1f} MiB", double(bytes) / (1u << 20));
		return std::format("{:.2f} GiB", double(bytes) / (1u << 30));
	}

	struct CacheStorage : View
	{
		double width;
		bool local;
		auto body() const
		{
			auto w = app();
			auto& row = local ? w->thumbnails() : w->storage();
			auto usage = row.value;
			auto available = !row.loading && usage && usage->files;
			auto size = row.loading ? (usage ? "Clearing..." : "Checking...") :
			            usage       ? byte_count(usage->bytes) :
			                          std::string("Unavailable");
			auto review = [w, usage]
			{
				w->review_cleanup(usage);
			};
			auto detail = usage ?
			                  std::format("{} images, {} files\n{}", usage->images, usage->files, usage->directory) :
			                  std::string{};
			return VStack({.spacing = 6, .alignment = HorizontalAlignment::leading})
			{
				HStack({.spacing = 10})
				{
					label(local ? "Thumbnails" : "Downloaded images", 15).help(detail);
					Spacer();
					label(size, 14, muted);
					if (local)
					{
						Button("Clear...", review)
							.buttonStyle(Pill{82})
							.inspectionID<"settings.clearThumbnails">()
							.disabled(!available)
							.help("Remove saved thumbnail sizes for Warframe");
					}
					else
					{
						Button("Clear...", review)
							.buttonStyle(Pill{82})
							.inspectionID<"settings.clearImages">()
							.disabled(!available)
							.help("Remove Warframe downloads, keeping images used by other games");
					}
				}
				.frame({.width = width, .height = 36});
				if (!row.error.empty())
				{
					label(std::string(row.error), 13, red).multiline().width(width);
				}
				else if (usage && usage->cleared_bytes)
				{
					label("Cleared " + byte_count(*usage->cleared_bytes), 13, green);
				}
			};
		}
	};
} // namespace retinue::wfgui::views
