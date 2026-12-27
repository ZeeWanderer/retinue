module;

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <sys/stat.h>
#include <fcntl.h>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.storage.store;
import retinue.daemon.files;
import retinue.paths;

namespace retinue::service
{
	namespace
	{
		bool object(yyjson_val* node, std::initializer_list<char const*> fields)
		{
			if (!yyjson_is_obj(node)) return false;
			std::size_t count{};
			for (auto key : fields) count += yyjson_obj_get(node, key) != nullptr;
			return count == yyjson_obj_size(node); // Also rejects duplicate keys.
		}

		struct Staged
		{
			std::string path;
			~Staged()
			{
				if (!path.empty()) ::unlink(path.c_str());
			}
		};
	} // namespace

	Result<Notifications> Store::read_policy(std::string const& path)
	{
		auto bytes = read_regular(path, 1u << 20);
		if (bytes.empty()) return fail(Errc::io, "cannot read notification settings");
		auto doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
			yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* policy = yyjson_obj_get(root, "fissures");
		auto* mode = yyjson_obj_get(policy, "mode");
		if (!object(root, {"fissures"}) || !object(policy, {"mode", "filters"}))
			return fail(Errc::decode, "invalid notification settings");
		Notifications result{{0, 1}, Mode::off, {}};
		if (yyjson_equals_str(mode, "persistent")) result.mode = Mode::persistent;
		else if (yyjson_equals_str(mode, "session")) result.mode = Mode::session;
		else if (!yyjson_equals_str(mode, "off")) return fail(Errc::decode, "invalid notification mode");
		auto* filters = yyjson_obj_get(policy, "filters");
		if (!yyjson_is_arr(filters) || yyjson_arr_size(filters) > max_filters)
			return fail(Errc::decode, "invalid notification filters");
		auto read_text = [](yyjson_val* value, std::string& out)
		{
			if (!value)
			{
				out = "all";
				return true;
			}
			if (!yyjson_is_str(value) || yyjson_get_len(value) > max_field) return false;
			out.assign(yyjson_get_str(value), yyjson_get_len(value));
			return !out.contains('\0');
		};
		auto it = yyjson_arr_iter_with(filters);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			auto* steel = yyjson_obj_get(row, "steelPath");
			auto* legacy = yyjson_obj_get(row, "steel_path");
			auto& filter = result.filters.emplace_back();
			if (!object(row, {"type", "mode", "location", "steelPath", "steel_path"}) || (steel && legacy) ||
				!read_text(yyjson_obj_get(row, "type"), filter.type) ||
				!read_text(yyjson_obj_get(row, "mode"), filter.mode) ||
				!read_text(yyjson_obj_get(row, "location"), filter.location) ||
				!read_text(steel ? steel : legacy, filter.steel_path))
				return fail(Errc::decode, "invalid notification filter");
		}
		if (result.filters.empty()) result.filters.push_back({"all", "all", "all", "all"});
		return result;
	}

	Result<Import> Import::discover()
	{
		auto paths = session::Paths::discover();
		if (!paths) return std::unexpected(paths.error());
		auto pick = [](std::optional<std::string>& slot, std::initializer_list<std::filesystem::path> candidates)
		{
			for (auto const& path : candidates)
			{
				struct stat st{};
				if (!::lstat(path.c_str(), &st))
				{
					if (!S_ISREG(st.st_mode) || st.st_uid != geteuid()) return false;
					slot = path.string();
					break;
				}
				if (errno != ENOENT) return false;
			}
			return true;
		};
		Import source;
		if (!pick(source.notifications, {paths->config / "games/warframe/notifications.json",
											paths->config.parent_path() / "wfcli/notifications.json"}) ||
			!pick(source.builds,
				{paths->data / "games/warframe/builds.term", paths->state.parent_path() / "wfcli/builds.term"}))
			return fail(Errc::io, "cannot inspect previous Retinue data");
		return source;
	}

	Status Store::initialize(std::string const& directory, int root, std::optional<Import> const& source)
	{
		if (::faccessat(root, "state.db", F_OK, AT_SYMLINK_NOFOLLOW) == 0)
		{
			if (source) return fail(Errc::invalid, "service database already exists");
			return {};
		}
		if (errno != ENOENT) return fail(Errc::io, "check service database", errno);
		Result<Notifications> policy = source && source->notifications ?
		                                   read_policy(*source->notifications) :
		                                   Notifications{{0, 0}, Mode::off, {{"all", "all", "all", "all"}}};
		if (!policy) return std::unexpected(policy.error());
		Result<Groups> groups = source && source->builds ? read_groups(*source->builds) : Groups{};
		if (!groups) return std::unexpected(groups.error());
		// Do not pair a fresh database with another database's recovery files.
		for (auto name : {"state.db-journal", "state.db-wal", "state.db-shm"})
		{
			if (::faccessat(root, name, F_OK, AT_SYMLINK_NOFOLLOW) == 0)
				return fail(Errc::invalid, "service database recovery files exist");
			if (errno != ENOENT) return fail(Errc::io, "check service database recovery files", errno);
		}
		Staged next{directory + "/.state-import-XXXXXX"};
		int fd = ::mkostemp(next.path.data(), O_CLOEXEC);
		if (fd < 0)
		{
			next.path.clear();
			return fail(Errc::io, "create staged store", errno);
		}
		::close(fd);
		{
			Initial initial{*policy, *groups};
			auto store = open(next.path, Access::existing, &initial);
			if (!store) return std::unexpected(store.error());
		}
		// Independently exercise the same read-only startup path a new generation
		// needs. Publication must never displace an existing store.
		{
			auto store = open(next.path, Access::probe);
			if (!store) return std::unexpected(store.error());
			auto seen = (*store)->load(0);
			if (!seen || seen->cursor != policy->cursor || seen->mode != policy->mode ||
				seen->filters != policy->filters)
				return fail(Errc::invalid, "verify initial service settings");
			if (auto ok = (*store)->verify_groups(*groups); !ok) return ok;
		}
		if (::renameat2(AT_FDCWD, next.path.c_str(), root, "state.db", RENAME_NOREPLACE))
		{
			if (errno == EEXIST) return fail(Errc::invalid, "service database already exists");
			return fail(Errc::io, "publish service database", errno);
		}
		next.path.clear();
		if (::fsync(root)) return fail(Errc::io, "database published but directory sync failed", errno);
		return {};
	}
} // namespace retinue::service
