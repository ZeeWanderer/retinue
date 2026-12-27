module;
#include <cstdint>
#include <functional>
#include <string>
#include <uv.h>

module retinue.daemon.warframe.overframe.service:browser_p;
import retinue.daemon.http;

namespace retinue::service::overframe
{
	class Browser
	{
		struct Child;
		uv_loop_t& loop;
		std::string directory;
		Child* running{};
		using Reply = std::move_only_function<void(HttpResponse)>;

	public:
		std::uint64_t generation{};
		Browser(uv_loop_t&, std::string const&);
		void launch(std::uint64_t ticket, std::string command, Reply);
		void cancel(std::uint64_t ticket);
		void stop();
	};
} // namespace retinue::service::overframe
