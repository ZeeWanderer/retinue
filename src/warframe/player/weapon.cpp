module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.player;

namespace retinue::warframe::player
{
	namespace
	{
		bool pointer(Address p)
		{
			return p && p < 0x800000000000ull && p % 8 == 0;
		}

		struct Instance
		{
			Records records;
			image::Image const& file;

			std::optional<image::Rva> section(Address at, unsigned length, bool code) const
			{
				if (at < records.base || at - records.base > UINT32_MAX) return {};
				image::Rva rva = at - records.base;
				auto region = file.section(rva, length);
				if (!region || !region->readable() || region->writable() || region->code() != code) return {};
				return rva;
			}

			Result<image::Rva> method(Address table, unsigned offset) const
			{
				if (!section(table + offset, 8, false)) return fail(Errc::decode, "invalid equipment method slot");
				auto target = records.read(table, offset);
				if (!target) return std::unexpected(target.error());
				auto code = section(*target, 1, true);
				if (!code) return fail(Errc::decode, "invalid equipment method target");
				return *code;
			}

			Status check_code(image::Rva rva, unsigned length) const
			{
				std::array<char, 96> bytes;
				if (!length || length > bytes.size()) return fail(Errc::decode, "invalid equipment method length");
				auto live = std::span(bytes).first(length);
				if (auto ok = records.memory.read(records.base + rva, live); !ok) return ok;
				if (std::string_view(bytes.data(), length) != file.slice(rva, length))
					return fail(Errc::decode, "equipment accessor differs from executable");
				return {};
			}

			Result<Resource> resource(Address address)
			{
				if (!pointer(address)) return fail(Errc::invalid, "invalid equipment address");
				auto vtable = records.read(address);
				if (!vtable || !pointer(*vtable)) return fail(Errc::decode, "missing equipment class");
				if (auto first = method(*vtable, 0); !first) return std::unexpected(first.error());
				auto type = records.read(address, records.fields.type);
				auto owner = records.read(address, records.fields.holder);
				if (!type || !pointer(*type) || !owner || !pointer(*owner))
					return fail(Errc::decode, "invalid equipment descriptor or holder");
				auto name = records.name(*type);
				if (!name) return std::unexpected(name.error());
				if (!(name->starts_with("/Lotus/") || name->starts_with("/EE/")) ||
					std::ranges::any_of(*name, [](unsigned char c) { return c < 32 || c == 127; }))
					return fail(Errc::decode, "invalid equipment resource name");
				return Resource{address, *vtable, *type, *owner, std::move(*name)};
			}

			Status ancestry(Address type, image::Rva expected) const
			{
				std::array<Address, 32> visits;
				unsigned depth = 0;
				while (type != records.base + expected)
				{
					if (!pointer(type) || depth == visits.size() ||
						std::ranges::contains(std::span(visits).first(depth), type))
						return fail(Errc::decode, "invalid weapon resource ancestry");
					visits[depth++] = type;
					auto parent = records.read(type, records.fields.parent);
					if (!parent) return std::unexpected(parent.error());
					type = *parent;
				}
				return {};
			}
		};
	} // namespace

	Result<Equipment> attached(Observation& memory, Address base, image::Image const& file, Address weapon)
	{
		if (!pointer(weapon) || !pointer(base) || base + file.size > 0x800000000000ull)
			return fail(Errc::invalid, "invalid weapon or image address");
		auto fields = layout::weapon(file);
		if (!fields) return std::unexpected(fields.error());
		Instance instance{{memory, base, fields->resources, 0, {}}, file};
		memory.start_recording(65536);
		auto object = instance.resource(weapon);
		if (!object) return std::unexpected(object.error());
		if (auto ok = instance.ancestry(object->descriptor, fields->descriptor); !ok)
			return std::unexpected(ok.error());
		auto count = instance.method(object->vtable, fields->count_slot);
		auto at = instance.method(object->vtable, fields->index_slot);
		if (!count) return std::unexpected(count.error());
		if (!at) return std::unexpected(at.error());
		auto access = layout::accessors(file, *count, *at);
		if (!access) return std::unexpected(access.error());
		if (auto ok = instance.check_code(*count, access->count_bytes); !ok) return std::unexpected(ok.error());
		if (auto ok = instance.check_code(*at, access->index_bytes); !ok) return std::unexpected(ok.error());
		auto& records = instance.records;
		auto table = records.table(weapon, access->vector, access->stride, 128);
		if (!table) return std::unexpected(table.error());
		auto [start, used, capacity] = table->range;
		if (capacity % access->stride || ((capacity || start) && !pointer(start)))
			return fail(Errc::decode, "invalid upgrade collection capacity or address");
		Equipment result{std::move(*object), *fields, *access, start, used, capacity, {}};
		result.upgrades.reserve(table->size());
		for (unsigned i = 0; i < table->size(); ++i)
		{
			auto holder = field<Address>(table->row(i), access->holder);
			if (!pointer(holder)) return fail(Errc::decode, "invalid upgrade holder");
			auto ref = records.read(holder, access->target);
			if (!ref) return std::unexpected(ref.error());
			auto item = instance.resource(*ref);
			if (!item) return std::unexpected(item.error());
			if (item->holder != holder) return fail(Errc::decode, "attached upgrade holder backlink disagrees");
			result.upgrades.push_back(std::move(*item));
		}
		if (auto ok = memory.verify_recording(); !ok) return std::unexpected(ok.error());
		return result;
	}
} // namespace retinue::warframe::player
