module;

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.output;
import retinue.result;
export import retinue.document;

namespace retinue::inspect
{
	using namespace std::chrono;

	export class Record : public json::Document
	{
	public:
		Status print(char const* record = nullptr, char const* stream = "daemon.subscription")
		{
			if (record)
			{
				auto* data = std::exchange(root, yyjson_mut_obj(doc));
				auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
				if (!field("schema", "wfinspect.stream") || !number("schema_version", 1) ||
					!number("emitted_at_unix_ms", now) || !field("stream", stream) || !field("record", record) ||
					!put("data", data))
					return fail(Errc::allocation, "stream record");
			}
			yyjson_mut_doc_set_root(doc, root);
			std::unique_ptr<char, decltype(&std::free)> json(
				yyjson_mut_write(doc, record ? 0 : YYJSON_WRITE_PRETTY, nullptr), std::free);
			if (!json) return fail(Errc::decode, "invalid dataset JSON");
			if (std::puts(json.get()) < 0 || std::fflush(stdout))
				return fail(Errc::io, "write diagnostic output", errno);
			return {};
		}
	};

	export struct Fields : json::Object
	{
		using Object::Object;
		void probe(this auto const& self, auto const& result, auto render)
		{
			if (!result)
			{
				self.text("status", "unavailable");
				self.text("reason", result.error().operation);
				return;
			}
			self.text("status", "available");
			render(self.object("value"), *result);
		}
		void probe(this auto const& self, char const* key, auto const& result, auto render)
		{
			self.object(key).probe(result, render);
		}
	};
} // namespace retinue::inspect
