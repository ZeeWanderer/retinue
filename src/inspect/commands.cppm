module;

#include <args.hxx>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>

export module retinue.inspect.commands;
import retinue.result;
import retinue.arguments;

export namespace retinue::inspect
{
	using arguments::Branch;
	using arguments::Commands;
	using arguments::Option;
	using arguments::Options;
	using arguments::String;

	bool number(std::string_view in, auto& value)
	{
		auto end = in.data() + in.size();
		auto [at, error] = std::from_chars(in.data(), end, value);
		return error == std::errc{} && at == end;
	}

	bool address(std::string_view word, std::uint64_t& value)
	{
		bool hex = word.starts_with("0x") || word.starts_with("0X");
		if (hex) word.remove_prefix(2);
		auto [last, ec] = std::from_chars(word.begin(), word.end(), value, hex ? 16 : 10);
		return ec == std::errc{} && last == word.end();
	}

	int usage(std::string_view reason)
	{
		std::fprintf(stderr, "retinue-inspect: %.*s\n", int(reason.size()), reason.data());
		return 2;
	}

	int finish(Status result)
	{
		if (result) return 0;
		auto error = result.error();
		if (error.code == Errc::io && error.detail == EPIPE && error.operation == "write diagnostic output") return 0;
		std::fprintf(stderr, "retinue-inspect: %.*s\n", int(error.operation.size()), error.operation.data());
		return 1;
	}

} // namespace retinue::inspect
