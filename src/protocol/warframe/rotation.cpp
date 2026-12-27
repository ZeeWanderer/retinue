module;
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		bool valid_build(std::string const& s)
		{
			return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
		}

		void write_pools(wire::EquipmentPools& out, EquipmentPools const& p)
		{
			out.set_build(p.build);
			auto copy = [](auto* target, auto const& values)
			{
				target->Assign(values.begin(), values.end());
			};
			copy(out.mutable_suits(), p.suits);
			copy(out.mutable_primaries(), p.primaries);
			copy(out.mutable_secondaries(), p.secondaries);
			copy(out.mutable_melees(), p.melees);
			copy(out.mutable_owned_suits(), p.owned_suits);
			copy(out.mutable_owned_weapons(), p.owned_weapons);
			auto aliases = [](auto* target, auto const& values)
			{
				for (auto& entry : values)
				{
					auto* row = target->Add();
					row->set_source(entry.source);
					row->set_canonical(entry.canonical);
				}
			};
			aliases(out.mutable_suit_aliases(), p.suit_aliases);
			aliases(out.mutable_weapon_aliases(), p.weapon_aliases);
		}

		std::optional<EquipmentPools> read_pools(wire::EquipmentPools const& data, std::string const& build)
		{
			if (!valid_build(build) || data.build() != build || !data.suits_size() || !data.primaries_size() ||
				!data.secondaries_size() || !data.melees_size() || data.ByteSizeLong() > max_request - 128)
				return {};
			EquipmentPools result;
			result.build = build;
			auto copy = [](auto& rows, auto const& list)
			{
				for (auto& value : list)
				{
					if (value.empty() || !bounded(value, 1024)) return false;
					rows.push_back(value);
				}
				return true;
			};
			auto aliases = [](auto& rows, auto const& list)
			{
				for (auto& e : list)
				{
					if (e.source().empty() || e.canonical().empty() || !bounded(e.source(), 1024) ||
						!bounded(e.canonical(), 1024))
						return false;
					rows.emplace_back(e.source(), e.canonical());
				}
				return true;
			};
			if (!copy(result.suits, data.suits()) || !copy(result.primaries, data.primaries()) ||
				!copy(result.secondaries, data.secondaries()) || !copy(result.melees, data.melees()) ||
				!copy(result.owned_suits, data.owned_suits()) || !copy(result.owned_weapons, data.owned_weapons()) ||
				!aliases(result.suit_aliases, data.suit_aliases()) ||
				!aliases(result.weapon_aliases, data.weapon_aliases()))
				return {};
			return result;
		}

		void write_rotation(wire::Rotation* dst, Rotation const& r)
		{
			dst->set_build(r.build);
			if (r.seed) dst->set_seed(*r.seed);
			if (r.pools) write_pools(*dst->mutable_pools(), *r.pools);
		}
		std::optional<Rotation> rotation(wire::Rotation const& data)
		{
			if (!valid_build(data.build())) return {};
			Rotation value{data.build(), {}, {}};
			if (data.has_seed()) value.seed = data.seed();
			if (data.has_pools() && !(value.pools = read_pools(data.pools(), value.build))) return {};
			return value;
		}
	} // namespace

	std::string encode_pools(EquipmentPools const& pools)
	{
		wire::EquipmentPools message;
		write_pools(message, pools);
		return message.SerializeAsString();
	}
	std::optional<EquipmentPools> decode_pools(std::string const& bytes, std::string const& build)
	{
		wire::EquipmentPools message;
		if (bytes.empty() || bytes.size() > max_request || !message.ParseFromString(bytes)) return {};
		return read_pools(message, build);
	}
	std::optional<EquipmentPools> inspect_pool_cache(std::string const& bytes)
	{
		wire::EquipmentPools message;
		if (bytes.empty() || bytes.size() > max_request || !message.ParseFromString(bytes)) return {};
		return read_pools(message, message.build());
	}

	void write(wire::Request& out, Rotation const& r)
	{
		write_rotation(out.mutable_observe_rotation(), r);
	}
	void write(wire::Response& out, Rotation const& r)
	{
		write_rotation(out.mutable_rotation(), r);
	}
	void write(wire::Request& out, ReadRotation const& r)
	{
		out.mutable_read_rotation()->set_build(r.build);
	}
	std::expected<Request, Response> rotation_request(wire::Request& in)
	{
		if (in.has_read_rotation())
		{
			auto& key = in.read_rotation().build();
			if (key.empty() || valid_build(key)) return Request{in.id(), ReadRotation{key}};
		}
		else if (auto value = rotation(in.observe_rotation())) return Request{in.id(), std::move(*value)};
		return std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
	}
	Result<Response> rotation_response(wire::Response& in)
	{
		if (auto value = rotation(in.rotation())) return Response{in.id(), std::move(*value)};
		return fail(Errc::decode, "invalid rotation report");
	}
} // namespace retinue::service
