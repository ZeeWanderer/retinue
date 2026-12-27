module;
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.warframe.stats.service;
import retinue.operations;

namespace retinue::service::stats
{
	namespace
	{
		using namespace std::literals;
		using Field = float Effects::*;
		struct Bonus
		{
			std::string_view key;
			unsigned rank;
			Field stat;
			float step;
		};
		constexpr Bonus frame_rules[]{{"AvatarHealthMaxMod", 10, &Effects::health, .090910003f},
			{"AvatarShieldMaxMod", 10, &Effects::shields, .090910003f},
			{"AvatarArmourMod", 10, &Effects::armor, .090910003f},
			{"AvatarPowerMaxMod", 5, &Effects::energy, .16666999f},
			{"Expert/AvatarPowerMaxModExpert", 10, &Effects::energy, .168181f},
			{"AvatarSprintSpeedMod", 5, &Effects::sprint, .05f},
			{"AvatarAbilityStrengthMod", 5, &Effects::strength, .05f},
			{"AvatarAbilityRangeMod", 5, &Effects::range, .075f},
			{"AvatarAbilityDurationMod", 5, &Effects::duration, .05f},
			{"AvatarAbilityEfficiencyMod", 5, &Effects::efficiency, .05f},
			{"DualStat/ConstitutionMod", 3, &Effects::duration, .07f}};
		struct Context
		{
			RequestData const& data;
			Base const& target;
			BuildStats& result;
			BuildStats::State& state;
			Effects& e;
			bool valid = true;
			float initial_combo = 0;
			std::optional<unsigned> outburst{};
			std::string outburst_id{};
			std::vector<std::string> combo_inputs{};

			std::string id(Role owner, std::string_view slot) const
			{
				return data.slots.find(owner)->second + "/" + std::string(slot);
			}

			// Source values are the inputs to the final stat formulas, before clamping and rounding.
			void contribution(std::string key, float value)
			{
				initial_combo += value;
				combo_inputs.push_back(key);
				state.sources.emplace_back(std::move(key)).metrics.emplace_back("initial_combo", value);
			}

			void record(std::string key, Effects const& before)
			{
				constexpr std::pair<Field, const char*> names[]{{&Effects::strength, "ability_strength"},
					{&Effects::range, "ability_range"}, {&Effects::duration, "ability_duration"},
					{&Effects::efficiency, "ability_efficiency"}, {&Effects::sprint, "sprint_speed"},
					{&Effects::health, "health"}, {&Effects::shields, "shield"}, {&Effects::armor, "armor"},
					{&Effects::energy, "energy"}, {&Effects::health_flat, "health_flat"},
					{&Effects::base, "base_damage"}, {&Effects::chance_base, "base_critical_chance"},
					{&Effects::critical_base, "base_critical_multiplier"},
					{&Effects::status_base, "base_status_chance"}, {&Effects::magazine_base, "base_magazine"},
					{&Effects::damage, "damage"}, {&Effects::chance, "critical_chance"},
					{&Effects::critical, "critical_multiplier"}, {&Effects::status, "status_chance"},
					{&Effects::status_damage, "status_damage"}, {&Effects::rate, "fire_rate"},
					{&Effects::magazine, "magazine"}, {&Effects::reload, "reload_speed"},
					{&Effects::multishot, "multishot"}, {&Effects::consumption, "ammo_per_trigger"}};
				auto& metrics = state.sources.emplace_back(std::move(key)).metrics;
				for (auto [field, name] : names)
					if (before.*field != e.*field) metrics.emplace_back(name, e.*field - before.*field);
				constexpr std::array elements{"heat", "cold", "electricity", "toxin"};
				for (unsigned i = heat; i <= toxin; ++i)
					if (before.weights[i] != e.weights[i])
						metrics.emplace_back(elements[i - heat], e.weights[i] - before.weights[i]);
			}

			void gap(std::string message)
			{
				if (state.mode != Mode::selected ||
					std::ranges::find(result.excluded, message) != result.excluded.end())
					return;
				result.excluded.push_back(std::move(message));
			}

			unsigned count(std::string key, unsigned cap, bool enabled = true, unsigned low = 0,
				std::optional<unsigned> fallback = {})
			{
				if (state.mode == Mode::selected)
				{
					auto owner = key.starts_with("warframe/") ? Role::frame :
					             key.starts_with("melee/")    ? Role::melee :
					                                            data.target;
					if (auto slot = data.slots.find(owner); slot != data.slots.end())
						key.replace(0, key.find('/'), slot->second);
					auto it = data.effects.find(key);
					unsigned selected = it == data.effects.end() ? fallback.value_or(0) : it->second;
					if (selected > cap || (!enabled && selected))
					{
						valid = false;
						return 0;
					}
					if (std::ranges::find(result.conditions, key, &BuildStats::Condition::key) ==
						result.conditions.end())
						result.conditions.emplace_back(key, cap, selected, enabled);
					return selected;
				}
				if (!enabled) return 0;
				if (state.mode == Mode::upper) return cap;
				return state.mode == Mode::lower ? low : fallback.value_or(0);
			}

			void channel(Channel kind, float amount)
			{
				if (!e.weights[kind] && kind >= heat && kind <= toxin) e.priority.push_back(kind);
				e.weights[kind] += amount;
			}

			bool weapon_mod(std::string_view path, unsigned rank)
			{
				auto family = target.profile->family;
				bool rifle = family == Family::rifle, pistol = family == Family::pistol,
					 shotgun = family == Family::shotgun;
				auto prefix = rifle ? "Rifle/"sv : pistol ? "Pistol/"sv : "Shotgun/"sv;
				if (!path.starts_with(prefix)) return false;
				auto key = path.substr(prefix.size());
				float n = float(rank + 1);
				auto scale = [&](Field stat, float step, unsigned limit = 5)
				{
					if (rank > limit) return false;
					e.*stat += step * n;
					return true;
				};
				constexpr std::pair<std::string_view, Channel> basic[]{{"WeaponFireDamageMod", heat},
					{"WeaponFreezeDamageMod", cold}, {"WeaponElectricityDamageMod", electricity},
					{"WeaponToxinDamageMod", toxin}};
				for (auto [name, kind] : basic)
					if (name == key && rank <= 5)
					{
						channel(kind, .15f * n);
						return true;
					}
				if (key == "WeaponDamageAmountMod")
					return scale(&Effects::damage, pistol ? .2f : .15f, shotgun ? 5 : 10);
				if (key == "WeaponCritChanceMod") return scale(&Effects::chance, rifle ? .25f : pistol ? .2f : .15f);
				if (key == "WeaponCritDamageMod") return scale(&Effects::critical, rifle ? .2f : .1f);
				if (key == "WeaponFireIterationsMod") return scale(&Effects::multishot, rifle ? .15f : .2f);
				if (key == "WeaponFireRateMod") return scale(&Effects::rate, rifle ? .1f : pistol ? .12f : .15f);
				if (key == "WeaponReloadSpeedMod") return scale(&Effects::reload, rifle ? .05f : pistol ? .08f : .1f);
				if (key == "WeaponClipMaxMod") return scale(&Effects::magazine, shotgun ? .1f : .05f);
				if (key == "WeaponStunChanceMod") return scale(&Effects::status, .15f);
				if (rank <= 10 && key.starts_with("Expert/"))
				{
					if (pistol && key == "Expert/WeaponCritChanceModBeginnerExpert")
						return scale(&Effects::chance, .17f, 10);
					if (pistol && key == "Expert/PrimedWeaponCritDamageMod") return scale(&Effects::critical, .1f, 10);
					if (shotgun && key == "Expert/WeaponDamageAmountModExpert")
						return scale(&Effects::damage, .15f, 10);
					if ((shotgun && key == "Expert/WeaponElectricityDamageModExpert") ||
						(pistol && key == "Expert/PrimedWeaponElectricityDamageMod"))
						channel(electricity, .15f * n);
					else if (pistol && key == "Expert/WeaponFireDamageModExpert") channel(heat, .15f * n);
					else if (shotgun && key == "Expert/WeaponFreezeDamageModExpert") channel(cold, .15f * n);
					else return false;
					return true;
				}
				if (rank <= 3 && key == (rifle     ? "DualStat/PoisonEventRifleMod" :
											pistol ? "DualStat/PoisonEventPistolMod" :
													 "DualStat/PoisonEventShotgunMod"))
				{
					channel(toxin, .15f * n);
					return scale(&Effects::status, .15f);
				}
				if (rank <= 3 && rifle && key == "DualStat/RadiationReloadRifleMod")
				{
					channel(radiation, .15f * n);
					return scale(&Effects::reload, .1f);
				}
				if (rank <= 3 && shotgun && key == "DualStat/MagneticFireRateShotgunMod")
				{
					channel(magnetic, .15f * n);
					return scale(&Effects::rate, .1f);
				}
				if ((rifle && key == "DualStat/CorruptedCritRateFireRateRifle") ||
					(shotgun && key == "DualStat/CorruptedCritChanceFireRateShotgun"))
					return scale(&Effects::chance, .33333001f) && scale(&Effects::rate, -.033300001f);
				if (pistol && key == "DualStat/CorruptedFireRateDamagePistol")
					return scale(&Effects::rate, .15f) && scale(&Effects::damage, -.025f);
				if (pistol && key == "DualStat/GrinderMod")
					return scale(&Effects::rate, .1f) && scale(&Effects::multishot, .1f);
				if ((pistol && key == "PistolStatusDamageDuoMod") || (shotgun && key == "ShotgunStatusDamageDuoMod"))
					return scale(&Effects::status_damage, .15f) &&
					       scale(pistol ? &Effects::reload : &Effects::magazine, .1f);
				if (rank <= 10 && key == "WeaponFireIterationsSPMod")
				{
					auto stacks = count(rifle  ? "weapon/galvanized-chamber" :
										pistol ? "weapon/galvanized-diffusion" :
												 "weapon/galvanized-hell",
						rifle ? 5 : 4);
					e.multishot += (rifle ? .072729997f : .1f) * n;
					e.multishot += (pistol ? .027272699f : .02727f) * n * float(stacks);
					return true;
				}
				if (key == "WeaponStatusChanceSPMod")
				{
					gap("Galvanized per-status damage is excluded");
					return scale(&Effects::status, shotgun ? .072729997f : .072727002f, 10);
				}
				return rank <= 3 && key == (rifle ? "WeaponNoiseReductionMod" : "WeaponRecoilReductionMod");
			}

			bool mod(Role role, std::string_view path, unsigned rank, std::string const& source)
			{
				constexpr auto mods = "/Lotus/Upgrades/Mods/"sv;
				constexpr auto arcanes = "/Lotus/Upgrades/CosmeticEnhancers/Offensive/"sv;
				if (rank > 10) return false;
				float n = float(rank + 1);
				if (rank <= 5 && path.starts_with(arcanes))
				{
					auto key = path.substr(arcanes.size());
					if (role == Role::frame && key == "GolemArcanePistolSpeedOnCrit")
						e.rate += .2f * n * count("warframe/arcane-velocity", 1, data.target == Role::secondary);
					else if (role == Role::frame && key == "AbilityHeatProcsGiveCritChance")
						e.chance += .01f * n * count("warframe/arcane-hot-shot", 50, data.target == Role::secondary);
					else if (role == Role::primary && key == "StatusAndAmmoEfficiencyOnWeakpointHit")
					{
						auto active = count("weapon/primary-crux", 10);
						e.status += .05f * n * active;
						e.consumption -= .01f * n * active;
					}
					else if (role == Role::secondary && key == "MultishotForCombo")
					{
						if (outburst) return false;
						outburst = rank;
						outburst_id = source;
					}
					else if (role == Role::melee && key == "PermaComboOnFinisher")
						contribution(source, n * count("melee/melee-crescendo", (240 + rank) / (rank + 1)));
					else return false;
					return true;
				}
				if (!path.starts_with(mods))
					return path == "/Lotus/Powersuits/Cowgirl/GunFuPvPAugmentCard" && role == Role::frame && rank <= 3;
				auto key = path.substr(mods.size());
				if (role == Role::melee && rank <= 3)
				{
					if (key == "Melee/DualStat/CorruptedHeavyDamageChargeSpeedMod") contribution(source, 7.5f * n);
					else if (key == "Melee/WeaponMeleeStealthLethalMod") contribution(source, 4 * n);
					else return false;
					return true;
				}
				if (role != Role::frame) return role == data.target && weapon_mod(key, rank);
				if (key == "Sets/Umbra/WarframeUmbraModC")
				{
					e.strength += .04f * n;
					gap("Umbral set amplification and Tau resistance are excluded");
					return true;
				}
				if (key == "Aura/PlayerEnergyHealthRegenAuraMod" && rank <= 5) return true;
				if (!key.starts_with("Warframe/")) return false;
				key.remove_prefix(9);
				if (key == "DualStat/CorruptedPowerEfficiencyWarframe")
				{
					e.strength += .09f * n;
					e.efficiency -= .05f * n;
					return true;
				}
				for (auto& rule : frame_rules)
					if (key == rule.key && rank <= rule.rank)
					{
						e.*rule.stat += rule.step * n;
						return true;
					}
				return key == "AvatarInvulnOnRollMod" || key == "AvatarPickupBonusMod";
			}

			void evolutions(Loadout const& source, Role role)
			{
				auto& choices = source.evolutions;
				if (choices.empty()) return;
				constexpr std::array limits = {'0', '1', '2', '2'};
				std::array<char, 4> t{};
				if (choices.size() > t.size()) return gap("Unresolved Incarnon choices: " + source.definition);
				for (unsigned i = 0; i < choices.size(); ++i)
				{
					if (choices[i] < '0' || choices[i] > limits[i])
						return gap("Unresolved Incarnon choices: " + source.definition);
					t[i] = choices[i];
				}
				if (!t[1]) return;
				auto before = e;
				auto trace = [&](unsigned stage)
				{
					if (t[stage - 1]) record(id(role, "evolution-" + std::to_string(stage)), before);
					before = e;
				};
				if (role == Role::melee && source.definition == "/Lotus/Weapons/Tenno/Melee/Dagger/CeramicDagger")
				{
					if (t[1] == '0')
						contribution(id(role, "evolution-2"),
							count("melee/gun-and-blade", 100, data.gear.contains(Role::primary)));
					else gap("Ceramic Dagger evolution II/B is excluded");
					if (t[2] == '1') contribution(id(role, "evolution-3"), 20);
					else if (t[2] == '2') gap("Melee-kill firearm reload is excluded");
				}
				else if (role == data.target &&
						 source.definition == "/Lotus/Weapons/Tenno/Pistols/PrimeVasto/PrimeVastoPistol")
				{
					e.base += 24;
					bool primary = data.gear.contains(Role::primary);
					if (t[1] == '0')
					{
						if (state.mode == Mode::selected)
						{
							auto key = id(role, "lone-gun");
							if (data.effects.contains(key)) valid = false;
							result.conditions.emplace_back(key, 1, unsigned(!primary), !primary, true);
							if (primary) gap("Lone Gun requires an empty primary slot");
						}
						if (!primary)
						{
							e.base += 40;
							e.magazine_base += 14;
						}
					}
					else if (count("weapon/deathtrap-trigger", 1, primary))
					{
						e.chance_base += .3f;
						e.critical_base += .8f;
					}
					trace(2);
					if (t[2] == '0') e.magazine_base += 6;
					trace(3);
					if (t[3] == '0') e.chance_base += .18f;
					if (t[3] == '1')
					{
						e.chance_base += .1f;
						e.status_base += .1f;
					}
					if (t[3] == '2') e.consumption -= count("weapon/reapers-plenty", 1);
					trace(4);
				}
				else if (role == data.target &&
						 (source.definition == "/Lotus/Weapons/Tenno/Shotgun/PrimeBoar" ||
							 source.definition == "/Lotus/Weapons/Tenno/Shotgun/FullAutoShotgun"))
				{
					e.base += t[1] == '0' ? 10 + 14 * count("weapon/boar-empty-reload-damage", 1) : 16;
					trace(2);
					if (t[2] == '0') e.reload += count("weapon/boar-empty-reload-speed", 1);
					trace(3);
					if (t[3] == '0') e.status_base += .96f;
					if (t[3] == '1')
					{
						e.chance_base += .2f;
						e.critical_base += .5f;
					}
					if (t[3] == '2')
					{
						e.chance_base += .1f;
						e.status_base += .48f;
					}
					trace(4);
				}
				else gap("Unreviewed Incarnon choices: " + source.definition);
			}

			std::optional<unsigned> ability_rank(Loadout const& loadout, std::string const& ability)
			{
				auto rank = loadout.ability_ranks.find(ability);
				if (rank != loadout.ability_ranks.end() && rank->second <= 3) return rank->second;
				if (loadout.rank == 30) return 3;
				gap("Unknown ability rank: " + ability);
				return {};
			}

			void frame(Loadout const& source)
			{
				auto before = e;
				if (source.definition == "/Lotus/Powersuits/Cowgirl/MesaPrime" ||
					source.definition == "/Lotus/Powersuits/Cowgirl/Cowgirl")
				{
					if (data.target == Role::secondary)
					{
						if (target.profile->dual) e.rate += .15f;
						else e.reload += .25f;
					}
					if (!data.gear.contains(Role::melee)) e.health_flat += 50;
				}
				else gap("Warframe passive not evaluated");
				record(id(Role::frame, "passive"), before);
				constexpr auto topaz =
					"/Lotus/Upgrades/Invigorations/ArchonCrystalUpgrades/ArchonCrystalUpgradeWeaponCritBoostFromHeat"sv;
				for (unsigned i = 0; i < source.shards.size(); ++i)
				{
					auto& shard = source.shards[i];
					if (shard.starts_with(topaz) &&
						(shard.size() == topaz.size() || shard.substr(topaz.size()) == "Mythic"))
					{
						float bonus = (shard.size() == topaz.size() ? .01f : .015f) *
						              count("warframe/topaz-heat-kills", 50, data.target == Role::secondary);
						e.chance += bonus;
						auto slot =
							source.shard_slots.empty() ? "shard-" + std::to_string(i + 1) : source.shard_slots[i];
						auto& row = state.sources.emplace_back(id(Role::frame, slot));
						if (bonus) row.metrics.emplace_back("critical_chance", bonus);
					}
					else gap("Unreviewed shard: " + shard);
				}
				for (auto& ability : source.abilities)
				{
					if (ability != "/Lotus/Powersuits/Devourer/Abilities/DevourerConsumeAbility")
					{
						gap("Unreviewed ability: " + ability);
						continue;
					}
					auto rank = ability_rank(source, ability);
					if (!rank) continue;
					constexpr float viral_by_rank[]{.4f, .5f, .6f, .75f};
					float bonus = viral_by_rank[*rank] * .6f * std::max(0.f, 1 + e.strength);
					float seconds = (10 + 5 * *rank) * std::max(0.f, 1 + e.duration);
					state.metrics.emplace_back("nourish.viral", bonus);
					state.metrics.emplace_back("nourish.seconds", seconds);
					auto& row = state.sources.emplace_back(id(Role::frame, "ability-override"));
					row.metrics.emplace_back("rank", *rank);
					if (source.replaced_slot) row.metrics.emplace_back("replaced_slot", *source.replaced_slot);
					if (count("warframe/nourish", 1, data.target != Role::frame))
					{
						channel(viral, bonus);
						row.metrics.emplace_back("viral", bonus);
					}
				}
				auto slot = target.molecular_prime_slot;
				if (slot && slot != source.replaced_slot)
				{
					e.molecular_prime_rank =
						ability_rank(source, "/Lotus/Powersuits/AntiMatter/Abilities/MolecularPrimeAbility");
					if (e.molecular_prime_rank)
						state.sources.emplace_back(id(Role::frame, "ability-" + std::to_string(*slot + 1)))
							.metrics.emplace_back("rank", *e.molecular_prime_rank);
				}
			}

			void combo()
			{
				auto key = id(Role::melee, "combo");
				auto initial = std::clamp(initial_combo, 0.f, 220.f);
				float hits = count("melee/combo", 220, true, unsigned(initial), unsigned(initial));
				// Initial combo can be fractional; only an explicit count consumes it.
				if (state.mode != Mode::upper && (state.mode != Mode::selected || !data.effects.contains(key)))
					hits = initial;
				auto tier = unsigned(hits / 20);
				auto& source = state.sources.emplace_back(key, std::move(combo_inputs));
				source.metrics.emplace_back("initial_combo", initial);
				source.metrics.emplace_back("combo", hits);
				source.metrics.emplace_back("multiplier", tier + 1);
				state.metrics.emplace_back("combo.hits", hits);
				if (!outburst) return;
				constexpr float scale[] = {.05f, .07f, .09f, .12f, .16f, .2f};
				auto amount =
					count("weapon/secondary-outburst", 1, true, 1) * float(tier ? tier + 1 : 0) * scale[*outburst];
				e.chance += amount;
				e.critical += amount;
				auto& arcane = state.sources.emplace_back(outburst_id);
				arcane.depends_on.push_back(std::move(key));
				arcane.metrics.emplace_back("critical_chance", amount);
				arcane.metrics.emplace_back("critical_multiplier", amount);
			}

			void apply()
			{
				for (auto& [role, item] : data.gear)
				{
					if (role != data.target && role != Role::frame && role != Role::melee)
					{
						if (!item.upgrades.empty()) gap("Context weapon upgrades are excluded");
						continue;
					}
					if (role == Role::melee && item.definition != "/Lotus/Weapons/Tenno/Melee/Dagger/CeramicDagger")
					{
						gap("Unreviewed melee combo profile");
						continue;
					}
					for (auto& upgrade : item.upgrades)
					{
						auto slot = item.upgrade_slots.find(upgrade.slot);
						auto key = id(role,
							slot == item.upgrade_slots.end() ? "slot-" + std::to_string(upgrade.slot) : slot->second);
						auto before = e;
						if (!upgrade.rank || !mod(role, upgrade.item, *upgrade.rank, key))
							gap("Unreviewed upgrade, family or rank: " + upgrade.item);
						else if (role != Role::melee && key != outburst_id) record(std::move(key), before);
					}
					evolutions(item, role);
					if (role == Role::frame) frame(item);
				}
				auto melee = data.gear.find(Role::melee);
				if (melee != data.gear.end() &&
					melee->second.definition == "/Lotus/Weapons/Tenno/Melee/Dagger/CeramicDagger")
					combo();
				else if (outburst) gap("Secondary Outburst needs a reviewed melee combo profile");
				std::set<std::string> sources;
				for (auto& row : state.sources)
					if (!sources.insert(row.key).second) valid = false;
			}
		};
	} // namespace

	bool effects(RequestData const& data, Base const& target, BuildStats& result, BuildStats::State& state, Effects& e)
	{
		Context context{data, target, result, state, e, true, 0, {}};
		context.apply();
		if (state.mode == Mode::selected)
			for (auto& [key, _] : data.effects)
				if (std::ranges::find(result.conditions, key, &BuildStats::Condition::key) == result.conditions.end())
					return false;
		return context.valid;
	}
} // namespace retinue::service::stats
