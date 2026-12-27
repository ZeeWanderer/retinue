module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.layout;
import retinue.warframe.resources;

namespace retinue::warframe::layout
{
	namespace
	{
		using namespace image;
		namespace fs = std::filesystem;
		enum Id
		{
			shared,
			inventory,
			squad,
			popup,
			selection,
			reward,
			total
		};
		constexpr std::array<Bytes, total> paths{"/Lotus/Interface/SharedLibraryAS3_l.swf",
			"/Lotus/Interface/InventoryTest.swf", "/Lotus/Interface/ThemedSquadOverlay.swf",
			"/Lotus/Interface/ItemInfoPopup.swf", "/Lotus/Interface/ThemedProjectionManager.swf",
			"/Lotus/Interface/ProjectionRewardChoice.swf"};

		struct Reader
		{
			Bytes bytes;
			bool valid = true;

			Bytes take(std::size_t n)
			{
				if (bytes.size() < n)
				{
					valid = false;
					return {};
				}
				auto part = bytes.substr(0, n);
				bytes.remove_prefix(n);
				return part;
			}
			unsigned u8()
			{
				return read<std::uint8_t>(take(1)).value_or(0);
			}
			unsigned u16()
			{
				return read<std::uint16_t>(take(2)).value_or(0);
			}
			unsigned u32()
			{
				return read<std::uint32_t>(take(4)).value_or(0);
			}
			Bytes string()
			{
				auto length = bytes.find('\0');
				if (length == Bytes::npos)
				{
					valid = false;
					return {};
				}
				return take(length + 1).substr(0, length);
			}

			// Only the lengths of MATRIX and CXFORMWITHALPHA are relevant for
			// placement. Their bit fields are MSB-first, unlike scalar SWF values.
			void transform(bool matrix)
			{
				unsigned at = 0;
				auto bits = [&](unsigned count)
				{
					unsigned value = 0;
					for (unsigned i = 0; i < count; ++i, ++at)
					{
						if (at / 8 >= bytes.size())
						{
							valid = false;
							return 0u;
						}
						value = value * 2 + ((bytes[at / 8] >> (7 - at % 8)) & 1);
					}
					return value;
				};
				if (matrix)
				{
					for (unsigned i = 0; i < 3; ++i)
					{
						if (i < 2 && !bits(1)) continue;
						unsigned width = bits(5);
						at += 2 * width;
					}
				}
				else
				{
					unsigned add = bits(1), multiply = bits(1), width = bits(4);
					at += (add + multiply) * 4 * width;
				}
				take((at + 7) / 8);
			}
		};

		struct Symbol
		{
			unsigned id;
			std::string external;
			bool operator==(Symbol const&) const = default;
		};

		class Movie
		{
			std::map<std::pair<unsigned, std::string>, Symbol> children;
			std::map<std::string, unsigned> exports;
			std::set<unsigned> text;
			unsigned remaining = 65536;

			bool place(Reader& tag, unsigned parent, bool extended)
			{
				auto flags = tag.u8(), extra = extended ? tag.u8() : 0u;
				tag.u16();
				auto type = (extra & 8) || ((extra & 16) && (flags & 2)) ? tag.string() : Bytes{};
				auto id = flags & 2 ? tag.u16() : 0u;
				if (flags & 4) tag.transform(true);
				if (flags & 8) tag.transform(false);
				if (flags & 16) tag.u16();
				if (!(flags & 32)) return tag.valid;
				auto name = tag.string();
				if (!tag.valid) return false;
				if (id || !type.empty())
				{
					Symbol next{id, id ? std::string{} : std::string(type)};
					auto [p, inserted] = children.try_emplace(std::pair(parent, std::string(name)), next);
					if (!inserted && p->second != next) p->second = {};
				}
				return true;
			}

			bool timeline(Reader input, unsigned parent, unsigned depth)
			{
				if (depth > 16) return false;
				while (remaining && !input.bytes.empty())
				{
					--remaining;
					auto header = input.u16();
					auto code = header >> 6;
					auto size = (header & 63) == 63 ? input.u32() : header & 63;
					Reader tag{input.take(size)};
					if (!input.valid) return false;
					switch (code)
					{
					case 0: return size == 0;
					case 1: // The outer Scaleform timeline may terminate at ShowFrame.
						if (!depth && !size && input.bytes.empty()) return true;
						break;
					case 37: text.insert(tag.u16()); break;
					case 39:
					{
						auto id = tag.u16();
						tag.u16();
						if (!tag.valid || !timeline(tag, id, depth + 1)) return false;
						break;
					}
					case 56:
					case 76:
						for (auto n = tag.u16(); n && tag.valid; --n)
						{
							auto id = tag.u16();
							auto key = tag.string();
							auto [it, inserted] = exports.emplace(std::string(key), id);
							if (!inserted && it->second != id) return false;
						}
						break;
					case 26:
					case 70:
						if (!place(tag, parent, code == 70)) return false;
						break;
					}
					if (!tag.valid) return false;
				}
				return false;
			}

		public:
			static Result<Movie> parse(Bytes bytes)
			{
				if (!bytes.starts_with("FWS") || bytes.size() < 9 || read<Rva>(bytes, 4) != bytes.size())
					return fail(Errc::decode, "invalid Scaleform movie header");
				Reader data{bytes.substr(8)};
				auto width = static_cast<unsigned char>(bytes[8]) >> 3;
				data.take((5 + 4 * width + 7) / 8 + 4);
				Movie movie;
				if (!data.valid || !movie.timeline(data, 0, 0)) return fail(Errc::decode, "invalid movie timeline");
				return movie;
			}

			Status require(Movie const* library, std::initializer_list<char const*> path, bool editable) const
			{
				auto movie = this;
				unsigned id = 0;
				for (auto name : path)
				{
					auto it = movie->children.find({id, name});
					if (it == movie->children.end()) return fail(Errc::decode, "missing movie control");
					auto& symbol = it->second;
					id = symbol.id;
					if (!id)
					{
						if (!library || symbol.external.empty()) return fail(Errc::decode, "ambiguous movie control");
						auto ref = library->exports.find(symbol.external);
						if (ref == library->exports.end()) return fail(Errc::decode, "missing shared control");
						id = ref->second;
						movie = library;
					}
				}
				if (editable && !movie->text.contains(id)) return fail(Errc::decode, "expected a movie text field");
				return {};
			}
		};

		using Movies = std::array<std::optional<Result<Movie>>, total>;

		Result<Movies> read_movies(std::string const& dir)
		{
			std::vector<std::string> names;
			std::error_code ec;
			unsigned count = 0;
			for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
			{
				if (++count > 4096) return fail(Errc::invalid, "excessive movie package count");
				auto file = it->path().filename().string();
				if (file.starts_with("B.") && file.ends_with(".toc") && file.size() > 6)
					names.push_back(file.substr(2, file.size() - 6));
			}
			if (ec || names.empty()) return fail(Errc::io, "movie packages unavailable");
			std::ranges::sort(names, {},
				[](auto& name)
				{
					return std::pair(name == "AnimRetarget" ? 0 : name == "Misc" ? 1 : 2, Bytes(name));
				});
			Movies movies;
			std::size_t remaining = paths.size(), budget = 128 << 20;
			Decoder decoder;
			count = 0;
			for (auto& name : names)
			{
				if (++count > 128) break;
				auto n = fs::file_size(fs::path(dir) / ("B." + name + ".toc"), ec);
				if (ec || n > budget) return fail(Errc::invalid, "movie index limit exceeded");
				budget -= n;
				auto pkg = Package::open(dir, name, {'B', {}, {}, paths});
				if (!pkg) return std::unexpected(pkg.error());
				for (auto& file : pkg->entries())
				{
					auto i = std::ranges::find(paths, file.path);
					if (i == paths.end()) continue;
					auto& movie = movies[i - paths.begin()];
					if (movie) return fail(Errc::decode, "conflicting movie definitions");
					movie = pkg->read(file, decoder, 2 << 20).and_then(Movie::parse);
					--remaining;
				}
				if (!remaining) break;
			}
			return movies;
		}
	} // namespace

	void check_movies(std::string const& path, image::Checks& checks)
	{
		auto movies = read_movies(path);
		if (!movies)
		{
			checks.record("resources", "Packaged UI", {}, std::unexpected(movies.error()), "", State::unknown);
			return;
		}
		auto read = [&](Id id) -> Result<Movie const*>
		{
			auto& m = (*movies)[id];
			if (!m) return fail(Errc::decode, "missing packaged movie");
			if (!*m) return std::unexpected(m->error());
			return &**m;
		};
		auto library = read(shared);
		auto control = [&](Id id, std::initializer_list<char const*> path, bool text) -> Status
		{
			auto file = read(id);
			if (!file) return std::unexpected(file.error());
			return (*file)->require(library.value_or(nullptr), path, text);
		};
		checks.record("shared", "Shared UI", {}, evidence(library), "shared movie parsed", State::unknown);
		checks.record("relic_selection", "Relic selection", {"display"},
			control(selection, {"Upgrader", "Main", "EquipBtn"}, false), "selection movie and equip control",
			State::unknown);
		checks.record("relic_rewards", "Relic rewards", {"names", "shared"},
			control(reward, {"RewardList", "Item", "ItemName"}, true), "reward item name text", State::unknown);
		auto kiosk = evidence(read(inventory));
		if (kiosk) kiosk = control(squad, {"TitleBar", "Title", "Label"}, true);
		checks.record("ducat_kiosk", "Ducat kiosk", {"geometry", "shared"}, kiosk, "inventory movie and title label",
			State::unknown);
		auto tooltip = control(popup, {"Popup", "Title"}, true);
		if (tooltip) tooltip = control(popup, {"Popup", "TitleBg"}, false);
		if (tooltip) tooltip = control(popup, {"Popup", "TagContainer", "Tag1", "Label"}, true);
		checks.record("ducat_tooltip", "Ducat tooltip", {"ducat_kiosk"}, tooltip, "title, background and price label",
			State::unknown);
	}
} // namespace retinue::warframe::layout
