module;

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

export module retinue.wf.stock;
export import retinue.wf.inventory;
import retinue.connection;

namespace retinue::wf
{
	using Fields = warframe::player::Inventory;

	// Merge the two ordered item ranges as we encode. A cursor pins one
	// observation until acknowledgement; there is no concatenated stock copy.
	class Upload
	{
		std::shared_ptr<Fields const> stock_;
		std::shared_ptr<Account const> account_;
		std::string late_name_;
		std::shared_ptr<Publication const> source_;
		std::shared_ptr<std::string const> fields_;
		std::size_t source_at_{}, fields_at_{};
		Equipment::const_iterator current_;
		Fields::Stacks::const_iterator items_, recipes_;
		std::size_t gear_{}, upgrade_{};
		std::uint32_t part_{};
		bool final_{}, native_{};

	public:
		std::uint64_t sequence, baseline;
		Upload(InventoryPair const& pair, std::uint64_t acknowledged)
			: stock_(pair.stock), account_(pair.account), late_name_(pair.late_name), items_(stock_->items.begin()),
			  recipes_(stock_->recipes.begin()), native_(pair.native != 0), sequence(pair.revision()),
			  baseline(account_ ? pair.baseline->sequence : 0)
		{
			if (account_) current_ = baseline == acknowledged ? account_->equipment.end() : account_->equipment.begin();
			if (account_ && baseline != acknowledged) source_ = pair.baseline;
			if (account_) fields_ = pair.native_source;
			if (baseline == acknowledged && account_)
			{
				gear_ = account_->gear.size();
				if (account_->upgrades) upgrade_ = account_->upgrades->size();
			}
		}

		service::ObserveStock next(std::uint64_t acknowledged)
		{
			service::ObserveStock packet{sequence, part_, false, {}, baseline};
			std::size_t left = service::max_frame - 64;
			if (!part_ && account_)
			{
				packet.has_instances = baseline != acknowledged && account_->gear_status == GearStatus::complete;
				packet.has_upgrades = baseline != acknowledged && account_->upgrades.has_value();
				auto profile = account_->profile;
				if (!late_name_.empty()) profile.name = late_name_;
				if (native_)
				{
					profile.pending.clear();
					for (auto& [_, job] : stock_->pending) profile.pending.push_back(job.recipe);
				}
				std::size_t bytes = 128 + profile.name.size() + profile.region.size();
				bool valid = profile.pending.size() <= 256;
				for (auto& recipe : profile.pending)
				{
					valid &= !recipe.empty() && recipe.size() <= 1024 && !recipe.contains('\0');
					bytes += recipe.size() + 4;
				}
				if (valid && bytes <= left - 2048)
				{
					left -= bytes;
					packet.profile = std::move(profile);
				}
			}
			while (items_ != stock_->items.end() || recipes_ != stock_->recipes.end())
			{
				auto& key = recipes_ == stock_->recipes.end() ||
				                    (items_ != stock_->items.end() && items_->first < recipes_->first) ?
				                items_->first :
				                recipes_->first;
				if (key.size() + 20 > left) break;
				left -= key.size() + 20;
				std::uint64_t count{};
				if (items_ != stock_->items.end() && items_->first == key) count += items_++->second;
				if (recipes_ != stock_->recipes.end() && recipes_->first == key) count += recipes_++->second;
				packet.counts.emplace_back(key, count);
			}
			if (account_)
			{
				while (current_ != account_->equipment.end())
				{
					auto& [key, e] = *current_;
					if (key.size() + 36 > left) break;
					left -= key.size() + 36;
					packet.equipment.push_back({key, e.owned, e.xp, e.subsumed, e.incarnon, e.shards});
					++current_;
				}
				while (account_->upgrades && upgrade_ < account_->upgrades->size())
				{
					auto& row = (*account_->upgrades)[upgrade_];
					if (row.item.size() + 28 > left) break;
					left -= row.item.size() + 28;
					packet.upgrades.push_back(row);
					++upgrade_;
				}
				while (gear_ < account_->gear.size() && packet.instances.size() < 512 && account_->sizes[gear_] <= left)
				{
					left -= account_->sizes[gear_];
					packet.instances.push_back(account_->gear[gear_++]);
				}
			}
			auto slice = [&](std::string const& data, std::size_t& at, std::string& out)
			{
				if (at >= data.size() || left <= 8) return;
				auto n = std::min(data.size() - at, left - 8);
				out.assign(data, at, n);
				at += n;
				left -= n + 8;
			};
			if (source_) slice(source_->packed, source_at_, packet.inventory_source);
			if (fields_) slice(*fields_, fields_at_, packet.native_source);
			final_ = (!source_ || source_at_ == source_->packed.size()) &&
			         (!fields_ || fields_at_ == fields_->size()) && items_ == stock_->items.end() &&
			         recipes_ == stock_->recipes.end() &&
			         (!account_ || (gear_ == account_->gear.size() && current_ == account_->equipment.end() &&
									   (!account_->upgrades || upgrade_ == account_->upgrades->size())));
			packet.more = !final_;
			return packet;
		}

		bool accept(service::StockReceipt const& ack)
		{
			if (ack.sequence != sequence || ack.part != part_ || ack.published != final_) return false;
			++part_;
			return true;
		}
	};

	export class StockPublisher
	{
		std::optional<Upload> upload_;
		std::uint64_t committed_{}, acknowledged_{};

	public:
		std::optional<service::Operation> next(InventoryPair const& pair)
		{
			if (!pair.stock || !pair.baseline) return {};
			auto sequence = pair.revision();
			if (committed_ == sequence) return {};
			if (!upload_ || upload_->sequence != sequence) upload_.emplace(pair, acknowledged_);
			return upload_->next(acknowledged_);
		}

		bool accept(service::StockReceipt const& ack)
		{
			if (!upload_ || !upload_->accept(ack)) return false;
			if (ack.published)
			{
				committed_ = upload_->sequence;
				acknowledged_ = upload_->baseline;
				upload_.reset();
			}
			return true;
		}
	};
} // namespace retinue::wf
