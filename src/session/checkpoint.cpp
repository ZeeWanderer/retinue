module;

#include <cerrno>
#include <charconv>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <yyjson.h>

module retinue.launch;

namespace retinue::session
{
	namespace
	{
		constexpr int seals = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL;
		constexpr std::size_t maximum = 40u << 20;

		bool number(std::string_view token, auto& result)
		{
			auto end = token.data() + token.size();
			auto parsed = std::from_chars(token.data(), end, result);
			return parsed.ec == std::errc{} && parsed.ptr == end;
		}

		Result<Resume> decode(Replacement config, int fd, pid_t owner)
		{
			std::string data;
			char block[16384];
			for (;;)
			{
				auto n = ::read(fd, block, sizeof(block));
				if (n < 0 && errno == EINTR) continue;
				if (n < 0) return fail(Errc::io, "read reload checkpoint", errno);
				if (!n) break;
				if (data.size() + n > maximum) return fail(Errc::invalid, "reload checkpoint too large");
				data.append(block, n);
			}
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(data.data(), data.size(), 0), yyjson_doc_free);
			if (!doc) return fail(Errc::decode, "invalid reload JSON");
			auto* root = yyjson_doc_get_root(doc.get());
			auto* path = yyjson_obj_get(root, "installed");
			auto* process = yyjson_obj_get(root, "child");
			auto* payload = yyjson_obj_get(root, "state");
			if (yyjson_obj_size(root) != 5 || !process || !payload ||
				yyjson_get_uint(yyjson_obj_get(root, "schema")) != config.schema ||
				yyjson_get_uint(yyjson_obj_get(root, "owner")) != unsigned(owner) || !yyjson_is_str(path) ||
				yyjson_get_str(path)[0] != '/' || std::strlen(yyjson_get_str(path)) != yyjson_get_len(path))
				return fail(Errc::invalid, "incompatible reload checkpoint");
			Resume out{yyjson_get_str(path), {}, {}};
			if (!yyjson_is_null(process))
			{
				auto pid = yyjson_get_uint(yyjson_obj_get(process, "pid"));
				auto started = yyjson_get_uint(yyjson_obj_get(process, "started"));
				if (yyjson_obj_size(process) != 2 || !pid || pid > INT_MAX)
					return fail(Errc::invalid, "invalid reload child");
				auto child = identify(pid_t(pid), owner);
				if (!child || child->started != started) return fail(Errc::invalid, "stale reload child");
				out.child = *child;
			}
			std::unique_ptr<char, decltype(&std::free)> json(yyjson_val_write(payload, 0, nullptr), std::free);
			if (!json || !config.validate(json.get())) return fail(Errc::invalid, "incompatible reload state");
			out.state = json.get();
			return out;
		}
	} // namespace

	std::string detail::ready(Replacement config)
	{
		return std::string(config.application) + "-reload/" + std::to_string(config.schema) + "\n";
	}

	Result<Fd> detail::seal(
		Replacement config, std::string const& installed, std::optional<ProcessId> child, std::string_view state)
	{
		if (state.size() > maximum || !config.validate(state)) return fail(Errc::invalid, "reload payload");
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> doc(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		auto* d = doc.get();
		if (!d) return fail(Errc::allocation, "reload document");
		auto* root = yyjson_mut_obj(d);
		yyjson_mut_doc_set_root(d, root);
		auto* process = child ? yyjson_mut_obj(d) : yyjson_mut_null(d);
		if (!root || !process || !yyjson_mut_obj_add_uint(d, root, "schema", config.schema) ||
			!yyjson_mut_obj_add_uint(d, root, "owner", ::getpid()) ||
			!yyjson_mut_obj_add_str(d, root, "installed", installed.c_str()) ||
			!yyjson_mut_obj_add_val(d, root, "child", process) ||
			!yyjson_mut_obj_add_val(d, root, "state", yyjson_mut_rawn(d, state.data(), state.size())) ||
			(child && (!yyjson_mut_obj_add_uint(d, process, "pid", child->pid) ||
						  !yyjson_mut_obj_add_uint(d, process, "started", child->started))))
			return fail(Errc::allocation, "reload fields");
		std::size_t length{};
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_write(d, 0, &length), std::free);
		if (!bytes || length > maximum) return fail(Errc::invalid, "encode reload checkpoint");
		auto name = std::string(config.application) + "-reload";
		Fd file(::memfd_create(name.c_str(), MFD_CLOEXEC | MFD_ALLOW_SEALING));
		if (file.get() < 0) return fail(Errc::io, "reload descriptor", errno);
		if (file.get() <= STDERR_FILENO)
		{
			file = Fd(::fcntl(file.get(), F_DUPFD_CLOEXEC, 3));
			if (file.get() < 0) return fail(Errc::io, "reserve reload descriptor", errno);
		}
		for (std::size_t at = 0; at < length;)
		{
			auto n = ::write(file.get(), bytes.get() + at, length - at);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "write reload checkpoint", errno);
			at += n;
		}
		if (::fcntl(file.get(), F_ADD_SEALS, seals) < 0 || ::lseek(file.get(), 0, SEEK_SET) < 0)
			return fail(Errc::io, "seal reload checkpoint", errno);
		return file;
	}

	Result<bool> Replacement::enabled() const
	{
		auto* value = std::getenv(enable_env);
		if (!value || std::strcmp(value, "1") == 0) return true;
		if (std::strcmp(value, "0") == 0) return false;
		return fail(Errc::invalid, "reload setting must be 0 or 1");
	}

	bool Replacement::check() const
	{
		auto active = enabled();
		if (!active || !*active || !decode(*this, STDIN_FILENO, ::getppid())) return false;
		auto text = detail::ready(*this);
		return std::fwrite(text.data(), 1, text.size(), stdout) == text.size();
	}

	Result<std::optional<Resume>> Replacement::resume() const
	{
		auto* value = std::getenv(handoff_env);
		if (!value) return std::nullopt;
		int fd{};
		auto active = enabled();
		if (!active || !*active || !number(value, fd) || fd <= STDERR_FILENO)
			return fail(Errc::invalid, "invalid handoff descriptor");
		auto flags = ::fcntl(fd, F_GET_SEALS);
		if (flags < 0 || (flags & seals) != seals) return fail(Errc::invalid, "unsealed handoff");
		Fd file(fd);
		::unsetenv(handoff_env);
		if (::lseek(fd, 0, SEEK_SET) < 0) return fail(Errc::io, "rewind checkpoint", errno);
		auto result = decode(*this, fd, ::getpid());
		if (!result) return std::unexpected(result.error());
		return std::move(*result);
	}

} // namespace retinue::session
