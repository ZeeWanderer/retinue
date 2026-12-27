module;

#include <charconv>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.poe2.manifest;
import retinue.inspect.memory.capture;
import retinue.inspect.files;
import retinue.poe2.layout;

namespace retinue::inspect
{
	export struct PoeSource
	{
		session::ProcessId process;
		std::string path;
		session::Address base;
	};

	export struct PoeManifest
	{
		PoeSource source;
		poe2::Layout layout;
	};

	namespace
	{
		using namespace poe2;

		struct Decoder
		{
			bool malformed{};

			Offset offset(yyjson_val* obj, char const* key, std::optional<Offset> archived = {})
			{
				if (!yyjson_obj_get(obj, key) && archived) return *archived;
				auto value = capture::number(obj, key);
				if (value && *value <= UINT32_MAX) return static_cast<Offset>(*value);
				malformed = true;
				return 0;
			}

			template <class T, class F>
			Result<T> binding(yyjson_val* obj, char const* key, F decode)
			{
				auto result = yyjson_obj_get(obj, key);
				if (yyjson_obj_size(result) == 1)
				{
					if (yyjson_is_str(yyjson_obj_get(result, "Err")))
						return fail(Errc::decode, "binding unavailable in recorded layout");
					auto value = yyjson_obj_get(result, "Ok");
					if constexpr (std::is_same_v<T, Offset>)
					{
						if (value) return offset(result, "Ok");
					}
					else if (yyjson_is_obj(value))
					{
						return decode(value);
					}
				}
				malformed = true;
				return fail(Errc::decode, "invalid recorded binding");
			}

			Result<Layout> layout(yyjson_val* obj)
			{
				Layout l{};
				l.root = offset(obj, "root_rva");
				l.ingame = offset(obj, "ingame_data_offset");
				l.size = offset(obj, "image_size");
				l.sha256 = files::string(yyjson_obj_get(obj, "image_sha256"));
				auto getters = yyjson_obj_get(obj, "component_getters");
				if (!yyjson_is_obj(getters) || yyjson_obj_size(getters) > 2048)
					return fail(Errc::decode, "invalid component getter table");
				auto entries = yyjson_obj_iter_with(getters);
				while (auto key = yyjson_obj_iter_next(&entries))
				{
					auto rva = files::string(key);
					auto name = files::string(yyjson_obj_iter_get_val(key));
					Rva value;
					auto [last, ec] = std::from_chars(rva.begin(), rva.end(), value);
					if (ec != std::errc{} || last != rva.end() || name.empty() ||
						!l.getters.emplace(value, name).second)
						return fail(Errc::decode, "invalid or duplicate component getter");
				}

				// Defaults for missing fields belong only to the original schema-1 captures.
				l.area = Area{0x98, 0x114};
				if (yyjson_obj_get(obj, "area"))
					l.area = binding<Area>(
						obj, "area", [&](auto n) { return Area{offset(n, "zone"), offset(n, "change_key")}; });
				l.local = 0x5b8;
				if (yyjson_obj_get(obj, "local_entities_offset"))
					l.local = binding<Offset>(obj, "local_entities_offset", nullptr);
				l.player = fail(Errc::decode, "capture has no player field bindings");
				if (yyjson_obj_get(obj, "player"))
					l.player = binding<Player>(obj, "player",
						[&](auto n)
						{
							return Player{
								offset(n, "name"), offset(n, "level"), binding<Offset>(n, "experience", nullptr)};
						});
				l.gold = binding<Gold>(obj, "gold", [&](auto n)
					{ return Gold{offset(n, "server_offset"), offset(n, "data_offset"), offset(n, "value_offset")}; });
				l.panels = binding<Panels>(obj, "panels",
					[&](auto n)
					{
						Panels panels{offset(n, "root_rva"), offset(n, "flags_offset"), {}};
						auto slots = yyjson_obj_get(n, "slots");
						if (slots && !yyjson_is_obj(slots)) malformed = true;
						auto next = yyjson_obj_iter_with(slots);
						while (auto key = yyjson_obj_iter_next(&next))
						{
							auto field = yyjson_obj_iter_get_val(key);
							Panel panel{offset(field, "offset"), offset(field, "vtable_rva")};
							if (!panels.slots.emplace(files::string(key), panel).second) malformed = true;
						}
						return panels;
					});
				l.social = fail(Errc::decode, "capture has no social bindings");
				if (yyjson_obj_get(obj, "social"))
					l.social = binding<Social>(obj, "social",
						[&](auto n)
						{
							return Social{offset(n, "server_offset"), offset(n, "records_offset"),
								offset(n, "party_offset"), offset(n, "record_stride", 0x210),
								offset(n, "online_offset", 0x202)};
						});
				l.entities = fail(Errc::decode, "capture has no entity bindings");
				if (yyjson_obj_get(obj, "entities"))
					l.entities = binding<Entities>(obj, "entities",
						[&](auto n) { return Entities{offset(n, "tree_offset"), offset(n, "id_offset")}; });
				l.server = fail(Errc::decode, "capture has no server binding");
				if (l.gold) l.server = l.gold->server;
				if (l.social)
				{
					if (l.server && *l.server != l.social->server) malformed = true;
					l.server = l.social->server;
				}
				if (malformed) return fail(Errc::decode, "invalid recorded PoE2 layout");
				if (auto valid = l.validate(); !valid) return std::unexpected(valid.error());
				return l;
			}
		};
	} // namespace

	export Result<PoeManifest> poe_manifest(std::filesystem::path const& directory)
	{
		auto data = capture::read(directory / "poe2.json", 65536);
		if (!data) return std::unexpected(data.error());
		auto doc = files::json(*data);
		if (!doc) return fail(Errc::decode, "invalid PoE2 capture manifest");
		auto root = yyjson_doc_get_root(doc.get());
		auto process = yyjson_obj_get(root, "process");
		auto pid = capture::number(process, "pid");
		auto started = capture::number(process, "started");
		auto base = capture::number(process, "image_base");
		auto path = files::string(yyjson_obj_get(process, "executable"));
		if (capture::number(root, "schema") != 1 || !pid || !*pid || *pid > INT32_MAX || !started || !base ||
			path.empty() || path.contains('\0'))
			return fail(Errc::decode, "invalid PoE2 capture identity");
		auto layout = Decoder{}.layout(yyjson_obj_get(root, "layout"));
		if (!layout) return std::unexpected(layout.error());
		return PoeManifest{{{pid_t(*pid), *started}, std::string(path), *base}, std::move(*layout)};
	}
} // namespace retinue::inspect
