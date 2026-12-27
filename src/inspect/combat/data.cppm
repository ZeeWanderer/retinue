module;

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.combat.data;
export import retinue.warframe.combat;
export import retinue.inspect.memory.ranges;
import retinue.inspect.files;

namespace retinue::inspect::damage
{
	using namespace warframe::combat;
	using capture::number;

	export constexpr auto schema = "wfinspect.combat-watch";
	export constexpr auto layout_name = "hud_damage_v1";
	export constexpr auto stream = "game.combat";

	export void layout(Fields n, warframe::layout::Damage const& d)
	{
		n.text("schema", layout_name);
		n.number("hud_vtable_rva", d.hud);
		n.number("native_vtable_rva", d.native);
		n.number("flash_vtable_rva", d.flash);
		n.number("mode_rva", d.mode);
		auto info = n.object("evidence");
		info.number("hud_constructor", d.hud_constructor);
		info.number("native_constructor", d.native_constructor);
		info.number("pool_initializer", d.initializer);
		info.number("pool_getter", d.getter);
		info.number("counter_writer", d.writer);
		info.number("consumer", d.consumer);
		info.number("anchor_updater", d.updater);
	}

	void display(Fields out, unsigned slot, Display const& d)
	{
		auto& v = d.value;
		out.number("slot", slot);
		out.number("address", v.address);
		out.number("sequence", v.sequence);
		out.text("text", v.text);
		out.number("rgb", v.rgb);
		yyjson_mut_obj_add_sint(out.doc(), out.node, "critical_tier", v.tier);
		yyjson_mut_obj_add_real(out.doc(), out.node, "remaining_seconds", d.remaining);
		out.flag("retired", d.retired);
		out.flag("relative_anchor", v.relative);
		out.number("anchor_handle", v.anchor);
		out.text("flags_hex", memory::hex({v.flags.data(), v.flags.size()}));
		out.text("raw_hex", memory::hex({d.bytes.data(), d.bytes.size()}));

		// Do not treat abbreviated amounts (e.g. 1.2K) as exact damage.
		std::uint64_t amount{};
		std::string_view text(v.text);
		auto [end, error] = std::from_chars(text.begin(), text.end(), amount);
		text.remove_prefix(end - text.begin());
		auto tokens = out.array("glyph_tokens");
		while (text.starts_with('<'))
		{
			auto close = text.find('>');
			if (close == text.npos) break;
			yyjson_mut_arr_add_strncpy(out.doc(), tokens, text.data() + 1, close - 1);
			text.remove_prefix(close + 1);
		}
		if (error == std::errc{} && text.empty()) out.number("displayed_amount", amount);
		else yyjson_mut_obj_add_null(out.doc(), out.node, "displayed_amount");
	}

	export void snapshot(Fields out, Snapshot const& snapshot)
	{
		out.number("native", snapshot.native);
		out.number("counter", snapshot.counter);
		out.number("mode", snapshot.mode);
		auto list = out.array("records");
		for (unsigned i = 0; i < slots; ++i) display(out.add(list), i + 1, snapshot.records[i]);
	}

	bool decode(yyjson_val* node, auto& data)
	{
		auto hex = files::string(node);
		if (hex.size() != 2 * data.size()) return false;
		for (char& b : data)
		{
			unsigned n;
			auto [at, err] = std::from_chars(hex.data(), hex.data() + 2, n, 16);
			if (err != std::errc{} || at != hex.data() + 2) return false;
			b = static_cast<char>(n);
			hex.remove_prefix(2);
		}
		return true;
	}

	Result<Display> read_display(yyjson_val* node, unsigned slot)
	{
		auto get = [&](char const* key)
		{
			return yyjson_obj_get(node, key);
		};
		auto address = number(node, "address"), anchor = number(node, "anchor_handle");
		auto rgb = number(node, "rgb"), seq = number(node, "sequence");
		auto critical = get("critical_tier"), remaining = get("remaining_seconds");
		auto text = get("text"), retired = get("retired"), relative = get("relative_anchor");
		Display d;
		if (number(node, "slot") != slot || !address || !anchor || !rgb || *rgb > UINT32_MAX || !seq ||
			*seq >= modulus || !yyjson_is_int(critical) ||
			(yyjson_is_uint(critical) && yyjson_get_uint(critical) > INT32_MAX) ||
			!std::in_range<std::int32_t>(yyjson_get_sint(critical)) || !yyjson_is_num(remaining) ||
			std::abs(yyjson_get_num(remaining)) > std::numeric_limits<float>::max() || !yyjson_is_str(text) ||
			yyjson_get_len(text) > 256 || !yyjson_is_bool(retired) || !yyjson_is_bool(relative) ||
			!decode(get("flags_hex"), d.value.flags) || !decode(get("raw_hex"), d.bytes))
			return fail(Errc::decode, "invalid damage display record");
		auto& v = d.value;
		v.address = *address;
		v.anchor = *anchor;
		v.rgb = *rgb;
		v.sequence = *seq;
		v.tier = yyjson_get_sint(critical);
		v.relative = yyjson_get_bool(relative);
		v.text = files::string(text);
		d.remaining = yyjson_get_num(remaining);
		d.retired = yyjson_get_bool(retired);
		return d;
	}

	export Result<Snapshot> read_snapshot(yyjson_val* node)
	{
		auto native = number(node, "native"), counter = number(node, "counter"), mode = number(node, "mode");
		auto records = yyjson_obj_get(node, "records");
		if (!native || !counter || *counter >= modulus || (mode != 1 && mode != 3) || yyjson_arr_size(records) != slots)
			return fail(Errc::decode, "invalid damage display snapshot");
		Snapshot snapshot{*native, unsigned(*mode), unsigned(*counter), {}};
		auto it = yyjson_arr_iter_with(records);
		for (unsigned i = 0; i < slots; ++i)
		{
			auto record = read_display(yyjson_arr_iter_next(&it), i + 1);
			if (!record) return std::unexpected(record.error());
			snapshot.records[i] = std::move(*record);
		}
		return snapshot;
	}

	export void summary(Fields out, Tracker const& tracker)
	{
		auto events = out.object("events");
		auto counts = tracker.counts();
		events.number("displays", counts.displays);
		events.number("revisions", counts.revisions);
		events.number("gaps", counts.gaps);
		auto pending = out.array("unsettled");
		for (auto const& p : tracker.pending())
		{
			auto item = out.add(pending);
			item.number("sequence", p.sequence);
			item.number("ordinal", p.ordinal);
		}
	}

	export Status observe(Tracker& tracker, Snapshot sample, bool emit, yyjson_val* row = nullptr)
	{
		auto events = tracker.update(std::move(sample));
		if (!events) return std::unexpected(events.error());
		if (!emit) return {};
		for (auto& event : *events)
		{
			Record out;
			Fields item{out, out.root};
			if (row)
			{
				for (auto key : {"unix_ms", "elapsed_us"})
				{
					if (auto t = number(row, key)) item.number(key, *t);
					else yyjson_mut_obj_add_null(out.doc, out.root, key);
				}
				item.node = item.object("event").node;
			}
			item.number("ordinal", event.ordinal);
			if (event.kind == Event::Kind::gap)
			{
				item.text("kind", "gap");
				item.text("reason", event.reason);
				item.number("sequence", event.slot_or_sequence);
			}
			else
			{
				item.text("kind", event.kind == Event::Kind::display ? "display" : "record_update");
				auto index = event.slot_or_sequence;
				display(item.object("record"), index + 1, tracker.previous().records[index]);
			}
			if (auto ok = out.print("event", stream); !ok) return ok;
		}
		return {};
	}
} // namespace retinue::inspect::damage
