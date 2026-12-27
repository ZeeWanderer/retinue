module;

#include <args.hxx>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.warframe.weapon;
import retinue.inspect.commands;
import retinue.inspect.memory.ranges;
import retinue.inspect.warframe.output;
import retinue.warframe.player;

namespace retinue::inspect
{
	namespace
	{
		using namespace warframe::player;

		void resource(Fields n, Resource const& r)
		{
			n.number("address", r.address);
			n.number("vtable", r.vtable);
			n.number("descriptor", r.descriptor);
			n.number("holder", r.holder);
			n.text("path", r.path);
		}

		void describe(Fields n, Equipment const& e, Address base, bool live)
		{
			resource(n.object("weapon"), e.weapon);
			auto entries = n.array("attached_upgrades");
			auto& a = e.access;
			for (unsigned index = 0; index < e.upgrades.size(); ++index)
			{
				auto item = n.add(entries);
				item.number("index", index);
				item.number("entry_address", e.data + index * a.stride);
				resource(item, e.upgrades[index]);
			}
			auto rank = n.object("raw_rank");
			rank.text("status", "unavailable");
			rank.text("reason", "Artifact rank ownership is not bound; reference counters are not rank");
			auto bindings = n.object("bindings");
			bindings.number("image_base", base);
			auto layout = bindings.object("layout");
			layout.number("caller_rva", e.fields.caller);
			layout.number("count_slot", e.fields.count_slot);
			layout.number("index_slot", e.fields.index_slot);
			layout.number("weapon_descriptor_rva", e.fields.descriptor);
			put_resources(layout, e.fields.resources);
			auto methods = bindings.object("accessors");
			methods.number("count_rva", a.count);
			methods.number("index_rva", a.index);
			methods.number("vector_offset", a.vector);
			methods.number("stride", a.stride);
			methods.number("entry_holder_offset", a.holder);
			methods.number("holder_target_offset", a.target);
			methods.number("count_code_bytes", a.count_bytes);
			methods.number("index_code_bytes", a.index_bytes);
			auto vector = n.object("vector");
			vector.number("address", e.weapon.address + a.vector);
			vector.number("data", e.data);
			vector.number("used_bytes", e.used);
			vector.number("capacity_bytes", e.capacity);
			vector.number("count", e.upgrades.size());
			auto limits = n.object("limits");
			limits.number("attached_upgrades", 128);
			limits.number("ancestors", 32);
			n.text("consistency", live ? "identity, header and entries reread; not an atomic snapshot" :
										 "recorded bytes; not an atomic snapshot");
		}

		Status inspect_weapon(
			std::optional<pid_t> pid, Address weapon, std::string const& input, std::string const& save)
		{
			using namespace std::chrono;
			auto source = memory::open(pid, input, {seconds(20), 64ull << 20, 0}, true);
			if (!source) return std::unexpected(source.error());
			auto base = source->image_base();
			if (!base) return std::unexpected(base.error());
			auto file = source->verified_file();
			if (!file) return std::unexpected(file.error());
			auto pe = image::Image::parse(file->bytes);
			if (!pe) return std::unexpected(pe.error());
			auto result = attached(source->memory, *base, *pe, weapon);
			if (!result) return std::unexpected(result.error());
			if (!source->memory.current() || !file->unchanged(source->path))
				return fail(Errc::invalid, "equipment source changed during observation");
			if (!save.empty())
			{
				Record manifest;
				source->describe(manifest);
				yyjson_mut_arr_add_uint(manifest.doc, Fields{manifest, manifest.root}.array("roots"), weapon);
				auto time = source->game ? duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count() :
				                           source->timestamp;
				if (auto ok =
						capture::publish(save, source->memory, manifest, time, source->memory.capture().truncated);
					!ok)
					return ok;
			}
			Record out;
			source->describe(out);
			describe(Fields{out, out.root}.object("equipment"), *result, *base, source->memory.is_live());
			return out.print();
		}
	} // namespace

	export struct EquipmentCommand
	{
		args::Command command;
		Option weapon{command, "address", "Weapon instance address", {"weapon"}, Options::Single};
		Option pid{command, "pid", "Select a live Warframe process", {"pid"}, Options::Single};
		Option input{command, "directory", "Read a saved observation", {"capture"}, Options::Single};
		Option save{command, "directory", "Save verified reads in a new directory", {"save"}, Options::Single};

		explicit EquipmentCommand(args::Command& parent)
			: command(parent, "equipment", "Inspect attached upgrades on a weapon instance.")
		{
		}

		int execute()
		{
			session::Address root;
			if (!weapon || !address(*weapon, root) || !root || root % 8)
				return usage("expected an aligned --weapon address");
			if (pid && input) return usage("choose --pid or --capture");
			if ((input && input->empty()) || (save && save->empty())) return usage("expected a directory");
			pid_t process{};
			if (pid && (!number(*pid, process) || process <= 0)) return usage("expected a positive PID");
			return finish(inspect_weapon(pid ? std::optional{process} : std::nullopt, root, *input, *save));
		}
	};
} // namespace retinue::inspect
