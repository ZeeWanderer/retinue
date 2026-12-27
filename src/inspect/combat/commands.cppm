module;

#include <args.hxx>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.combat.commands;
import retinue.inspect.arguments;
import retinue.inspect.combat.data;
import retinue.inspect.files;
import retinue.inspect.memory.query;

namespace retinue::inspect
{
	namespace damage
	{
		using namespace warframe::combat;
		using capture::number;

		Status replay(std::string const& path, bool events)
		{
			Record out;
			std::optional<Tracker> tracker;
			std::optional<std::uint64_t> last;
			bool finished = false;
			auto accept = [&](std::string_view kind, yyjson_val* data, files::Json row) -> Status
			{
				if (!tracker)
				{
					auto source = yyjson_obj_get(data, "source");
					auto layout = yyjson_obj_get(source, "layout");
					if (kind != "start" || files::string(yyjson_obj_get(data, "schema")) != schema ||
						number(data, "version") != 1 ||
						(layout && files::string(yyjson_obj_get(layout, "schema")) != layout_name))
						return fail(Errc::decode, "unsupported combat recording");
					auto baseline = read_snapshot(yyjson_obj_get(source, "baseline"));
					if (!baseline) return std::unexpected(baseline.error());
					tracker.emplace(std::move(*baseline));
					auto header = yyjson_mut_obj_add_obj(out.doc, out.root, "source");
					for (auto key : {"memory", "owner", "layout"})
					{
						auto value = yyjson_obj_get(source, key);
						yyjson_mut_obj_add_val(out.doc, header, key,
							value ? yyjson_val_mut_copy(out.doc, value) : yyjson_mut_null(out.doc));
					}
					return {};
				}
				if (kind == "sampling_gap" || kind == "unstable_sample") return {};
				if (kind == "summary")
				{
					finished = out.put("recorded_summary", yyjson_val_mut_copy(out.doc, data));
					return {};
				}
				auto index = number(data, "index");
				if (kind != "sample" || !index || (last && *index <= *last))
					return fail(Errc::decode, "invalid or unordered combat sample");
				last = index;
				auto current = read_snapshot(yyjson_obj_get(data, "snapshot"));
				if (!current) return std::unexpected(current.error());
				return observe(*tracker, std::move(*current), events, yyjson_doc_get_root(row.get()));
			};
			auto complete = journal::replay(path, accept);
			if (!complete) return std::unexpected(complete.error());
			if (!tracker) return fail(Errc::decode, "combat recording has no baseline");
			if (!finished) yyjson_mut_obj_add_null(out.doc, out.root, "recorded_summary");
			Fields root{out, out.root};
			root.flag("complete", *complete);
			root.text("path", path);
			summary(root, *tracker);
			return out.print(events ? "summary" : nullptr, stream);
		}

		struct Session
		{
			memory::Source& source;
			Pool pool;
			Record discovery;
			Address owner{};
			std::optional<Tracker> tracker;

			Status find(memory::Selection const& selection, Address requested, std::uint64_t budget)
			{
				std::vector<Address> candidates;
				if (requested) candidates.push_back(requested);
				else
				{
					Address type = pool.base + pool.layout.hud;
					auto key = std::string_view(reinterpret_cast<char const*>(&type), sizeof type);
					Fields report{discovery, discovery.root};
					selection.describe(discovery, discovery.root);
					auto hits = report.array("matches");
					auto found = [&](Address at, Address, session::Mapping const& region)
					{
						candidates.push_back(at);
						auto hit = report.add(hits);
						hit.number("address", at);
						hit.text("region", region.path);
					};
					if (auto ok = memory::scan(source, selection, key, {}, 1024, budget, report, found); !ok) return ok;
				}
				std::optional<Error> reason;
				for (auto at : candidates)
				{
					auto sample = pool.sample(at);
					if (!sample)
					{
						if (!reason) reason = sample.error();
						continue;
					}
					if (!*sample) return fail(Errc::invalid, "combat pool changed during discovery");
					if (tracker) return fail(Errc::invalid, "ambiguous combat pool; narrow --range or select --owner");
					owner = at;
					tracker.emplace(std::move(**sample));
				}
				if (tracker) return {};
				if (reason) return std::unexpected(*reason);
				return fail(Errc::invalid, "no combat pool in selected ranges and byte budget");
			}

			void describe(Fields out) const
			{
				out.number("owner", owner);
				layout(out.object("layout"), pool.layout);
				if (!yyjson_mut_obj_size(discovery.root)) yyjson_mut_obj_add_null(out.doc(), out.node, "discovery");
				else
					yyjson_mut_obj_add_val(
						out.doc(), out.node, "discovery", yyjson_mut_val_mut_copy(out.doc(), discovery.root));
			}

			Status probe() const
			{
				Record out;
				source.describe(out);
				Fields root{out, out.root};
				describe(root);
				auto& first = tracker->previous();
				root.number("native", first.native);
				root.number("counter", first.counter);
				root.number("slots", slots);
				root.number("mode", first.mode);
				root.text("semantics", "HUD display pool; anchors are not authoritative target identities");
				return out.print();
			}

			Status record(std::string const& path, journal::Options options, bool events)
			{
				auto header = [&](Record& out, yyjson_mut_val* node)
				{
					Fields info{out, node};
					source.describe(out, info.object("memory").node);
					describe(info);
					info.number("image_base", pool.base);
					snapshot(info.object("baseline"), tracker->previous());
					info.text("semantics",
						"HUD observations, not lossless hit packets; a full 1000-event wrap is undetectable; anchors are not target IDs");
				};
				bool settle{};
				std::uint64_t unstable{};
				auto poll = [&](journal::Writer& writer, std::uint64_t index) -> Status
				{
					if (!index)
						std::fprintf(stderr, "READY owner=0x%llx counter=%u output=%s\n", (unsigned long long)owner,
							tracker->previous().counter, path.c_str());
					auto sample = pool.sample(owner);
					if (!sample) return std::unexpected(sample.error());
					if (!*sample)
					{
						++unstable;
						Record gap;
						gap.number("index", index);
						return writer.append("unstable_sample", gap);
					}
					auto& next = **sample;
					auto& prior = tracker->previous();
					if (next.native != prior.native || next.mode != prior.mode)
						return fail(Errc::invalid, "HUD identity or display mode changed during recording");
					bool changed = !prior.same_values(next);
					if (!changed && !settle) return {};
					Record row;
					row.number("index", index);
					snapshot(Fields{row, row.root}.object("snapshot"), next);
					if (auto ok = writer.append("sample", row); !ok || writer.summary.full) return ok;
					settle = changed;
					return observe(*tracker, std::move(next), events);
				};
				auto report = [&](Fields out, journal::Summary const& stats)
				{
					stats.write(out.object("polling"));
					summary(out, *tracker);
					out.number("unstable_samples", unstable);
					out.text("path", path);
				};
				return journal::record(path, schema, options, header, poll, report, events ? stream : nullptr);
			}
		};

		Status run(std::optional<pid_t> pid, std::string const& input, memory::Selection const& selection,
			Address owner, std::uint64_t budget, std::string const& output, journal::Options timing, bool events)
		{
			using namespace std::chrono;
			auto polls = output.empty() ? 0 : timing.duration / timing.interval + 1;
			// Discovery and validation are outside the timed watch. Each poll reads
			// two sets of handles and at most 55 records with two external labels.
			session::Limits limits{
				minutes(3) + ceil<milliseconds>(timing.duration), budget + (1024 + polls) * 65536ull, 0};
			auto source = memory::open(pid, input, limits, true);
			if (!source) return std::unexpected(source.error());
			auto base = source->image_base();
			if (!base) return std::unexpected(base.error());
			auto fields = [&]() -> Result<warframe::layout::Damage>
			{
				auto file = source->verified_file();
				if (!file) return std::unexpected(file.error());
				auto pe = image::Image::parse(file->bytes);
				if (!pe) return std::unexpected(pe.error());
				if (*base > UINT64_MAX - pe->size) return fail(Errc::invalid, "invalid game image base");
				auto d = warframe::layout::damage(*pe);
				if (!file->unchanged(source->path))
					return fail(Errc::invalid, "executable changed during combat discovery");
				return d;
			}();
			if (!fields) return std::unexpected(fields.error());
			Session session{*source, {source->memory, *base, *fields}, {}, 0, {}};
			if (auto ok = session.find(selection, owner, budget); !ok) return ok;
			return output.empty() ? session.probe() : session.record(output, timing, events);
		}
	} // namespace damage

	export struct CombatCommands
	{
		Branch group;
		args::Command probe{group, "probe", "Locate and validate one damage display pool."};
		args::Command watch{group, "watch", "Record changes to the HUD damage displays."};
		args::Command replay{group, "replay", "Decode a recorded display sequence offline."};
		Option pid{probe, "pid", "Select a Warframe process", {"pid"}, Options::Single};
		Option input{probe, "directory", "Read a saved observation", {"capture"}, Options::Single};
		Option owner{probe, "address", "Validate this HUD owner instead of searching", {"owner"}, Options::Single};
		Option budget{probe, "bytes", "One-time discovery limit", {"max-bytes"}, "4294967296", Options::Single};
		SelectionArgs selection{probe};
		RecordingArgs recording{watch};
		String file{replay, "file", "Combat recording", Options::Required};
		args::Flag events{watch, "events", "Stream individual observations", {"events"}, Options::Single};

		explicit CombatCommands(args::Command& parent)
			: group(parent, "combat", "Inspect and record HUD damage numbers.")
		{
			for (auto field : {&pid, &input, &owner, &budget}) watch.Add(*field);
			selection.attach(watch);
			replay.Add(events);
		}

		int execute()
		{
			if (replay) return finish(damage::replay(*file, bool(events)));
			if (!probe && !watch) return usage("expected combat command");
			if (pid && input) return usage("choose --pid or --capture");
			if (input && input->empty()) return usage("expected capture directory");
			pid_t process{};
			if (pid && (!number(*pid, process) || process <= 0)) return usage("expected a positive PID");
			session::Address at{};
			if (owner && (!address(*owner, at) || !at)) return usage("invalid HUD address");
			std::uint64_t bytes{};
			if (!number(*budget, bytes) || !bytes || bytes > UINT64_MAX - (1ull << 34))
				return usage("invalid discovery budget");
			memory::Selection select;
			if (auto ok = selection.parse(select); !ok) return usage(ok.error().operation);
			journal::Options timing{};
			if (watch && !recording.parse(timing))
				return usage("invalid recording path, duration, interval or size limit");
			return finish(damage::run(pid ? std::optional{process} : std::nullopt, *input, select, at, bytes,
				*recording.output, timing, bool(events)));
		}
	};
} // namespace retinue::inspect
