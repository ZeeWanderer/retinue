module;
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

export module retinue.artwork;
export import retinue.pictures;
export import retinue.operations;
import retinue.compute;

export namespace retinue::session
{
	class Artwork
	{
		struct State;
		std::shared_ptr<State> state_;
		explicit Artwork(std::shared_ptr<State>);

	public:
		static Result<std::unique_ptr<Artwork>> open(
			compute::Executor&, Pictures::Report = nullptr, std::string thumbnail_directory = {});
		~Artwork();
		[[nodiscard]] ui::ImageResource resource(service::ImageSource, std::string name);
		[[nodiscard]] Status advance(Poll::Clock::time_point now, std::uint64_t epoch);
		void watch(Poll&) const;
		std::size_t bytes() const;
		bool pending() const;
		service::ReportArtwork take_outcomes();
		void refresh();
	};
} // namespace retinue::session
