module;

#include <cerrno>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <lexy/action/parse.hpp>
#include <lexy/callback.hpp>
#include <lexy/dsl.hpp>
#include <lexy/input/string_input.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

module retinue.launch;

namespace retinue::session
{
	namespace
	{
		struct Entry;
		using Entries = std::vector<Entry>;
		struct Entry
		{
			std::size_t key_at;
			std::string key;
			std::size_t value_at;
			std::variant<std::string, Entries> value;
		};

		namespace dsl = lexy::dsl;
		struct Word : lexy::token_production
		{
			static constexpr auto escapes =
				lexy::symbol_table<char>.map<'"'>('"').map<'\\'>('\\').map<'n'>('\n').map<'r'>('\r').map<'t'>('\t');
			static constexpr auto rule = dsl::quoted(-dsl::ascii::control, dsl::backslash_escape.symbol<escapes>());
			static constexpr auto value = lexy::as_string<std::string, lexy::utf8_char_encoding>;
		};

		struct Offset
		{
			static constexpr auto rule = dsl::position;
			static constexpr auto value =
				lexy::callback_with_state<std::size_t>([](auto begin, auto position) { return position - begin; });
		};

		struct Contents
		{
			static constexpr auto rule = dsl::curly_bracketed.opt_list(
				dsl::peek(dsl::lit_c<'"'>) >>
				(dsl::p<Offset> + dsl::p<Word> + dsl::p<Offset> + (dsl::p<Word> | dsl::recurse_branch<Contents>)));
			static constexpr auto value = lexy::as_list<Entries>;
		};

		struct Document
		{
			static constexpr auto max_recursion_depth = 24;
			static constexpr auto whitespace =
				dsl::ascii::space | (LEXY_LIT("//") >> dsl::until(dsl::newline).or_eof());
			static constexpr auto rule = dsl::p<Offset> + dsl::p<Word> + dsl::p<Offset> + dsl::p<Contents> + dsl::eof;
			static constexpr auto value = lexy::construct<Entry>;
		};

		template <typename T>
		T const* field(Entries const& entries, char const* key)
		{
			for (auto& entry : entries)
				if (!::strcasecmp(key, entry.key.c_str())) return std::get_if<T>(&entry.value);
			return nullptr;
		}

		Result<std::optional<Entries>> read(std::string const& path, char const* section)
		{
			Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
			if (file.get() < 0)
			{
				if (errno == ENOENT) return std::nullopt;
				return fail(Errc::io, "open Steam metadata", errno);
			}
			struct stat s{};
			if (::fstat(file.get(), &s) || !S_ISREG(s.st_mode) || s.st_size < 1 || s.st_size > (4 << 20))
				return fail(Errc::invalid, "invalid Steam metadata size");
			std::string bytes(s.st_size, '\0');
			for (std::size_t at = 0; at < bytes.size();)
			{
				auto n = ::read(file.get(), bytes.data() + at, bytes.size() - at);
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "read Steam metadata", n < 0 ? errno : 0);
				at += n;
			}
			lexy::string_input<lexy::utf8_char_encoding> input(bytes.data(), bytes.size());
			auto result = lexy::parse<Document>(input, input.data(), lexy::noop);
			if (!result || ::strcasecmp(result.value().key.c_str(), section))
				return fail(Errc::decode, "invalid Steam metadata");
			return std::get<Entries>(std::move(result).value().value);
		}
	} // namespace

	Result<std::optional<LaunchField>> launch_field(std::string_view bytes, unsigned steam_app)
	{
		lexy::string_input<lexy::utf8_char_encoding> input(bytes.data(), bytes.size());
		auto parsed = lexy::parse<Document>(input, input.data(), lexy::noop);
		if (!parsed || ::strcasecmp(parsed.value().key.c_str(), "UserLocalConfigStore"))
			return fail(Errc::decode, "invalid Steam user configuration");
		auto const* parent = &parsed.value();
		auto id = std::to_string(steam_app);
		for (auto key : {"Software", "Valve", "Steam", "apps", id.c_str(), "LaunchOptions"})
		{
			auto* entries = std::get_if<Entries>(&parent->value);
			if (!entries) return fail(Errc::decode, "invalid Steam app path");
			Entry const* found = nullptr;
			for (auto& e : *entries)
				if (!::strcasecmp(e.key.c_str(), key))
				{
					if (found) return fail(Errc::decode, "ambiguous Steam app configuration");
					found = &e;
				}
			if (!found)
			{
				if (std::string_view(key) != "LaunchOptions") return std::nullopt;
				auto at = parent->value_at + 1;
				return LaunchField{at, at, at, {}};
			}
			parent = found;
		}
		auto* command = std::get_if<std::string>(&parent->value);
		if (!command) return fail(Errc::decode, "invalid Steam launch options");
		// Only the quoted token belongs to the edit, not trailing comments or whitespace.
		auto end = parent->value_at + 1;
		while (end < bytes.size() && bytes[end] != '"') end += bytes[end] == '\\' ? 2 : 1;
		if (end >= bytes.size()) return fail(Errc::decode, "invalid Steam launch span");
		return LaunchField{parent->key_at, parent->value_at, end + 1, *command};
	}

	Result<std::vector<std::string>> installations(unsigned steam_app)
	{
		std::vector<std::string> directories;
		auto* home = std::getenv("HOME");
		if (!home || !*home) return fail(Errc::io, "no home directory");
		auto id = std::to_string(steam_app);
		bool found = false;
		std::optional<Error> error;
		for (auto suffix :
			{"/.steam/steam", "/.local/share/Steam", "/.var/app/com.valvesoftware.Steam/.local/share/Steam"})
		{
			std::string root = std::string(home) + suffix;
			struct stat s{};
			if (::stat((root + "/steamapps").c_str(), &s) || !S_ISDIR(s.st_mode)) continue;
			found = true;
			std::vector<std::string> libraries{root};
			auto folders = read(root + "/steamapps/libraryfolders.vdf", "libraryfolders");
			if (!folders) error = folders.error();
			else if (*folders)
			{
				for (auto& entry : **folders)
				{
					if (entry.key.empty() || entry.key.find_first_not_of("0123456789") != entry.key.npos) continue;
					auto* block = std::get_if<Entries>(&entry.value);
					auto* path = block ? field<std::string>(*block, "path") : std::get_if<std::string>(&entry.value);
					if (path && path->starts_with('/') && *path != root) libraries.push_back(*path);
				}
			}
			for (auto& library : libraries)
			{
				auto base = library + "/steamapps/";
				auto app = read(base + "appmanifest_" + id + ".acf", "AppState");
				if (!app)
				{
					error = app.error();
					continue;
				}
				if (!*app) continue;
				auto* dir = field<std::string>(**app, "installdir");
				auto* declared = field<std::string>(**app, "appid");
				if (!dir || dir->empty() || *dir == "." || *dir == ".." || dir->contains('/') ||
					(declared && *declared != id))
				{
					error = Error{Errc::invalid, "invalid Steam app manifest"};
					continue;
				}
				directories.push_back(base + "common/" + *dir);
			}
		}
		if (error && directories.empty()) return std::unexpected(*error);
		if (!found) return fail(Errc::io, "Steam not found");
		return directories;
	}

	Result<std::optional<std::string>> installation(unsigned steam_app)
	{
		auto paths = installations(steam_app);
		if (!paths) return std::unexpected(paths.error());
		if (paths->empty()) return std::nullopt;
		return std::move(paths->front());
	}

} // namespace retinue::session
