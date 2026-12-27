module;
#include <chrono>
#include <stop_token>
#include <string>
#include <utility>

export module retinue.browser;
export import retinue.operation;
import retinue.tool;

namespace retinue::session
{
	export Status open_browser(Operation<int>& opening, compute::Executor& pool, std::string url)
	{
		if (!url.starts_with("https://") || url.find_first_of("\n\r") != std::string::npos || url.contains('\0'))
			return fail(Errc::invalid, "invalid web address");
		compute::Graph graph;
		auto opened = graph.blocking(
			[url = std::move(url)](std::stop_token) mutable
			{
				char path[] = "/usr/bin/xdg-open";
				char* argv[]{path, url.data(), nullptr};
				return run_tool(argv, std::chrono::seconds(10));
			});
		return opening.start(pool, std::move(graph), opened);
	}
} // namespace retinue::session
