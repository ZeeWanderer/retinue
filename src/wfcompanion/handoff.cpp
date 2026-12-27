module;

#include <cstdlib>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <yyjson.h>

module retinue.wf.client;
import retinue.document;

namespace retinue::wf
{
	Result<std::string> Client::checkpoint() const
	{
		auto inventory = data_.inventory.checkpoint();
		if (!inventory) return std::unexpected(inventory.error());
		auto visibility = commands_.visibility();
		json::Document doc;
		if (!doc.put("inventory", yyjson_mut_rawn(doc.doc, inventory->data(), inventory->size())) ||
			!doc.put("overlay", yyjson_mut_bool(doc.doc, visibility.overlay)) ||
			!doc.put("hud", visibility.hud ? yyjson_mut_bool(doc.doc, *visibility.hud) : yyjson_mut_null(doc.doc)))
			return fail(Errc::allocation, "save companion handoff");
		return doc.encode();
	}

	Result<Handoff> Handoff::decode(std::string_view input)
	{
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(input.data(), input.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* overlay = yyjson_obj_get(root, "overlay");
		auto* hud = yyjson_obj_get(root, "hud");
		auto* inventory = yyjson_obj_get(root, "inventory");
		if (yyjson_obj_size(root) != 3 || !yyjson_is_bool(overlay) || !(yyjson_is_null(hud) || yyjson_is_bool(hud)) ||
			!yyjson_is_obj(inventory))
			return fail(Errc::invalid, "invalid companion handoff");

		std::size_t size{};
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_val_write(inventory, 0, &size), std::free);
		if (!bytes) return fail(Errc::allocation, "restore inventory handoff");
		Handoff state;
		state.visibility.overlay = yyjson_get_bool(overlay);
		if (yyjson_is_bool(hud)) state.visibility.hud = yyjson_get_bool(hud);
		state.inventory.assign(bytes.get(), size);
		return state;
	}

	bool Handoff::compatible(std::string_view input)
	{
		auto saved = decode(input);
		return saved && InventoryStream::compatible(saved->inventory);
	}
} // namespace retinue::wf
