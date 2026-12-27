module;

#include <filesystem>
#include <functional>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.preview;
export import retinue.surface;
import retinue.compute;

export namespace retinue::preview
{
	using Sample = std::function<void(double seconds)>;

	class Sequence
	{
	public:
		Sequence(compute::Executor& executor, ui::Fonts fonts, paint::Extent size)
			: executor_(executor), fonts_(std::move(fonts)), size_(size), surface_(size)
		{
		}
		Status present(ui::ViewTree& tree, ui::Time time);
		ui::Layout const& accepted() const
		{
			return surface_.accepted();
		}
		Result<std::vector<std::uint8_t>> encode(std::optional<paint::Rect> crop = {}) const;
		Status save(std::filesystem::path const& path, std::optional<paint::Rect> crop = {}) const;

	private:
		compute::Executor& executor_;
		ui::Fonts fonts_;
		paint::Extent size_;
		ui::Surface surface_;
		std::optional<paint::Buffer> buffer_;
	};

	Result<paint::Extent> dimensions(char const* size, char const* detector);
	Status render(compute::Executor& executor, ui::ViewTree tree, ui::Fonts fonts, paint::Extent extent,
		std::filesystem::path const& output, unsigned fps = 0, unsigned seconds = 0, Sample sample = {},
		char const* encoder = nullptr);
} // namespace retinue::preview
