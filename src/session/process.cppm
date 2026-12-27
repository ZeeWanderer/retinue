module;

#include <cerrno>
#include <charconv>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <optional>
#include <string>
#include <string_view>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

export module retinue.process;
export import retinue.loop;

export namespace retinue::session
{
	struct ProcessId
	{
		pid_t pid;
		std::uint64_t started;
		bool operator==(ProcessId const&) const = default;
	};

	Result<ProcessId> identify(pid_t pid, std::optional<pid_t> owner = std::nullopt)
	{
		auto number = [](std::string_view token, auto& value)
		{
			auto end = token.data() + token.size();
			auto parsed = std::from_chars(token.data(), end, value);
			return parsed.ec == std::errc{} && parsed.ptr == end;
		};
		auto path = "/proc/" + std::to_string(pid) + "/stat";
		Fd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
		if (fd.get() < 0) return fail(Errc::io, "open game identity", errno);
		char data[4096];
		auto n = ::read(fd.get(), data, sizeof(data));
		if (n < 0) return fail(Errc::io, "read game identity", errno);
		std::string_view fields(data, n);
		// The parenthesized comm field can contain spaces and closing parentheses.
		auto end = fields.rfind(')');
		if (end == fields.npos) return fail(Errc::decode, "game stat");
		fields.remove_prefix(end + 1);
		ProcessId child{pid, 0};
		for (int index = 3; index <= 22; ++index)
		{
			if (!fields.starts_with(' ')) return fail(Errc::decode, "game stat");
			fields.remove_prefix(1);
			auto token = fields.substr(0, fields.find(' '));
			pid_t parent{};
			if (index == 4 && owner && (!number(token, parent) || parent != *owner))
				return fail(Errc::invalid, "game is no longer our child");
			if (index == 22 && !number(token, child.started)) return fail(Errc::decode, "game start time");
			fields.remove_prefix(token.size());
		}
		return child;
	}

	// Acquire the lifetime first so PID reuse during validation cannot leave
	// a descriptor following a different, live process.
	Result<Fd> pin_process(ProcessId process)
	{
		if (process.pid <= 0) return fail(Errc::invalid, "invalid process");
		Fd handle(::pidfd_open(process.pid, 0));
		if (handle.get() < 0) return fail(Errc::io, "open process lifetime", errno);
		auto path = "/proc/" + std::to_string(process.pid);
		struct stat info{};
		if (::stat(path.c_str(), &info) || info.st_uid != ::geteuid() || identify(process.pid) != process)
			return fail(Errc::invalid, "stale process identity");
		return handle;
	}
} // namespace retinue::session
