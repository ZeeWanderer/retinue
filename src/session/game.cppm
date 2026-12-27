module;

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>

export module retinue.game;
export import retinue.launch;

export namespace retinue::session
{
	enum class Role
	{
		unrelated,
		launcher,
		game
	};

	struct GamePolicy
	{
		Role (*classify)(std::string_view executable, std::string_view arguments);
		bool (*accept_image)(std::string_view path);
		bool uses_proton_prefix;
	};

	struct Loaded
	{
		ProcessId process;
		std::string path;
		std::uint64_t base;
		dev_t device;
		ino_t inode;
	};

	struct Proton
	{
		std::optional<std::string> compat_data;
		std::optional<std::string> wine_prefix;
		std::map<std::string, std::string> runtime;
	};

	struct Running
	{
		std::optional<Loaded> game;
		std::optional<ProcessId> launcher;
		Proton proton;
	};

	struct FileIdentity
	{
		std::string sha256;
		std::uint64_t size;
		std::optional<std::uint64_t> modified_ms;
	};

	struct Executable
	{
		FileIdentity identity;
		std::string bytes;
		struct stat snapshot;
		[[nodiscard]] bool unchanged(std::filesystem::path const& path) const;
	};

	Result<Executable> read_executable(std::filesystem::path const& path);
	Result<Executable> read_executable(Loaded const& image);
	Result<Running> discover(GamePolicy game, std::optional<pid_t> pid = {});
	Result<Loaded> process_image(pid_t pid);
	Result<FileIdentity> fingerprint(std::filesystem::path const& path);
	Result<FileIdentity> fingerprint(Loaded const& image);
} // namespace retinue::session
