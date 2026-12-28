module;

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module retinue.warframe.ui;
export import retinue.warframe.layout;
export import retinue.observation;

export namespace retinue::warframe::ui
{
	using layout::Display;
	using session::Address;
	using session::Observation;
	constexpr std::string_view selection_path = "/Lotus/Interface/ThemedProjectionManager.swf";
	constexpr std::string_view reward_path = "/Lotus/Interface/ProjectionRewardChoice.swf";
	constexpr std::string_view movie_prefix = "/Lotus/Interface/";

	struct Movie
	{
		std::string path;
		Address record, label;
		unsigned width, height;
		float scale_x, scale_y;
	};
	struct Registry
	{
		std::vector<Movie> movies;
		std::size_t entries{}, candidates{};
		std::uint64_t ms{};
	};
	struct Counts
	{
		std::size_t registered{}, containers{}, children{}, text{}, bytes{};
		std::uint64_t ms{};
	};
	struct Text
	{
		Address object, address;
		std::string name;
		std::optional<std::string> value;
		bool terminated{};
	};
	struct Objects
	{
		std::vector<Text> items;
		Counts scan;
		bool truncated{};
	};
	struct Selection
	{
		std::string_view era;
		Address record;
		Counts scan;
	};
	struct Rewards
	{
		std::vector<std::string> names;
		Address record;
		Counts scan;
	};

	using Bounds = std::array<float, 4>;
	struct Node
	{
		Address address{}, parent{};
		std::string_view kind;
		std::string name;
		std::vector<Address> children;
		std::optional<std::string> text;
		bool visible{};
		std::optional<float> alpha;
		std::optional<Bounds> bounds;
		std::string_view unavailable;
	};
	struct Tree
	{
		std::vector<Node> nodes;
		unsigned unknown{};
		bool consistent{true};
		std::uint64_t ms{};
		Node const* find(Address address) const;
	};
	struct Hover
	{
		std::string title;
		unsigned ducats, width, height;
		Bounds panel, price;
		float scale;
		bool operator==(Hover const&) const = default;
	};
	struct KioskState
	{
		bool open{};
		std::optional<Hover> hover;
	};

	bool movie_path(std::string_view path);
	std::optional<Movie> movie(Observation&, Address record, Address label, std::string_view path);
	Status validate(Display const& bindings);
	Status validate(layout::Geometry const&);
	struct Reader
	{
		Observation& memory;
		Address base;
		Display layout;

		// No registered movies is a normal startup state, not a usable UI snapshot.
		Result<Registry> scan_registry() const;
		Result<Registry> registry() const;
		Result<Objects> objects(Movie const&, unsigned text_limit, unsigned limit) const;
		Result<Selection> selection(std::span<Movie const>) const;
		Result<Rewards> rewards(std::span<Movie const>) const;
		Result<Tree> tree(
			Movie const&, layout::Geometry const&, unsigned limit, std::span<Address const> selected = {}) const;
	};

	class Kiosk
	{
		struct Binding
		{
			Address address, parent;
			std::string name;
			std::vector<Address> children;
		};
		struct Path
		{
			Address movie{};
			std::vector<Address> targets;
			std::vector<Binding> dependencies;
			Result<Tree> read(Reader const&, layout::Geometry const&, Movie const&, bool popup);
		};
		Path gate_, popup_;
		bool passed_gate_{};

	public:
		bool passed_gate() const
		{
			return passed_gate_;
		}
		Result<KioskState> observe(Reader const&, layout::Geometry const&, Registry const&);
	};
} // namespace retinue::warframe::ui

namespace retinue::warframe::ui
{
	using Clock = std::chrono::steady_clock;
	inline std::uint64_t elapsed(Clock::time_point start)
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
	}
	template <class T = Address>
	T load(std::span<char const> data, std::size_t offset)
	{
		T value;
		std::memcpy(&value, data.data() + offset, sizeof value);
		return value;
	}
	constexpr Address instance_offset = 0xc0;
	struct Vector
	{
		Address start;
		std::uint32_t used, capacity;
		bool operator==(Vector const&) const = default;
	};
	bool heap(Observation& memory, Address at, std::size_t bytes);
	bool matches(std::span<char const>, Address base, layout::Tables);
	Result<std::vector<Address>> registered(Reader const&, Movie const&);
	bool valid(Observation&, Vector, unsigned limit);
	Status pointers(Observation&, Vector, std::vector<Address>&);
	Result<std::string> name(Observation&, std::span<char const> object, unsigned offset);
	struct LabelSource
	{
		Address external{};
		std::optional<std::string_view> local;
	};
	Result<LabelSource> label_source(Display const&, std::span<char const>);
	enum class Query
	{
		objects,
		labels,
		rewards
	};
	Result<Objects> text_objects(Reader const&, Movie const&, Query, unsigned text_limit, unsigned limit);
} // namespace retinue::warframe::ui
