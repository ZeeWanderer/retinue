module;
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.world;
import retinue.daemon.products;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service::world_data
{
	namespace
	{
		// Provider identifiers are ASCII, but their displayed values need not be.
		std::string identifier(std::string_view key)
		{
			std::string name(key);
			for (char& c : name)
				if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
			return name;
		}
	} // namespace

	DictionaryPin decode_dictionary(Vocabulary vocabulary, std::string const& bytes)
	{
		auto doc = parse(bytes);
		auto* root = yyjson_doc_get_root(doc.get());
		if (!yyjson_is_obj(root)) return {};
		auto dictionary = std::make_shared<Dictionary>();
		dictionary->vocabulary = vocabulary;
		dictionary->revision = content_revision(bytes);
		auto read = [&](yyjson_val* section, yyjson_val* descriptions = nullptr)
		{
			auto it = yyjson_obj_iter_with(section);
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				auto* obj = yyjson_obj_iter_get_val(key);
				auto code = text(key);
				auto name = text(obj);
				if (name.empty()) name = field(obj, "value");
				if (name.empty()) name = field(obj, "name");
				if (code.empty() || name.empty()) continue;
				auto& term = dictionary->entries[identifier(code)];
				term.name = name;
				term.faction = field(obj, "faction");
				term.description =
					descriptions ? text(yyjson_obj_getn(descriptions, code.data(), code.size())) : field(obj, "desc");
			}
		};
		if (vocabulary == Vocabulary::sortie)
		{
			read(yyjson_obj_get(root, "bosses"));
			read(yyjson_obj_get(root, "modifierTypes"), yyjson_obj_get(root, "modifierDescriptions"));
		}
		else read(root);
		if (dictionary->entries.empty()) return {};
		return dictionary;
	}

	Term const* Labels::find(std::string_view key, Vocabulary vocabulary) const
	{
		if (key.empty()) return nullptr;
		for (auto const& source : sources)
		{
			if (source->vocabulary != vocabulary) continue;
			auto it = source->entries.find(identifier(key));
			if (it != source->entries.end()) return &it->second;
		}
		return nullptr;
	}

	std::string Labels::name(std::string_view key, Vocabulary vocabulary) const
	{
		if (auto* entry = find(key, vocabulary)) return entry->name;
		return std::string(key);
	}
} // namespace retinue::service::world_data
