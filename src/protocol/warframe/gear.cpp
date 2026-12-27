module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	void write_instance(wire::GearInstance& dst, GearInstance const& src)
	{
		dst.set_id(src.id);
		dst.set_item(src.item);
		dst.set_collection(src.collection);
		dst.set_name(src.name);
		dst.set_xp(src.xp);
		dst.set_forma(src.forma);
		dst.set_features(src.features);
		for (auto& slot : src.overrides)
		{
			auto* row = dst.add_overrides();
			row->set_slot(slot.slot);
			row->set_value(slot.value);
		}
		for (auto& config : src.configs)
		{
			auto* row = dst.add_configs();
			row->set_index(config.index);
			row->set_name(config.name);
			for (auto& mod : config.upgrades)
			{
				auto* value = row->add_upgrades();
				value->set_slot(mod.slot);
				value->set_item(mod.item);
				value->set_instance(mod.instance);
				if (mod.rank) value->set_rank(*mod.rank);
			}
			for (auto& ability : config.abilities) row->add_abilities(ability);
			if (config.replaced_slot) row->set_replaced_slot(*config.replaced_slot);
		}
		for (auto& shard : src.shards) dst.add_shards(shard);
		dst.set_evolutions(src.evolutions);
	}

	std::optional<GearInstance> read_instance(wire::GearInstance const& src)
	{
		if (src.id().empty() || !bounded(src.id(), 256) || src.item().empty() || !bounded(src.item(), 1024) ||
			src.collection().empty() || !bounded(src.collection(), 64) || !bounded(src.name(), 256) ||
			src.forma() > 65535 || src.overrides_size() > 64 || src.configs_size() > 32 || src.shards_size() > 16 ||
			!bounded(src.evolutions(), 64))
			return {};
		GearInstance item;
		item.id = src.id();
		item.item = src.item();
		item.name = src.name();
		item.collection = src.collection();
		item.xp = src.xp();
		item.forma = src.forma();
		item.features = src.features();
		item.evolutions = src.evolutions();
		std::set<unsigned> positions, indices;
		for (auto& slot : src.overrides())
		{
			if (slot.slot() >= 64 || !positions.insert(slot.slot()).second || slot.value().empty() ||
				!bounded(slot.value(), 32))
				return {};
			item.overrides.emplace_back(slot.slot(), slot.value());
		}
		for (auto& config : src.configs())
		{
			if (config.index() >= 32 || !indices.insert(config.index()).second || !bounded(config.name(), 256) ||
				config.upgrades_size() > 64 || config.abilities_size() > 16)
				return {};
			auto& row = item.configs.emplace_back();
			row.index = config.index();
			row.name = config.name();
			if (config.has_replaced_slot())
			{
				if (config.replaced_slot() >= 4 || config.abilities_size() != 1 || config.abilities(0).empty())
					return {};
				row.replaced_slot = config.replaced_slot();
			}
			positions.clear();
			for (auto& mod : config.upgrades())
			{
				if (mod.slot() >= 64 || !positions.insert(mod.slot()).second || !bounded(mod.item(), 1024) ||
					!bounded(mod.instance(), 256) || (mod.item().empty() && mod.instance().empty()) || mod.rank() > 128)
					return {};
				auto& value = row.upgrades.emplace_back();
				value.slot = mod.slot();
				value.item = mod.item();
				value.instance = mod.instance();
				if (mod.has_rank()) value.rank = mod.rank();
			}
			for (auto& ability : config.abilities())
			{
				if (!bounded(ability, 1024)) return {};
				row.abilities.push_back(ability);
			}
		}
		for (auto& shard : src.shards())
		{
			if (!bounded(shard, 1024)) return {};
			item.shards.push_back(shard);
		}
		return item;
	}

	std::size_t instance_bytes(GearInstance const& item)
	{
		wire::ObserveStock part;
		write_instance(*part.add_instances(), item);
		return read_instance(part.instances(0)) ? part.ByteSizeLong() : 0;
	}

	void write(wire::Request& out, ReadGear const& src)
	{
		auto* dst = out.mutable_read_gear();
		write_cursor(dst->mutable_expected(), src.expected);
		dst->set_instance(src.instance);
		if (src.snapshot) dst->set_snapshot(*src.snapshot);
	}

	void write(wire::Response& out, GearDetail const& src)
	{
		auto* dst = out.mutable_gear();
		write_cursor(dst->mutable_cursor(), src.cursor);
		write_instance(*dst->mutable_gear(), src.gear);
		dst->set_name(src.name);
		dst->set_layout(src.layout);
		dst->set_image(src.image);
		dst->set_capacity(src.capacity);
		for (auto& slot : src.slots)
		{
			auto* row = dst->add_slots();
			row->set_id(slot.id);
			row->set_position(slot.position);
			row->set_role(slot.role);
			row->set_polarity(slot.polarity);
			row->set_unlocked(slot.unlocked);
			row->set_planner(slot.planner);
		}
		dst->set_baseline(src.baseline);
		dst->set_member_id(src.member_id);
		dst->set_member(src.member);
	}

	Result<Response> gear_response(wire::Response& in)
	{
		auto& data = *in.mutable_gear();
		auto item = read_instance(data.gear());
		if (!item || !data.cursor().epoch() || !data.cursor().revision() || data.slots_size() > 64 ||
			data.member_id().empty() != data.member().empty() || (data.baseline().empty() && !data.member().empty()))
			return fail(Errc::decode, "invalid equipment detail");
		GearDetail detail;
		detail.cursor = cursor(data.cursor());
		detail.gear = std::move(*item);
		detail.name = data.name();
		detail.layout = data.layout();
		detail.image = data.image();
		detail.capacity = data.capacity();
		std::set<unsigned> seen;
		for (auto& slot : data.slots())
		{
			if (!seen.insert(slot.position()).second || slot.id().empty() || slot.role().empty())
				return fail(Errc::decode, "ambiguous equipment slot");
			detail.slots.emplace_back(
				slot.id(), slot.position(), slot.role(), slot.polarity(), slot.unlocked(), slot.planner());
		}
		detail.baseline = std::move(*data.mutable_baseline());
		detail.member_id = std::move(*data.mutable_member_id());
		detail.member = std::move(*data.mutable_member());
		return Response{in.id(), std::move(detail)};
	}
} // namespace retinue::service
