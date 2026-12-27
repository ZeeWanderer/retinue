module;

#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <string_view>

export module retinue.poe2.layout;
export import retinue.image;
export import retinue.checks;

export namespace retinue::poe2
{
	using image::Rva;
	using Offset = std::uint32_t;
	using Getters = std::map<Rva, std::string>;

	struct Area
	{
		Offset zone, change_key;
	};
	struct Player
	{
		Offset name, level;
		Result<Offset> experience;
	};
	struct Social
	{
		Offset server, records, party, stride, online;
	};
	struct Gold
	{
		Offset server, data, value;
	};
	struct Entities
	{
		Offset tree, id;
	};
	struct Panel
	{
		Offset offset;
		Rva type;
	};
	struct Panels
	{
		Rva root;
		Offset flags;
		std::map<std::string, Panel, std::less<>> slots;
		Status complete() const;
	};

	struct Layout
	{
		Rva root;
		Offset ingame;
		Result<Area> area;
		Result<Offset> server, local;
		Result<Player> player;
		Result<Gold> gold;
		Result<Panels> panels;
		Result<Social> social;
		Result<Entities> entities;
		Getters getters;
		Rva size;
		std::string sha256;

		Status validate() const;
	};

	Result<Layout> discover(image::Image const& image, std::string hash);
	inline Result<Layout> discover(std::string_view bytes, std::string const& sha256)
	{
		auto pe = image::Image::parse(bytes);
		if (!pe) return std::unexpected(pe.error());
		return discover(*pe, sha256);
	}
	image::Checks compatibility(Result<Layout> const& layout);
} // namespace retinue::poe2

namespace retinue::poe2::detail
{
	constexpr bool field(Offset value, unsigned align)
	{
		return value >= 8 && value < 0x10000 && value % align == 0;
	}

	constexpr std::array<std::string_view, 5> panel_names{
		"inventory", "stash", "passive_tree", "character_sheet", "market"};
	Result<Player> player(image::Image const& image, Getters const& getters);
	Result<Panels> panels(image::Image const& image, Rva root, Offset flags);
} // namespace retinue::poe2::detail
