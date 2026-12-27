module;

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>

export module retinue.pictures;
export import retinue.surface;
export import retinue.loop;
export import retinue.protocol.common;
import retinue.compute;

export namespace retinue::session
{
	using IconCatalog = std::map<std::string, paint::Asset, std::less<>>;
	[[nodiscard]] Result<IconCatalog> load_icons(std::filesystem::path const& root, std::filesystem::path const& index);

	using Picture = std::shared_ptr<paint::Image const>;
	using PictureSlot = ui::Observable<Picture>;

	struct PictureRequest
	{
		std::string digest, path;
		std::uint64_t size;
		PictureSlot slot;
		// Zero keeps the native size. Otherwise fit the longest edge, without enlarging.
		unsigned edge{};
		// Only daemon descriptors can be resolved again after a concurrent clear.
		std::optional<service::ReadImage> origin{};
		// A fresh descriptor can retry a failed rendition without evicting live pixels.
		bool retry{};
	};

	[[nodiscard]] Result<service::ArtworkUsage> thumbnail_storage(
		std::string const& directory, bool clear, std::stop_token stop);

	// Slots belong to the event owner. An image survives while either current
	// demand or a submitted frame still holds its pixels.
	class Pictures
	{
	public:
		// Optional scenes report individual failures here. Without a handler
		// advance() returns them. Scheduling errors always reach the caller.
		using Report = void (*)(Error const&);
		static Result<std::unique_ptr<Pictures>> open(
			compute::Executor&, Report = nullptr, std::string thumbnail_directory = {});
		~Pictures();
		Status demand(std::span<PictureRequest const>);
		Status advance();
		service::ReportArtwork take_outcomes();
		void watch(Poll&) const;
		bool busy() const;
		std::size_t bytes() const;

	private:
		struct State;
		explicit Pictures(std::unique_ptr<State>);
		std::unique_ptr<State> state_;
	};
} // namespace retinue::session
