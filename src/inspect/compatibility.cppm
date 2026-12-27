module;

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <link.h>
#include <optional>
#include <picosha2.h>
#include <set>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.compatibility;
export import retinue.checks;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.poe2.output;
import retinue.inspect.warframe.output;
import retinue.poe2.layout;
import retinue.poe2.process;
import retinue.warframe.layout;
import retinue.warframe.process;

namespace retinue::inspect
{
	namespace
	{
		namespace fs = std::filesystem;

		char const* state_name(image::State state)
		{
			switch (state)
			{
			case image::State::verified: return "verified";
			case image::State::failed: return "failed";
			case image::State::blocked: return "blocked";
			case image::State::unknown: return "unknown";
			}
			std::unreachable();
		}

		yyjson_mut_val* serialize(yyjson_mut_doc* doc, image::Checks const& checks)
		{
			auto array = yyjson_mut_arr(doc);
			for (auto& row : checks.rows())
			{
				auto node = yyjson_mut_arr_add_obj(doc, array);
				if (!yyjson_mut_obj_add_str(doc, node, "id", row.id.c_str()) ||
					!yyjson_mut_obj_add_str(doc, node, "label", row.label.c_str()) ||
					!yyjson_mut_obj_add_str(doc, node, "state", state_name(row.state)) ||
					!yyjson_mut_obj_add_str(doc, node, "detail", row.detail.c_str()))
					return nullptr;
			}
			return array;
		}

		// Cache identity only. Take the main program's mapped build note, never
		// a DSO's identity or a file that may have been replaced after startup.
		std::string analyzer_id()
		{
			std::string id;
			::dl_iterate_phdr(
				[](dl_phdr_info* image, std::size_t, void* out)
				{
					if (image->dlpi_name && *image->dlpi_name) return 1;
					for (unsigned i = 0; i < image->dlpi_phnum; ++i)
					{
						auto const& segment = image->dlpi_phdr[i];
						if (segment.p_type != PT_NOTE || !segment.p_memsz) continue;
						std::string_view notes(
							reinterpret_cast<char const*>(image->dlpi_addr + segment.p_vaddr), segment.p_memsz);
						while (notes.size() >= sizeof(ElfW(Nhdr)))
						{
							ElfW(Nhdr) note;
							std::memcpy(&note, notes.data(), sizeof(note));
							notes.remove_prefix(sizeof(note));
							auto aligned = [](std::size_t n)
							{
								return (n + 3) & ~std::size_t(3);
							};
							auto name = aligned(note.n_namesz), size = aligned(note.n_descsz);
							if (name > notes.size() || size > notes.size() - name) break;
							if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == 4 &&
								notes.starts_with(std::string_view("GNU\0", 4)))
							{
								for (unsigned char byte : notes.substr(name, note.n_descsz))
									*static_cast<std::string*>(out) += std::format("{:02x}", byte);
								return 1;
							}
							notes.remove_prefix(name + size);
						}
					}
					return 1;
				},
				&id);
			return id;
		}

		struct ReportCache
		{
			fs::path path;
			std::string key;
			static constexpr std::size_t limit = 65536;

			static ReportCache create(session::Distribution game, std::string const& hash, std::string const& analyzer)
			{
				auto root = session::directory(game, session::Storage::cache);
				if (root.empty() || analyzer.empty()) return {};
				return {root / "compatibility.bin", analyzer + ":" + game.id + ":" + hash};
			}

			std::optional<image::Checks> load() const
			{
				if (path.empty()) return {};
				session::Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
				struct stat info{};
				if (file.get() < 0 || ::fstat(file.get(), &info) || !S_ISREG(info.st_mode) || info.st_size <= 64 ||
					info.st_size > off_t(limit))
					return {};
				auto data = files::read(file.get(), limit);
				if (!data || data->size() != std::size_t(info.st_size)) return {};
				auto body = data->substr(64);
				if (!data->starts_with(picosha2::hash256_hex_string(key + body))) return {};
				auto doc = files::json(body);
				if (!doc || !yyjson_is_arr(yyjson_doc_get_root(doc.get()))) return {};
				image::Checks result;
				std::set<std::string_view> seen;
				auto iter = yyjson_arr_iter_with(yyjson_doc_get_root(doc.get()));
				while (auto row = yyjson_arr_iter_next(&iter))
				{
					auto id = files::string(yyjson_obj_get(row, "id"));
					auto label = files::string(yyjson_obj_get(row, "label"));
					auto detail = files::string(yyjson_obj_get(row, "detail"));
					if (id.empty() || label.empty() || detail.empty() || !seen.insert(id).second ||
						files::string(yyjson_obj_get(row, "state")) != "verified")
						return {};
					result.record(std::string(id), std::string(label), {}, {}, detail);
				}
				if (!result.verified()) return {};
				return result;
			}

			void save(image::Checks const& checks) const
			{
				if (path.empty() || !checks.verified()) return;
				Record scratch;
				auto rows = serialize(scratch.doc, checks);
				if (!rows) return;
				files::JsonText data(yyjson_mut_val_write(rows, 0, nullptr), std::free);
				if (!data) return;
				std::string_view body(data.get());
				if (body.size() > limit - 64) return;
				auto root = path.parent_path();
				auto games = root.parent_path();
				auto app = games.parent_path();
				std::error_code ec;
				fs::create_directories(app.parent_path(), ec);
				if (ec) return;
				for (auto& part : {app, games, root})
				{
					if (::mkdir(part.c_str(), 0700) && errno != EEXIST) return;
					struct stat st{};
					if (::lstat(part.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid()) return;
				}
				std::string tmp = path.native() + ".XXXXXX";
				session::Fd fd(::mkostemp(tmp.data(), O_CLOEXEC));
				if (fd.get() < 0) return;
				auto digest = picosha2::hash256_hex_string(key + data.get());
				if (!files::output(digest, fd.get()) || !files::output(body, fd.get()) ||
					::rename(tmp.c_str(), path.c_str()))
					::unlink(tmp.c_str());
			}
		};
	} // namespace

	export struct Installation
	{
		session::Location location;
		std::string hash, analyzer;
		bool cached;
		image::Checks checks;
	};

	Result<Installation> analyze(bool wf, session::Location location, bool use_cache)
	{
		auto file = session::read_executable(location.file);
		if (!file) return std::unexpected(file.error());
		auto& hash = file->identity.sha256;
		auto game = wf ? warframe::distribution() : poe2::distribution();
		auto analyzer = analyzer_id();
		auto cache = use_cache ? ReportCache::create(game, hash, analyzer) : ReportCache{};
		auto checks = cache.load();
		bool cached = checks.has_value();
		if (!cached)
			checks = wf ? warframe::layout::compatibility(wf_layout(*file)) : poe2::compatibility(poe_layout(*file));
		if (!file->unchanged(location.file)) return fail(Errc::invalid, "game installation changed during inspection");
		if (!cached) cache.save(*checks);
		if (wf)
		{
			std::string{}.swap(file->bytes);
			warframe::layout::check_movies((location.file.parent_path() / "Cache.Windows").native(), *checks);
			if (!file->unchanged(location.file))
				return fail(Errc::invalid, "game installation changed during inspection");
		}

		return Installation{std::move(location), std::move(hash), std::move(analyzer), cached, std::move(*checks)};
	}

	export Result<Installation> installed(bool wf)
	{
		auto game = wf ? warframe::distribution() : poe2::distribution();
		auto location = session::locate(game, {});
		if (!location) return std::unexpected(location.error());
		return analyze(wf, std::move(*location), true);
	}

	export Status compatibility(bool wf, std::string const& exe, std::string const& hint)
	{
		auto game = wf ? warframe::distribution() : poe2::distribution();
		Record record;
		record.number("schema", 1);
		record.field("game", game.id);
		auto location = session::locate(game, exe, hint);
		if (!location)
		{
			record.field("status", "not_found");
			auto reason = location.error().operation;
			yyjson_mut_obj_add_strn(record.doc, record.root, "reason", reason.data(), reason.size());
			return record.print();
		}
		auto report = analyze(wf, std::move(*location), exe.empty());
		if (!report) return std::unexpected(report.error());
		record.field("status", "inspected");
		record.field("source", report->location.source);
		record.field("executable", report->location.file.c_str());
		record.field("sha256", report->hash.c_str());
		if (!report->analyzer.empty()) record.field("analyzer_build_id", report->analyzer.c_str());
		yyjson_mut_obj_add_bool(record.doc, record.root, "cached", report->cached);
		if (!record.put("checks", serialize(record.doc, report->checks)))
			return fail(Errc::allocation, "compatibility report");
		return record.print();
	}
} // namespace retinue::inspect
