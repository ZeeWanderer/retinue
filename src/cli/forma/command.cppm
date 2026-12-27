module;
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.cli.forma;
import retinue.operations;

namespace retinue::cli::forma
{
	using namespace service;
	export struct Options
	{
		std::vector<std::string> configs;
		std::string file, output;
		std::optional<BuildReceipt> saved;
		std::uint64_t stamp{};
		std::optional<unsigned> budget;
		bool omni{}, umbral{}, prefer{}, visualize{}, svg{}, open{};
	};
	export int plan(std::string const& socket, bool machine, Options options);
	export int visualize(std::string const& path, std::string output, bool machine, bool svg, bool open);

	struct Sheet
	{
		std::string origin;
		FormaPlan data;
		bool source{};
	};
	template <class T>
	using Parsed = std::expected<T, std::string>;
	Parsed<FormaLoadout> configuration(std::string const& path);
	Parsed<std::vector<Sheet>> documents(std::string const& path);
	std::string render(std::vector<Sheet> const& sheets, bool svg);
} // namespace retinue::cli::forma
