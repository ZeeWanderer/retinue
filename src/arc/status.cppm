module;
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <memory>
#include <string>
#include <yyjson.h>

export module retinue.arc.status;
import retinue.launch;

export namespace retinue::arc
{
	int status(bool json)
	{
		constexpr unsigned app_id = 1808500;
		auto install = session::installation(app_id);
		auto* directory = install && *install ? (**install).c_str() : nullptr;
		auto* reason = install ? nullptr : install.error().operation.data();
		if (!json)
		{
			std::puts("ARC Raiders: launch only; gameplay observation is not implemented.");
			if (directory) std::printf("  installed: %s\n", directory);
			else std::printf("  installation: %s\n", reason ? reason : "not found");
			return 0;
		}
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> doc(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		if (!doc) return 1;
		auto* d = doc.get();
		auto* root = yyjson_mut_obj(d);
		yyjson_mut_doc_set_root(d, root);
		auto field = [&](char const* key, char const* value)
		{
			return value ? yyjson_mut_obj_add_str(d, root, key, value) : yyjson_mut_obj_add_null(d, root, key);
		};
		if (!root || !field("game", "arc") || !yyjson_mut_obj_add_uint(d, root, "steam_app_id", app_id) ||
			!field("observation", "not_implemented") || !field("install_directory", directory) ||
			!field("discovery_error", reason))
			return 1;
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_write(d, 0, nullptr), std::free);
		return bytes && std::puts(bytes.get()) >= 0 ? 0 : 1;
	}
} // namespace retinue::arc
