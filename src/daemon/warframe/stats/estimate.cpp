module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <variant>

module retinue.daemon.warframe.stats.service;
import retinue.operations;

namespace retinue::service::stats
{
	namespace
	{
		using Metrics = std::vector<BuildStats::Metric>;
		float scaled(float base, float amount)
		{
			return std::max(0.f, base * (1 + amount));
		}

		void multipliers(Metrics& output, Effects const& e)
		{
			output.emplace_back("ability_strength", scaled(1, e.strength));
			output.emplace_back("ability_duration", scaled(1, e.duration));
			output.emplace_back("ability_range", scaled(1, e.range));
			output.emplace_back("ability_efficiency", scaled(1, e.efficiency));
		}

		void frame(Metrics& output, Base const& base, Effects const& e, unsigned rank)
		{
			output.emplace_back("health", scaled(base.health + 10 * ((rank + 2) / 3), e.health) + e.health_flat);
			output.emplace_back("shield", scaled(base.shields + 10 * ((rank + 1) / 3), e.shields));
			output.emplace_back("energy", scaled(base.energy + 5 * (rank / 3), e.energy));
			output.emplace_back("armor", scaled(base.armor, e.armor));
			output.emplace_back("sprint_speed", scaled(base.sprint, e.sprint));
			output.emplace_back("overshield_capacity", 1200);
			if (e.molecular_prime_rank)
			{
				auto r = *e.molecular_prime_rank;
				constexpr float slow_by_rank[]{.3f, .35f, .4f, .5f}, wave_seconds[]{2, 3, 4, 6};
				constexpr float effect_seconds[]{10, 15, 20, 30};
				constexpr float damage[]{150, 300, 500, 800}, radius[]{6, 7, 8, 10};
				float wave = scaled(wave_seconds[r], e.duration);
				float slow = std::min(.75f, scaled(slow_by_rank[r], e.strength));
				output.emplace_back("molecular_prime.slow", 1 - slow);
				output.emplace_back("molecular_prime.speed", 1 + slow);
				output.emplace_back("molecular_prime.vulnerability", 2);
				output.emplace_back("molecular_prime.wave_seconds", wave);
				output.emplace_back("molecular_prime.effect_seconds", scaled(effect_seconds[r], e.duration));
				output.emplace_back("molecular_prime.wave_radius", 5 + 5 * wave);
				output.emplace_back("molecular_prime.blast_damage", scaled(damage[r], e.strength));
				output.emplace_back("molecular_prime.blast_radius", scaled(radius[r], e.range));
			}
		}

		float reduction(unsigned armor)
		{
			float weighted = float(std::max(armor, 2700u)) * (1.f / 300);
			float ratio = weighted / (weighted + 1);
			return armor > 2700 ? ratio : std::sqrt(float(armor) / 2700) * ratio;
		}

		void combine(Effects& e)
		{
			constexpr Channel pair[4][4]{{heat, blast, radiation, gas}, {blast, cold, magnetic, viral},
				{radiation, magnetic, electricity, corrosive}, {gas, viral, corrosive, toxin}};
			for (std::size_t i = 1; i < e.priority.size(); i += 2)
			{
				auto a = e.priority[i - 1], b = e.priority[i];
				e.weights[pair[a - heat][b - heat]] += e.weights[a] + e.weights[b];
				e.weights[a] = e.weights[b] = 0;
			}
		}

		bool weapon(BuildStats::State& state, Base const& base, Effects& e, unsigned armor)
		{
			auto& p = *base.profile;
			auto& output = state.metrics;
			constexpr std::array names = {"impact", "puncture", "slash", "heat", "cold", "electricity", "toxin",
				"blast", "radiation", "gas", "magnetic", "viral", "corrosive"};
			std::ranges::copy(p.physical, e.weights.begin());
			combine(e);
			float amount = scaled(base.damage + e.base, e.damage);
			auto largest = std::ranges::max(e.weights);
			if (largest > 15.96875f)
			{
				float scale = largest * .0626223087310791f;
				amount *= scale;
				for (auto& w : e.weights) w *= 1 / scale;
			}
			for (unsigned i = 0; i < channels; ++i)
			{
				float& w = e.weights[i];
				if (!w) continue;
				output.emplace_back("damage." + std::string(names[i]), amount * w);
				// The hit packet carries quantized weights, not rounded damage per channel.
				w = std::floor(std::clamp(w, 0.f, 15.96875f) * 32 + .5f) / 32;
			}
			float chance = scaled(base.chance + e.chance_base, e.chance);
			if (chance >= 2147483648.f) return false;
			float encoded = std::floor(std::clamp(base.critical + e.critical_base, 0.f, 32.f) * 127.96875f + .5f);
			float critical = scaled(encoded * .007814408279955387f, e.critical);
			float pellets = scaled(float(p.pellets), e.multishot);
			float rate = scaled(base.rate, e.rate);
			double reload = base.reload / double(std::max(.01f, 1 + e.reload));
			double magazine = std::max(1.f, std::round(scaled(base.magazine + e.magazine_base, e.magazine)));
			float consumption = scaled(1, e.consumption);
			float defense = reduction(armor);
			float fraction = chance - std::floor(chance);
			// Uniform 24-bit roll with inclusive comparison, except exactly integral chance.
			double upper = fraction > 0 ? std::min(1., (std::floor(double(fraction) * 16777216) + 1) / 16777216) : 0;
			double raw_mean = 0, health_mean = 0, crit_mean = 0;
			for (unsigned i = 0; i < 2; ++i)
			{
				double probability = i ? upper : 1 - upper;
				if (!probability) continue;
				unsigned tier = (unsigned(chance) & 255u) + i;
				float factor = std::max(0.f, 1 + (critical - 1) * tier);
				float hit = amount * factor;
				float raw = 0, health = 0;
				for (float weight : e.weights)
				{
					float value = hit * weight;
					raw += value;
					health += value > 1 && defense > 0 ? std::max(1.f, value * (1 - defense)) : value;
				}
				unsigned damage = unsigned(std::min(2147483520.f, std::floor(health + .5f)));
				state.outcomes.emplace_back(tier, probability, raw, damage);
				raw_mean += probability * raw;
				health_mean += probability * damage;
				crit_mean += probability * factor;
			}
			output.emplace_back("critical_chance", chance);
			output.emplace_back("critical_multiplier", critical);
			output.emplace_back("expected_critical_multiplier", crit_mean);
			output.emplace_back("multishot", pellets);
			output.emplace_back(
				"status_chance", scaled(base.status * p.pellets + e.status_base, e.status) * (1.f / p.pellets));
			output.emplace_back("status_damage_multiplier", scaled(1, e.status_damage));
			output.emplace_back("fire_rate", rate);
			output.emplace_back("reload_time", reload);
			output.emplace_back("magazine", magazine);
			output.emplace_back("ammo_per_trigger", consumption);
			output.emplace_back("armor_reduction", defense);
			output.emplace_back("expected_raw_damage_per_projectile", raw_mean);
			output.emplace_back("expected_target_damage_per_projectile", health_mean);
			output.emplace_back("expected_raw_damage_per_trigger", raw_mean * pellets);
			double shot = health_mean * pellets;
			output.emplace_back("expected_target_damage_per_trigger", shot);
			output.emplace_back("theoretical_burst_dps", shot * rate);
			double sustained = shot * rate;
			if (consumption > 0)
			{
				double shots = magazine / consumption;
				output.emplace_back("expected_triggers_per_magazine", shots);
				output.emplace_back("expected_target_damage_per_magazine", shot * shots);
				if (rate > 0) sustained = shot * shots / (shots / rate + reload);
			}
			output.emplace_back("theoretical_sustained_dps", sustained);
			return true;
		}
	} // namespace

	Answer calculate(Inputs const& inputs, Pin const& bases)
	{
		if (!inputs)
		{
			if (auto* fault = std::get_if<Fault>(&inputs.error())) return std::unexpected(*fault);
			BuildStats rejected;
			rejected.selection_error = std::get<std::string>(inputs.error());
			return rejected;
		}
		auto& data = *inputs;
		auto result = data.result;
		result.rules = "wf-direct/12; static rules, not live verified";
		auto* p = profile(result.target);
		if (!p)
		{
			result.excluded.emplace_back("No reviewed profile for this equipment");
			return result;
		}
		if (!bases) return std::unexpected(Fault::provider);
		auto found = bases->values.find(result.target);
		if (found == bases->values.end())
		{
			result.excluded.emplace_back("Official definition missing or no longer matches the reviewed profile");
			return result;
		}
		auto& base = found->second;
		result.source_digest = base.digest;
		bool is_frame = p->family == Family::frame;
		result.profile = is_frame ? "warframe" : "normal hitscan, body hits against neutral health";
		auto rank = data.gear.find(data.target)->second.rank;
		if (is_frame && !rank)
		{
			result.excluded.emplace_back("Warframe rank unknown");
			return result;
		}
		if (is_frame) result.excluded.emplace_back("Only reviewed abilities are included; no combat timeline");
		bool multi = false;
		for (auto mode : {Mode::selected, Mode::inactive, Mode::lower, Mode::upper})
		{
			auto& state = result.states.emplace_back();
			state.mode = mode;
			Effects e;
			if (!effects(data, base, result, state, e)) return std::unexpected(Fault::invalid);
			if (data.gear.contains(Role::frame)) multipliers(state.metrics, e);
			if (is_frame) frame(state.metrics, base, e, *rank);
			else
			{
				if (!weapon(state, base, e, data.armor)) return std::unexpected(Fault::invalid);
				multi |= scaled(float(p->pellets), e.multishot) > 1;
			}
			if (!data.bounds) break;
		}
		if (multi) result.excluded.emplace_back("Separate projectile health packets assumed");
		return result;
	}
} // namespace retinue::service::stats
