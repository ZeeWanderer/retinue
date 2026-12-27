module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.app;
import :snapshot_p;
import retinue.session.service;
import retinue.protocol.mutation;

namespace retinue::wfgui
{
	using namespace service;

	void PlanModel::cancel()
	{
		request.cancel();
		solving = false;
		requested_build.reset();
		calculation.reset();
		error.set("");
		busy.set(false);
	}

	bool PlanModel::pending() const
	{
		return request.pending() || card_read.pending() || identity.pending() || plan_read.pending() ||
		       baseline_read.pending();
	}

	ui::Scroll& PlanModel::viewport()
	{
		if (draft()) return editor;
		if (tab() == PlannerTab::groups) return group() ? detail : groups;
		auto& browser = tab() == PlannerTab::equipment ? equipment : discover;
		if (picking_item()) return browser.list;
		auto expanded = tab() == PlannerTab::equipment ? bool(gear()) : bool(preview());
		return expanded ? browser.detail : browser.content;
	}

	void PlanModel::clear_group()
	{
		baseline_read.cancel();
		baseline_at = {};
		baseline_name.set("");
		detail_at = {};
		group.set(nullptr);
		clear_analysis();
		listed_plan = 0;
		invalidate_plan(0);
		page.set(MemberPage::current);
		show_options.set(false);
		selected.set("");
		detail.set(0);
	}

	void PlanModel::send(Operation op, bool desktop)
	{
		if (writing) return;
		cancel();
		bool write = std::holds_alternative<EditBuild>(op);
		auto until = Time::clock::now() + std::chrono::seconds(45);
		auto status = desktop ? request.start_desktop(std::move(op), until) : request.start(std::move(op), until);
		writing = write && bool(status);
		busy.set(bool(status));
		if (!status) error.set(std::string(status.error().operation));
	}

	void PlanModel::show(PlannerTab target)
	{
		if (writing || draft() || tab() == target) return;
		cancel();
		tab.set(target);
		resume();
	}

	void PlanModel::resume()
	{
		if (request.pending() || draft()) return;
		if (tab() == PlannerTab::groups && !current.empty() && !group()) open(current, requested_member);
		if (tab() == PlannerTab::equipment && equipment.item->owned && !configs()) load_configs();
		if (tab() == PlannerTab::discover && !picking_item() && !results() && !preview()) search();
	}

	void PlanModel::browse_account()
	{
		if (writing || draft()) return;
		cancel();
		stop_login();
		tab.set(PlannerTab::discover);
		all_equipment.set(true);
		scope.set(Scope::mine);
		discover.item.set({});
		discover.content.set(0);
		saved.set("");
		title.set("");
		results.set(nullptr);
		preview.set(nullptr);
	}

	void PlanModel::browse(PlannerTab target, BuildItem item)
	{
		if (writing || draft()) return;
		cancel();
		saved.set("");
		bool from_group = tab() == PlannerTab::groups && group() && group()->info.definition == item.id;
		tab.set(target);
		if (target == PlannerTab::equipment)
		{
			baseline_copy = from_group ? group()->baseline : "";
			choice.reset();
			equipment.item.set(std::move(item));
			equipment.content.set(0);
			configs.set(nullptr);
			gear.set(nullptr);
			config.set(nullptr);
			if (equipment.item->owned) load_configs();
		}
		else
		{
			if (all_equipment()) scope.set(Scope::everyone);
			all_equipment.set(false);
			discover.item.set(std::move(item));
			discover.content.set(0);
			title.set("");
			results.set(nullptr);
			preview.set(nullptr);
			search();
		}
	}

	void PlanModel::back()
	{
		if (writing) return;
		cancel();
		if (draft())
		{
			draft.set(nullptr);
			reconcile();
			resume();
			return;
		}
		saved.set("");
		if (tab() == PlannerTab::groups)
		{
			if (show_options())
			{
				show_options.set(false);
				reconcile();
				return;
			}
			open("");
		}
		else if (tab() == PlannerTab::equipment)
		{
			baseline_copy.clear();
			choice.reset();
			if (gear())
			{
				config.set(nullptr);
				gear.set(nullptr);
			}
			else
			{
				equipment.item.set({});
				configs.set(nullptr);
			}
		}
		else if (preview())
		{
			preview.set(nullptr);
			if (all_equipment() || !results()) discover.item.set({});
		}
		else
		{
			if (all_equipment()) scope.set(Scope::everyone);
			all_equipment.set(false);
			discover.item.set({});
			results.set(nullptr);
		}
	}

	void PlanModel::open(std::string id, std::string member)
	{
		if (writing) return;
		cancel();
		clear_group();
		saved.set("");
		tab.set(PlannerTab::groups);
		current = std::move(id);
		requested_member = std::move(member);
		if (!current.empty()) send(ReadBuilds{current, {}});
	}

	void PlanModel::select(std::string member)
	{
		if (writing || draft() || selected() == member) return;
		cancel();
		selected.set(std::move(member));
		clear_analysis();
		if (page() == MemberPage::statistics || (page() == MemberPage::planned && !fit()))
			page.set(MemberPage::current);
	}

	void PlanModel::edit(BuildEdit kind, std::string member)
	{
		if (busy() || draft()) return;
		auto d = std::make_shared<BuildDraft>();
		d->kind = kind;
		d->member = std::move(member);
		if (kind == BuildEdit::create)
		{
			auto& item = equipment.item();
			d->definition = item.id;
			d->title = "New group for " + item.name;
			name.set(item.name);
			if (gear()) d->baseline = gear()->baseline;
		}
		else
		{
			if (!group()) return;
			auto& g = group()->info;
			d->destinations.push_back({g.id, g.revision, g.name, g.definition, g.members, {}});
			if (kind == BuildEdit::rename) d->title = "Rename group";
			else if (kind == BuildEdit::erase) d->title = "Delete " + g.name + " and its saved builds?";
			else
			{
				auto& entries = group()->members;
				auto row = std::ranges::find(entries, d->member, &SavedMember::id);
				if (kind != BuildEdit::remove_member || row == entries.end()) return;
				d->title = "Remove " + row->name + " from " + g.name + "?";
			}
			name.set(g.name);
		}
		destination.set(kind == BuildEdit::create ? "" : group()->info.id);
		use_baseline.set(true);
		editor.set(0);
		error.set("");
		draft.set(d);
	}

	void PlanModel::add(Builds const& list, bool baseline)
	{
		if (busy() || draft()) return;
		auto d = std::make_shared<BuildDraft>();
		d->kind = baseline ? BuildEdit::baseline : BuildEdit::put_member;
		d->title = baseline ? "Set equipment baseline" : "Add build to group";
		bool local = tab() == PlannerTab::equipment;
		auto& item = local ? equipment.item() : discover.item();
		d->definition = item.id;
		if (local && gear() && !gear()->baseline.empty() && (baseline || config()))
		{
			d->baseline = gear()->baseline;
			if (!baseline)
			{
				d->member = gear()->member_id;
				d->document = gear()->member;
			}
		}
		else if (!local && preview() && !baseline)
		{
			d->member = preview()->build.member_id;
			d->document = preview()->build.member;
		}
		else return;
		std::string target;
		for (auto& g : list.groups)
			if (g.definition == item.id)
			{
				d->destinations.push_back({g.id, g.revision, g.name, g.definition, g.members, {}});
				if (target.empty() || g.id == current) target = g.id;
			}
		name.set(item.name);
		destination.set(target);
		use_baseline.set(true);
		editor.set(0);
		error.set("");
		draft.set(d);
	}

	bool PlanModel::changed(Builds::Group const& info, Cursor at) const
	{
		auto& index = directory();
		if (!index || (at.epoch == index->cursor.epoch && at.revision >= index->cursor.revision)) return false;
		auto it = std::ranges::find(index->groups, info.id, &Builds::Group::id);
		return it == index->groups.end() || it->revision != info.revision;
	}

	bool PlanModel::superseded() const
	{
		if (auto& d = draft())
		{
			if (destination().empty()) return false;
			auto it = std::ranges::find(d->destinations, destination(), &Builds::Group::id);
			return it == d->destinations.end() ||
			       changed(
					   *it, d->kind == BuildEdit::put_member || d->kind == BuildEdit::baseline ? Cursor{} : detail_at);
		}
		return show_options() && group() && changed(group()->info, detail_at);
	}

	void PlanModel::reconcile()
	{
		auto& index = directory();
		if (!index || writing || current.empty()) return;
		if (group() && !changed(group()->info, detail_at))
		{
			if (detail_at.epoch != index->cursor.epoch || detail_at.revision < index->cursor.revision)
			{
				detail_at = index->cursor;
				auto row = std::ranges::find(index->groups, current, &Builds::Group::id);
				if (row->plan_stamp != listed_plan)
				{
					listed_plan = row->plan_stamp;
					if (solving) solve_changed = true;
					if (listed_plan != wanted_plan || !listed_plan) invalidate_plan(listed_plan);
				}
			}
			return;
		}
		if (group())
		{
			if (tab() == PlannerTab::groups && request.pending()) cancel();
			clear_analysis();
			listed_plan = 0;
			invalidate_plan(0);
			page.set(MemberPage::current);
			// Keep the original revision and the user's input together until they
			// leave the editor. Never apply a draft to a replacement document.
			if (draft() || show_options()) return;
			requested_member = selected();
			clear_group();
		}
		else if (request.pending() || draft()) return;
		if (std::ranges::find(index->groups, current, &Builds::Group::id) == index->groups.end())
		{
			saved.set("");
			current.clear();
			requested_member.clear();
			if (tab() == PlannerTab::groups) error.set("This group was deleted in another window.");
		}
		else if (active && tab() == PlannerTab::groups) send(ReadBuilds{current, {}});
	}

	void PlanModel::submit()
	{
		if (busy() || !draft() || superseded()) return;
		auto& d = *draft();
		bool create = destination().empty();
		auto kind = create ? BuildEdit::create : d.kind;
		EditBuild op{mutation_id(), destination(), 0, kind, {}, {}, d.member, d.document};
		if (create || kind == BuildEdit::rename)
		{
			auto first = name().find_first_not_of(" \r\n\t");
			if (first == std::string::npos || name().size() > 256)
			{
				error.set("Enter a group name (up to 256 bytes)");
				return;
			}
			op.name = name().substr(first, name().find_last_not_of(" \r\n\t") - first + 1);
		}
		if (create)
		{
			op.id = mutation_id();
			op.definition = d.definition;
			if (use_baseline() || d.kind == BuildEdit::baseline) op.initial_baseline = d.baseline;
		}
		else
		{
			auto it = std::ranges::find(d.destinations, destination(), &Builds::Group::id);
			if (it == d.destinations.end()) return;
			op.revision = it->revision;
			if (kind == BuildEdit::baseline) op.document = d.baseline;
		}
		send(std::move(op));
	}

	void PlanModel::save_options()
	{
		if (!group() || busy() || superseded()) return;
		auto encoded = snapshot::encode(*group(), options());
		if (!encoded)
		{
			error.set("Enter a whole Forma limit from 0 to 65535, or leave it blank.");
			return;
		}
		auto& info = group()->info;
		send(EditBuild{mutation_id(), info.id, info.revision, BuildEdit::options, {}, {}, {}, std::move(*encoded)});
	}

	void PlanModel::refresh()
	{
		if (!identity.pending()) checked = false;
		if (wanted_plan && !plan_read.pending()) plan_due = true;
		baseline_read.cancel();
		baseline_name.set("");
		baseline_at = {};
		equipment_at = {};
		copies_at = {};
	}

	void PlanModel::reconcile_equipment(Arsenal const& catalog)
	{
		if (equipment_at == catalog.cursor) return;
		equipment_at = catalog.cursor;
		auto update = [&](PlannerBrowse& browser, bool local)
		{
			if (browser.item->id.empty()) return;
			auto it = std::ranges::find(catalog.items, browser.item->id, &Arsenal::Item::id);
			if (it != catalog.items.end()) browser.item.set({it->id, it->name, it->category, it->owned});
			else if (local) browser.item.set({});
		};
		update(discover, false);
		bool changed = copies_at != catalog.instances;
		copies_at = catalog.instances;
		if (equipment.item->id.empty()) return;
		auto owned = equipment.item->owned;
		update(equipment, true);
		if (!changed && owned == equipment.item->owned && !equipment.item->id.empty()) return;
		// The list and detail refer to the same inventory. Only the copy and
		// optional configuration key can survive replacement of that inventory.
		if (tab() == PlannerTab::equipment) cancel();
		configs.set(nullptr);
		gear.set(nullptr);
		config.set(nullptr);
		if (!equipment.item->owned) choice.reset();
		else if (tab() == PlannerTab::equipment) load_configs();
	}

	std::string copy_label(std::string const& instance, std::string const& custom_name)
	{
		// Count trailing UTF-8 characters, not bytes. Copies often share a long prefix.
		auto start = instance.size();
		for (unsigned n = 0; start && n < 6;)
			if ((instance[--start] & 0xc0) != 0x80) ++n;
		return std::format("{} ({})", custom_name.empty() ? "Copy" : custom_name, instance.substr(start));
	}

	void PlanModel::advance_baseline(Time now)
	{
		auto& g = group();
		if (!active || !epoch || tab() != PlannerTab::groups || !g || g->baseline.empty())
		{
			if (baseline_read.pending())
			{
				baseline_read.cancel();
				baseline_at = {};
			}
			return;
		}
		if (baseline_at != instances_at)
		{
			baseline_read.cancel();
			baseline_name.set("");
			baseline_at = instances_at;
			if (!baseline_at.revision) return;
			if (auto& data = configs(); data && data->cursor == baseline_at && equipment.item->id == g->info.definition)
			{
				for (auto& row : data->rows)
					if (row.key.instance == g->baseline) return (void)baseline_name.set(row.custom_name);
			}
			// A saved baseline has no live name. Resolve just the label, independently of group actions.
			std::string filter = "id=\"";
			for (char c : g->baseline)
			{
				if (c == '"' || c == '\\') filter += '\\';
				filter += c;
			}
			filter += '"';
			ReadDataset read{"instances", std::move(filter), {"id", "item", "name"}, {}, false, 0, 1, baseline_at};
			(void)baseline_read.start(std::move(read), now + std::chrono::seconds(30));
		}
		if (!baseline_read.pending()) return;
		auto reply = baseline_read.take(now);
		if (!reply || !*reply || !**reply) return;
		auto* list = std::get_if<DatasetPage>(&***reply);
		if (!list || list->cursor != baseline_at || list->rows.size() != 1) return;
		auto& row = list->rows.front();
		if (row.size() != 3) return;
		auto* id = std::get_if<std::string>(&row[0]);
		auto* item = std::get_if<std::string>(&row[1]);
		auto* name = std::get_if<std::string>(&row[2]);
		if (id && *id == g->baseline && item && *item == g->info.definition && name) baseline_name.set(*name);
	}

	void PlanModel::load_configs(unsigned offset)
	{
		auto& id = equipment.item->id;
		if (id.empty() || writing) return;
		if (id.find_first_of("\"\\") != std::string::npos)
		{
			error.set("Unsupported equipment identifier");
			return;
		}
		config_offset = offset;
		if (!offset) config_at = copies_at;
		ReadDataset read{"equipment_choices", "item=\"" + id + "\"",
			{"instance", "index", "name", "upgrades", "custom_name"}, "instance", false, offset, ConfigPage::limit, {}};
		if (config_at.revision) read.expected = config_at;
		send(std::move(read));
	}

	void PlanModel::accept_configs(DatasetPage const& list)
	{
		if (list.cursor.epoch != epoch || (config_at.revision && list.cursor != config_at))
			return (void)error.set("Equipment changed. Refresh copies.");
		if (config_offset > list.total || list.rows.size() != std::min(ConfigPage::limit, list.total - config_offset))
			return (void)error.set("Invalid equipment page");
		config_at = list.cursor;
		auto data = std::make_shared<ConfigPage>();
		data->cursor = list.cursor;
		data->offset = config_offset;
		data->total = list.total;
		for (auto& row : list.rows)
		{
			if (row.size() != 5) return (void)error.set("Invalid equipment choice");
			auto* id = std::get_if<std::string>(&row[0]);
			auto* index = std::get_if<std::uint64_t>(&row[1]);
			auto* label = std::get_if<std::string>(&row[2]);
			auto* count = std::get_if<std::uint64_t>(&row[3]);
			auto* custom = std::get_if<std::string>(&row[4]);
			if (!id || id->empty() || !label || !custom) return (void)error.set("Invalid equipment choice");
			if (index && *index < 32 && count)
				data->rows.push_back({{list.cursor, *id, unsigned(*index)},
					label->empty() ? std::format("Config {}", *index + 1) : *label, unsigned(*count), *custom});
			else if (std::holds_alternative<std::monostate>(row[1]) && std::holds_alternative<std::monostate>(row[3]))
				data->rows.push_back({{list.cursor, *id, {}}, "No configurations", 0, *custom});
			else return (void)error.set("Invalid equipment choice");
		}

		// A group saves a copy, not a configuration. Once opened, a refresh
		// must find the exact configuration too, even if it moved to another page.
		auto match = data->rows.end();
		if (!configs() && (choice || !baseline_copy.empty()))
		{
			match = std::ranges::find_if(data->rows,
				[&](Config const& row)
				{
					if (!choice) return row.key.instance == baseline_copy;
					return row.key.instance == choice->instance && row.key.snapshot == choice->snapshot;
				});
			if (match == data->rows.end())
			{
				if (config_offset + list.rows.size() < list.total)
					return load_configs(config_offset + ConfigPage::limit);
				error.set(choice ? "The selected copy or configuration is no longer available." :
								   "The saved baseline copy is no longer available.");
				choice.reset();
			}
			baseline_copy.clear();
		}
		equipment.content.set(0);
		configs.set(data);
		if (match != data->rows.end()) load_gear(*match);
	}

	void PlanModel::load_gear(Config const& c)
	{
		if (writing || draft() || !configs() || configs()->cursor != c.key.expected) return;
		choice = c.key;
		send(c.key);
	}

	void PlanModel::forget_private()
	{
		if (scope() == Scope::everyone) return;
		if (!writing) cancel();
		if (all_equipment())
		{
			discover.item.set({});
			scope.set(Scope::mine);
			title.set("");
		}
		else scope.set(Scope::everyone);
		query = {};
		results.set(nullptr);
		preview.set(nullptr);
		if (tab() == PlannerTab::discover && !writing) draft.set(nullptr);
		discover.content.set(0);
	}

	void PlanModel::connect(Session action)
	{
		if (writing || identity.pending() || draft()) return;
		OverframeSession op{action, action == Session::sign_out ? profile->account : 0};
		if (action == Session::sign_out) forget_private();
		checked = true;
		account_error.set("");
		auto until = Time::clock::now() + std::chrono::seconds(action == Session::sign_in ? 185 : 32);
		if (identity.start_desktop(op, until)) connecting.set(action);
		else account_error.set("Cannot reach Overframe sign-in");
	}

	void PlanModel::stop_login()
	{
		identity.cancel();
		connecting.set({});
		checked = false;
	}

	void PlanModel::advance_identity(Time now, bool visible)
	{
		if (!visible || tab() != PlannerTab::discover || picking_item())
		{
			if (identity.pending()) stop_login();
			return;
		}
		// Public detail has no account controls. Private results still need
		// identity revalidation on refresh, even while showing a preview.
		if (!checked && !draft() && (!preview() || scope() != Scope::everyone)) connect(Session::status);
		if (!identity.pending()) return;
		auto reply = identity.take(now);
		if (reply && !*reply) return;
		auto action = connecting();
		connecting.set({});
		auto* value = reply && **reply ? std::get_if<OverframeProfile>(&***reply) : nullptr;
		if (!value)
		{
			if (reply && !**reply && (**reply).error() == Fault::expired)
			{
				forget_private();
				profile.set({});
			}
			account_error.set(action == Session::sign_in ?
								  "Overframe sign-in unavailable. Check WebKitGTK and your connection." :
							  action == Session::sign_out ? "Could not confirm sign-out" :
															"Could not check Overframe account");
			return;
		}
		if (profile->account != value->account) forget_private();
		profile.set(std::move(*value));
		if (all_equipment() && profile->account && !request.pending() && !results() && !preview()) search();
	}

	void PlanModel::use_source(Scope value)
	{
		if (writing || draft() || preview() || (all_equipment() && value == Scope::everyone) ||
			(value != Scope::everyone && (!profile->account || identity.pending())))
			return;
		scope.set(value);
		search();
	}

	void PlanModel::search()
	{
		if (writing || tab() != PlannerTab::discover || picking_item() || preview() || draft()) return;
		if (all_equipment() && (!checked || identity.pending() || scope() == Scope::everyone)) return;
		auto account = scope() == Scope::everyone ? 0 : profile->account;
		if (scope() != Scope::everyone && !account) return;
		query = {discover.item->id, title(), order(), 0, 30, scope(), account};
		results.set(nullptr);
		preview.set(nullptr);
		send(query, bool(account));
	}

	void PlanModel::load_page(unsigned offset)
	{
		if (writing || !results() || offset >= results()->list.total || preview()) return;
		query = results()->query;
		query.offset = offset;
		send(query, bool(query.account));
	}

	void PlanModel::inspect(std::uint64_t id)
	{
		if (!id || writing || draft() || tab() != PlannerTab::discover) return;
		if (all_equipment() && !results()) return;
		auto account = results() ? results()->query.account : 0;
		send(PreviewBuild{id, account}, bool(account));
		if (request.pending()) requested_build = id;
	}

	void PlanModel::calculate()
	{
		if (!group() || busy() || draft() || show_options() || changed(group()->info, detail_at)) return;
		if (plan_read.pending())
		{
			plan_read.cancel();
			plan_due = true;
		}
		auto& g = group()->info;
		send(PlanBuild{BuildReceipt{g.id, g.revision}});
		solving = busy();
		solve_changed = false;
	}

	void PlanModel::invalidate_plan(std::uint64_t stamp)
	{
		plan_read.cancel();
		wanted_plan = stamp;
		plan_due = stamp != 0;
		restore_planned = plan_due && (restore_planned || page() == MemberPage::planned);
		if (page() == MemberPage::planned) page.set(MemberPage::current);
		plan.set(nullptr);
		owned_slots.clear();
		plan_issue.set("");
	}

	void PlanModel::plan_failed(std::string issue)
	{
		invalidate_plan(wanted_plan);
		plan_due = restore_planned = false;
		plan_issue.set(std::move(issue));
	}

	void PlanModel::advance_plan(Time now)
	{
		if (!plan_read.pending())
		{
			if (!plan_due || !active || !epoch || tab() != PlannerTab::groups || !group() || draft() ||
				show_options() || busy() || changed(group()->info, detail_at))
				return;
			auto& g = group()->info;
			plan_due = false;
			if (!plan_read.start(PlanBuild{ReadPlan{{g.id, g.revision}, wanted_plan}}, now + std::chrono::seconds(45)))
				return plan_failed("Cannot read the saved Forma plan.");
		}
		auto reply = plan_read.take(now);
		if (reply && !*reply) return;
		if (reply && **reply)
		{
			if (auto* result = std::get_if<FormaPlan>(&***reply); result && result->plan_stamp == wanted_plan)
				return accept_plan(std::move(*result), false);
		}
		if (reply && !**reply && (**reply).error() == Fault::expired)
			plan_failed("The saved Forma plan no longer applies.");
		else if (reply && !**reply && (**reply).error() == Fault::conflict)
			plan_failed("The saved Forma plan was replaced.");
		else plan_failed("Cannot read the saved Forma plan.");
	}

	void PlanModel::accept_plan(FormaPlan result, bool local)
	{
		if (!group() || detail_at.epoch != epoch || changed(group()->info, detail_at)) return;
		auto& g = group()->info;
		if (!result.saved || result.saved->id != g.id || result.saved->revision != g.revision ||
			result.basis == FormaPlan::Basis::authored)
			return plan_failed("Invalid saved Forma plan.");
		// A notification may precede the solve reply. Only the advertised result
		// can still win after a replacement or withdrawal.
		if (local && solve_changed && (!listed_plan || result.plan_stamp != listed_plan)) return;
		if (!result.plan_stamp)
		{
			if (result.status != FormaPlan::Status::incomplete)
				return plan_failed("The calculated Forma plan no longer applies.");
			if (wanted_plan)
			{
				plan_issue.set("Incomplete: " + result.detail);
				return;
			}
		}
		auto owned = result.basis == FormaPlan::Basis::owned;
		auto slots = owned ? snapshot::target(result.target, *group()) : std::vector<GearDetail::Slot>{};
		if ((owned && slots.empty()) || (!owned && !result.target.empty()))
			return plan_failed("Invalid Forma plan target.");
		owned_slots = std::move(slots);
		wanted_plan = result.plan_stamp;
		plan_due = false;
		plan_issue.set("");
		plan.set(std::make_shared<FormaPlan const>(std::move(result)));
		if ((local || restore_planned) && fit()) page.set(MemberPage::planned);
		else if (page() == MemberPage::planned && !fit()) page.set(MemberPage::current);
		restore_planned = false;
	}

	void PlanModel::watch(session::Poll& poll) const
	{
		std::optional<Time> deadline;
		request.watch(poll, deadline);
		plan_read.watch(poll, deadline);
		baseline_read.watch(poll, deadline);
		identity.watch(poll, deadline);
		card_read.watch(poll, deadline);
		if (deadline) poll.wake_at(*deadline);
	}

	std::shared_ptr<SavedMember const> PlanModel::active_member() const
	{
		if (tab() == PlannerTab::equipment) return config();
		if (tab() == PlannerTab::discover)
		{
			auto& detail = preview();
			if (detail) return {detail, &detail->member};
		}
		else if (auto& g = group(); g && !selected().empty())
		{
			auto it = std::ranges::find(g->members, selected(), &SavedMember::id);
			if (it != g->members.end()) return {g, &*it};
		}
		return {};
	}

	SavedMember::Mod PlanModel::decorate(SavedMember::Mod mod) const
	{
		auto& catalog = cards();
		if (!catalog || mod.item.empty()) return mod;
		auto it = std::ranges::find(catalog->cards, mod.key(), &UpgradeCards::Card::key);
		if (it == catalog->cards.end()) return mod;
		if (!it->name.empty()) mod.name = it->name;
		if (mod.image.empty()) mod.image = it->image;
		if (mod.effects.empty()) mod.effects = it->effects;
		if (mod.polarity.empty()) mod.polarity = it->polarity;
		if (mod.rarity.empty()) mod.rarity = it->rarity;
		if (mod.compatibility.empty()) mod.compatibility = it->compatibility;
		if (mod.variant.empty() || mod.variant == "standard") mod.variant = it->variant;
		if (!mod.limit) mod.limit = it->limit;
		return mod;
	}

	void PlanModel::advance(Desktop& desktop, Time now, bool visible)
	{
		advance_page(desktop, now, visible);
		advance_baseline(now);
		advance_plan(now);
		advance_identity(now, visible && epoch);
		// A snapshot can be previewed and saved even if the catalog is unavailable.
		auto next = visible && epoch ? active_member() : nullptr;
		if (next != card_owner)
		{
			card_read.cancel();
			cards.set(nullptr);
			card_owner = std::move(next);
			if (!card_owner) return;
			ReadUpgradeCards op;
			for (auto& mod : card_owner->mods)
			{
				if (mod.item.empty() || mod.item.size() > 1024 || mod.rank.value_or(0) > 128) continue;
				auto key = mod.key();
				if (!std::ranges::contains(op.keys, key)) op.keys.push_back(std::move(key));
				if (op.keys.size() == 64) break;
			}
			if (!op.keys.empty()) (void)card_read.start(std::move(op), now + std::chrono::seconds(30));
		}
		if (!card_read.pending()) return;
		auto reply = card_read.take(now);
		if (!reply || !*reply || !**reply) return;
		if (auto* result = std::get_if<UpgradeCards>(&***reply))
			cards.set(std::make_shared<UpgradeCards const>(std::move(*result)));
	}

	void PlanModel::advance_page(Desktop& desktop, Time now, bool visible)
	{
		auto next = desktop.data().epoch;
		bool entered = visible && (!active || next != epoch);
		active = visible;
		if (!writing && epoch != next)
		{
			stop_login();
			forget_private();
			profile.set({});
			account_error.set("");
			cancel();
			epoch = next;
			equipment_at = {};
			copies_at = {};
			instances_at = {};
			baseline_copy.clear();
			choice.reset();
			directory.set(nullptr);
			if (!draft() && !show_options())
			{
				if (group()) requested_member = selected();
				clear_group();
			}
			else
			{
				clear_analysis();
				listed_plan = 0;
				invalidate_plan(0);
			}
			configs.set(nullptr);
			gear.set(nullptr);
			config.set(nullptr);
			results.set(nullptr);
			preview.set(nullptr);
			saved.set("");
		}
		if (next && !writing && desktop.data().arsenal.value)
		{
			auto instances = desktop.data().arsenal.value->instances;
			if (instances_at != instances)
			{
				bool regained = !instances_at.revision && instances.revision;
				instances_at = instances;
				// Only the planner knows whether a new inventory changes this
				// target. A withdrawal, unlike a refresh, can remove its proof.
				if (!instances.revision &&
					(plan_read.pending() || (plan() && plan()->basis == FormaPlan::Basis::owned)))
					invalidate_plan(wanted_plan);
				else if (regained && wanted_plan && !plan() && !plan_read.pending() && !solving) plan_due = true;
			}
		}
		if (!writing && next && directory() != desktop.data().groups.value)
		{
			directory.set(desktop.data().groups.value);
			reconcile();
		}
		if (!writing && !visible)
		{
			if (request.pending()) cancel();
			return;
		}
		if (visible && next && !writing && !draft() && desktop.data().arsenal.value)
			reconcile_equipment(*desktop.data().arsenal.value);
		if (entered && next) resume();
		if (!request.pending()) return;
		auto reply = request.take(now);
		if (reply && !*reply) return;
		auto preview_id = std::exchange(requested_build, {});
		busy.set(false);
		bool solved = std::exchange(solving, false);
		bool edited = std::exchange(writing, false);
		if (!reply || !**reply)
		{
			calculation.reset();
			if (!edited && tab() == PlannerTab::equipment) choice.reset();
			if (!edited && reply && scope() != Scope::everyone && tab() == PlannerTab::discover &&
				((**reply).error() == Fault::expired || (**reply).error() == Fault::conflict))
			{
				forget_private();
				profile.set({});
				account_error.set("Overframe session changed. Reconnect to see account builds.");
				return;
			}
			error.set(edited && !reply ? "Save interrupted. Review saved groups before editing again." :
					  !reply           ? std::string(reply.error().operation) :
										 std::string(describe((**reply).error())));
			if (edited)
			{
				desktop.refresh_groups();
				if (reply && (**reply).error() == Fault::conflict)
					error.set("Save conflict. Your changes have not been applied.");
			}
			return;
		}
		auto& answer = ***reply;
		if (auto* saved_groups = std::get_if<Builds>(&answer))
		{
			if (saved_groups->cursor.epoch != epoch) return (void)error.set("Service changed. Reopen this group.");
			if (saved_groups->groups.empty())
			{
				current.clear();
				error.set("Group no longer available");
				return;
			}
			if (saved_groups->groups.size() != 1 || saved_groups->groups.front().id != current)
				return (void)error.set("Invalid saved group");
			if (changed(saved_groups->groups.front(), saved_groups->cursor)) return reconcile();
			detail_at = saved_groups->cursor;
			auto out = snapshot::group(std::move(saved_groups->groups.front()));
			if (!out)
			{
				error.set("Invalid saved group");
				return;
			}
			auto it = std::ranges::find(out->members, requested_member, &SavedMember::id);
			if (it == out->members.end()) it = out->members.begin();
			selected.set(it == out->members.end() ? "" : it->id);
			options.set(out->options);
			group.set(out);
			listed_plan = out->info.plan_stamp;
			invalidate_plan(listed_plan);
			reconcile();
		}
		else if (auto* result = std::get_if<BuildReceipt>(&answer); edited && result)
		{
			desktop.refresh_groups();
			auto kind = draft() ? draft()->kind : BuildEdit::options;
			auto member = draft() && kind == BuildEdit::put_member ? draft()->member : selected();
			draft.set(nullptr);
			if (tab() == PlannerTab::groups && visible) open(kind == BuildEdit::erase ? "" : result->id, member);
			else
			{
				clear_group();
				current = kind == BuildEdit::erase ? "" : result->id;
				requested_member = std::move(member);
				saved.set(tab() == PlannerTab::groups ? "" : current);
			}
		}
		else if (auto* list = std::get_if<DatasetPage>(&answer)) accept_configs(*list);
		else if (auto* item = std::get_if<GearDetail>(&answer))
		{
			if (!choice || item->cursor != choice->expected || item->gear.id != choice->instance ||
				item->gear.item != equipment.item->id || item->baseline.empty() ||
				choice->snapshot.has_value() != !item->member.empty())
			{
				choice.reset();
				error.set("Invalid equipment snapshot");
				return;
			}
			if (choice->snapshot)
			{
				auto parsed = snapshot::member(item->member, item->slots);
				if (!parsed || parsed->id != item->member_id)
				{
					choice.reset();
					error.set("Invalid equipment configuration");
					return;
				}
				config.set(std::make_shared<SavedMember const>(std::move(*parsed)));
			}
			else config.set(nullptr);
			gear.set(std::make_shared<GearDetail const>(std::move(*item)));
			equipment.detail.set(0);
		}
		else if (auto* data = std::get_if<SourceBuilds>(&answer))
		{
			if (preview_id)
			{
				auto doc = snapshot::member(data->member, {});
				if (!doc || doc->id != data->member_id || data->rows.size() != 1 ||
					data->rows.front().id != *preview_id)
				{
					error.set("Invalid public build snapshot");
					return;
				}
				auto& definition = data->rows.front().definition;
				if (all_equipment())
				{
					auto& page = results();
					auto matches = [&](auto& row)
					{
						return row.id == *preview_id && row.definition == definition;
					};
					if (!page || page->query.account != profile->account ||
						!std::ranges::any_of(page->list.rows, matches))
					{
						error.set("Build equipment changed");
						return;
					}
				}
				if (discover.item->id.empty())
				{
					auto& catalog = desktop.data().arsenal.value;
					if (!catalog)
					{
						error.set("Equipment catalog unavailable");
						return;
					}
					auto i = std::ranges::find(catalog->items, definition, &Arsenal::Item::id);
					if (i == catalog->items.end())
					{
						error.set("Unknown build equipment");
						return;
					}
					discover.item.set({i->id, i->name, i->category, i->owned});
				}
				else if (definition != discover.item->id)
				{
					error.set("Build equipment changed");
					return;
				}
				preview.set(std::make_shared<PublicDetail>(std::move(*data), std::move(*doc)));
				discover.detail.set(0);
			}
			else if (!data->member.empty())
			{
				error.set("Unexpected public build snapshot");
			}
			else
			{
				results.set(std::make_shared<PublicPage>(std::move(*data), query));
				discover.content.set(0);
			}
		}
		else if (auto* result = std::get_if<FormaPlan>(&answer); solved && result)
			accept_plan(std::move(*result), true);
		else if (auto* result = std::get_if<BuildStats>(&answer)) accept(std::move(*result));
		else error.set("Group no longer available");
	}
} // namespace retinue::wfgui
