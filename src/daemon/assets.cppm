module;
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

export module retinue.daemon.assets;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.http;

export namespace retinue::service
{
	class Assets
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Send = std::function<void(std::uint64_t, Answer)>;
		using Observed = std::function<void(ReadImage const&, Answer const&)>;
		Assets();
		~Assets();
		void start(Jobs&, Http&, std::string root, Send, Observed);
		static bool valid(ReadImage const&);
		void read(std::uint64_t, ReadImage);
		void storage(std::uint64_t, ArtworkCache);
		void cancel(std::uint64_t);
		void stop();
	};
} // namespace retinue::service
