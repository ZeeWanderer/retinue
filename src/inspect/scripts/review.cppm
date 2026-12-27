module;

#include <algorithm>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.review;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.scripts.snapshots;
import retinue.inspect.scripts.changes;
import retinue.inspect.scripts.json;
import retinue.inspect.scripts.evidence;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	namespace
	{
		struct Feature
		{
			std::vector<std::string> deps, scripts, properties, native, data;
		};

		using Features = std::vector<std::pair<std::string, Feature>>;

		Result<Features> order(std::string_view bytes)
		{
			auto doc = files::json(bytes);
			auto* root = yyjson_doc_get_root(doc.get());
			auto* entries = yyjson_obj_get(root, "features");
			if (yyjson_obj_size(root) != 2 || yyjson_get_uint(yyjson_obj_get(root, "schema")) != 1 ||
				!yyjson_is_obj(entries))
				return fail(Errc::decode, "invalid feature manifest");
			std::map<std::string, Feature> pending;
			auto it = yyjson_obj_iter_with(entries);
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				auto* item = yyjson_obj_iter_get_val(key);
				auto [target, unique] = pending.try_emplace(yyjson_get_str(key));
				if (!unique || !yyjson_is_obj(item)) return fail(Errc::decode, "invalid feature");
				auto& feature = target->second;
				std::map<std::string_view, std::vector<std::string>*> fields{{"scripts", &feature.scripts},
					{"depends_on", &feature.deps}, {"properties", &feature.properties}, {"native", &feature.native},
					{"data", &feature.data}};
				auto props = yyjson_obj_iter_with(item);
				while (auto* name = yyjson_obj_iter_next(&props))
				{
					auto* values = yyjson_obj_iter_get_val(name);
					auto field = fields.find(files::string(name));
					if (field == fields.end() || !string_list(values))
						return fail(Errc::decode, "invalid feature dependency");
					auto items = yyjson_arr_iter_with(values);
					while (auto* v = yyjson_arr_iter_next(&items)) field->second->emplace_back(yyjson_get_str(v));
					fields.erase(field);
				}
			}
			Features result;
			std::set<std::string> done;
			while (!pending.empty())
			{
				auto ready = std::ranges::find_if(pending, [&](auto& pair)
					{ return std::ranges::all_of(pair.second.deps, [&](auto& id) { return done.contains(id); }); });
				if (ready == pending.end()) return fail(Errc::invalid, "unknown or cyclic feature dependency");
				done.insert(ready->first);
				result.emplace_back(ready->first, std::move(ready->second));
				pending.erase(ready);
			}
			return result;
		}

		struct Property
		{
			std::string digest;
			std::set<std::string> gaps, scripts;
			yyjson_mut_val* describe(yyjson_mut_doc* doc) const
			{
				auto* entry = yyjson_mut_obj(doc);
				if (digest.empty()) yyjson_mut_obj_add_null(doc, entry, "sha256");
				else yyjson_mut_obj_add_strcpy(doc, entry, "sha256", digest.c_str());
				auto* errors = yyjson_mut_obj_add_arr(doc, entry, "gaps");
				auto* refs = yyjson_mut_obj_add_arr(doc, entry, "script_candidates");
				for (auto& item : gaps) yyjson_mut_arr_add_strcpy(doc, errors, item.c_str());
				for (auto& item : scripts) yyjson_mut_arr_add_strcpy(doc, refs, item.c_str());
				return entry;
			}
		};

		std::string_view trim(std::string_view s)
		{
			auto start = s.find_first_not_of(" \t\r\n");
			return start == s.npos ? std::string_view{} : s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
		}

		void references(Property& state, std::string_view path, std::string_view text)
		{
			while (!text.empty())
			{
				auto end = text.find('\n');
				auto line = trim(text.substr(0, end));
				text.remove_prefix(end == text.npos ? text.size() : end + 1);
				if (!line.starts_with("Script=")) continue;
				auto script = trim(line.substr(7));
				if (script.size() >= 2 && script.front() == '"' && script.back() == '"')
					script = script.substr(1, script.size() - 2);
				if (script.empty() || script == "{") continue;
				if (script.ends_with(".lua") && script.starts_with('/')) state.scripts.emplace(script);
				else if (script.ends_with(".lua") && !script.contains('/'))
					state.scripts.emplace(std::format("{}/{}", path.substr(0, path.rfind('/')), script));
				else state.gaps.emplace(std::format("unresolved script reference: {}", script));
			}
		}

		Property property(EvidenceSet const& source, std::string current)
		{
			Property result;
			std::map<std::string, yyjson_val*> visited;
			while (!current.empty())
			{
				auto it = source.properties.find(current);
				if (it == source.properties.end())
				{
					result.gaps.insert("not captured: " + current);
					break;
				}
				if (!visited.emplace(*it).second)
				{
					result.gaps.insert("inheritance cycle at " + current);
					break;
				}
				auto* value = it->second;
				if (yyjson_is_true(yyjson_obj_get(value, "missing")))
				{
					result.gaps.insert("unresolved property: " + current);
					break;
				}
				references(result, current, files::string(yyjson_obj_get(value, "ownText")));
				auto* parent = yyjson_obj_get(value, "parent");
				if (!yyjson_is_str(parent))
				{
					result.gaps.insert("missing parent field: " + current);
					break;
				}
				current = files::string(parent);
			}
			if (!visited.empty())
			{
				Record data;
				for (auto& [name, value] : visited)
				{
					if (!data.put(name.c_str(), ordered(data.doc, value)))
					{
						result.gaps.insert("invalid property record: " + name);
						return result;
					}
				}
				if (auto digest = fingerprint(data.root)) result.digest = *digest;
				else result.gaps.insert("could not fingerprint properties");
			}
			return result;
		}

		struct Findings
		{
			bool changed{}, review{};
		};

		using ScriptsByPath = std::map<std::string_view, Change>;

		struct Review
		{
			Record& out;
			bool new_build;
			bool partial;
			EvidenceSet before, after;
			ScriptsByPath scripts;
			std::map<std::string, Findings> results;

			std::set<std::string> roots(Feature const& feature) const
			{
				std::set<std::string> paths;
				for (auto& root : feature.properties)
				{
					bool found = false;
					if (root.ends_with('/'))
					{
						for (auto* source : {&before, &after})
						{
							auto it = source->properties.lower_bound(root);
							while (it != source->properties.end() && it->first.starts_with(root))
							{
								found = true;
								paths.insert(it++->first);
							}
						}
					}
					if (!found) paths.insert(root);
				}
				return paths;
			}

			void analyze(yyjson_mut_val* features, std::string const& id, Feature const& feature)
			{
				auto* doc = out.doc;
				auto* detail = yyjson_mut_obj_add_obj(doc, features, id.c_str());
				auto& result = results[id];
				result.review = partial || !feature.data.empty();
				auto* props = yyjson_mut_obj_add_obj(doc, detail, "properties");
				auto pending = feature.scripts;
				for (auto& root : roots(feature))
				{
					auto previous = property(before, root);
					auto current = property(after, root);
					for (auto* p : {&previous, &current})
						pending.insert(pending.end(), p->scripts.begin(), p->scripts.end());
					bool changed = previous.digest != current.digest;
					auto* status = changed                                         ? "record_or_parent_changed_review" :
					               !previous.gaps.empty() || !current.gaps.empty() ? "incomplete" :
					               before.decoders != after.decoders               ? "decoder_changed_review" :
					                                                                 "unchanged";
					auto* item = yyjson_mut_obj(doc);
					yyjson_mut_obj_add(props, yyjson_mut_strcpy(doc, root.c_str()), item);
					yyjson_mut_obj_add_bool(doc, item, "changed", changed);
					yyjson_mut_obj_add_str(doc, item, "status", status);
					yyjson_mut_obj_add_val(doc, item, "before", previous.describe(doc));
					yyjson_mut_obj_add_val(doc, item, "after", current.describe(doc));
					result.changed |= changed;
					result.review |= std::string_view(status) != "unchanged";
				}
				auto* paths = yyjson_mut_obj_add_obj(doc, detail, "scripts");
				std::set<std::string> visited;
				while (!pending.empty())
				{
					auto path = std::move(pending.back());
					pending.pop_back();
					if (!visited.insert(path).second) continue;
					auto it = scripts.find(path);
					if (it != scripts.end())
					{
						auto& change = it->second;
						pending.insert(pending.end(), change.paths.begin(), change.paths.end());
						if (!change.review()) continue;
						result.changed |= change.raw_changed;
					}
					result.review = true;
					yyjson_mut_obj_add(paths, yyjson_mut_strcpy(doc, path.c_str()),
						yyjson_mut_str(doc, it == scripts.end() ? "not_captured" : it->second.status));
				}
				auto* native = yyjson_mut_obj_add_obj(doc, detail, "native");
				for (auto& name : feature.native)
				{
					auto a = before.native.find(name), b = after.native.find(name);
					bool missing = a == before.native.end() || b == after.native.end();
					bool changed = !missing && a->second != b->second;
					auto* status = missing   ? "not_captured" :
					               changed   ? "instructions_or_binding_changed_review" :
					               new_build ? "body_unchanged_external_dependencies_review" :
					                           "unchanged";
					result.changed |= new_build || changed;
					result.review |= missing || new_build || changed;
					yyjson_mut_obj_add_str(doc, native, name.c_str(), status);
				}
				auto* deps = yyjson_mut_obj_add_arr(doc, detail, "dependency_review");
				for (auto& dep : feature.deps)
				{
					auto& prior = results.find(dep)->second;
					result.changed |= prior.changed;
					result.review |= prior.review;
					if (prior.review) yyjson_mut_arr_add_str(doc, deps, dep.c_str());
				}
				auto* data = yyjson_mut_obj_add_arr(doc, detail, "data_not_tracked");
				for (auto& item : feature.data) yyjson_mut_arr_add_str(doc, data, item.c_str());
				yyjson_mut_obj_add_bool(doc, detail, "changed", result.changed);
				yyjson_mut_obj_add_bool(doc, detail, "review_required", result.review);
			}
		};
	} // namespace

	export Status compare(Snapshot const& before, Snapshot const& after, std::string const& manifest, bool check)
	{
		auto custom = manifest.empty() ? Result<std::string>{} : files::read(manifest, 16 << 20);
		if (!custom) return std::unexpected(custom.error());
		auto features = order(manifest.empty() ? warframe::scripts::features() : *custom);
		if (!features) return std::unexpected(features.error());
		Record out;
		out.number("schema", 1);
		out.field("baseline", before.name());
		out.field("target", after.name());
		auto* captures = yyjson_mut_obj_add_obj(out.doc, out.root, "capture_errors");
		auto* errors = yyjson_mut_obj_add_obj(out.doc, out.root, "evidence_errors");
		bool candidates = before.dialect.status != "reviewed" || after.dialect.status != "reviewed";
		out.put("candidate_profiles", yyjson_mut_bool(out.doc, candidates));
		Review review{out, before.dialect.executable != after.dialect.executable, candidates, {}, {}, {}, {}};
		for (auto* snap : {&before, &after})
		{
			auto digest = fingerprint(profile_data(out.doc, snap->dialect));
			if (!digest) return std::unexpected(digest.error());
			out.put(snap == &before ? "baseline_profile_sha256" : "target_profile_sha256",
				yyjson_mut_strcpy(out.doc, digest->c_str()));
			auto* failures = yyjson_obj_get(snap->manifest(), "errors");
			if (yyjson_obj_size(failures))
			{
				yyjson_mut_obj_put(
					captures, yyjson_mut_str(out.doc, snap->name()), yyjson_val_mut_copy(out.doc, failures));
				review.partial = true;
			}
			auto evidence = EvidenceSet::load(*snap);
			if (evidence) (snap == &before ? review.before : review.after) = std::move(*evidence);
			else
			{
				yyjson_mut_obj_put(errors, yyjson_mut_str(out.doc, snap->name()),
					yyjson_mut_str(out.doc, evidence.error().operation.data()));
				review.partial = true;
			}
			for (auto& [path, entry] : snap->entries) review.scripts.try_emplace(path);
		}
		std::map<std::string_view, unsigned> counts;
		auto* scripts = yyjson_mut_obj_add_obj(out.doc, out.root, "scripts");
		for (auto& [path, change] : review.scripts)
		{
			change = changes(before, after, path);
			++counts[change.status];
			yyjson_mut_obj_add_val(out.doc, scripts, path.data(), change.json(out.doc));
		}
		auto* summary = yyjson_mut_obj_add_obj(out.doc, out.root, "summary");
		for (auto [status, count] : counts) yyjson_mut_obj_add_uint(out.doc, summary, status.data(), count);
		auto* impacts = yyjson_mut_obj_add_obj(out.doc, out.root, "features");
		for (auto& [name, feature] : *features) review.analyze(impacts, name, feature);
		if (auto status = out.print(); !status) return status;
		if (check && (review.partial || std::ranges::any_of(review.results, [](auto& r) { return r.second.review; })))
			return fail(Errc::invalid, "game logic requires review");
		return {};
	}
} // namespace retinue::inspect::script
