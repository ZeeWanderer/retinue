#include <array>
#include <map>
#include <utility>
#include <cstdlib>
#include <expected>
#include <optional>
#include <vector>
#include <filesystem>
#include <fstream>
#include <string>
#include <doctest/doctest.h>
import retinue.poe2.companion.workspace;

namespace
{
	using namespace retinue::poe2::companion;
	namespace fs = std::filesystem;
	struct Profile
	{
		fs::path root;
		Profile()
		{
			auto path = (fs::temp_directory_path() / "retinue-settings-XXXXXX").string();
			REQUIRE(::mkdtemp(path.data()));
			root = path;
		}
		~Profile()
		{
			std::error_code ec;
			fs::remove_all(root, ec);
		}
	};

	TEST_CASE("edits preserve unrelated preferences and refuse concurrent replacement")
	{
		Profile p;
		auto file = p.root / "evaluate.json";
		std::ofstream(file) << R"({"league":"Standard","other":{"flag":"preserve-me"}})";
		auto first = Workspace::open(p.root);
		auto second = Workspace::open(p.root);
		CHECK(first.settings.league == "Standard");
		first.settings.xp = true;
		REQUIRE(first.save(Document::settings));
		second.settings.league = "Other";
		CHECK_FALSE(second.save(Document::settings));
		std::ifstream in(file);
		std::string contents;
		std::getline(in, contents, '\0');
		CHECK(contents.contains("preserve-me"));
		auto loaded = Workspace::open(p.root);
		CHECK(loaded.settings.xp);
		CHECK(loaded.settings.league == "Standard");
	}

	TEST_CASE("duplicate presets carry their extension fields through a move and subsequent rename")
	{
		Profile p;
		auto file = p.root / "evaluate.json";
		std::ofstream(file) << R"({"presets":{"commands":[{"name":"Town","text":"/town","extra":"tag-one"},
        {"name":"Town","text":"/town","extra":"tag-two"}]}})";
		auto data = Workspace::open(p.root);
		auto& rows = data.settings.presets;
		REQUIRE(rows.size() == 2);
		std::swap(rows[0], rows[1]);
		REQUIRE(data.save(Document::settings));
		rows[0].name = "Moved";
		REQUIRE(data.save(Document::settings));
		std::ifstream in(file);
		std::string result;
		std::getline(in, result, '\0');
		REQUIRE(result.contains("tag-one"));
		REQUIRE(result.contains("tag-two"));
		CHECK(result.find("tag-two") < result.find("tag-one"));
		auto saved = Workspace::open(p.root);
		REQUIRE(saved.settings.presets.size() == 2);
		CHECK(saved.settings.presets.front().name == "Moved");
	}

	TEST_CASE("an unreadable document cannot be replaced by an empty model or block another document")
	{
		Profile p;
		std::ofstream(p.root / "market.json") << "invalid";
		auto data = Workspace::open(p.root);
		CHECK_FALSE(data.issues[unsigned(Document::market)].empty());
		CHECK_FALSE(data.save(Document::market));
		data.notes.push_back({"Shopping", "", {"Boots"}, false});
		REQUIRE(data.save(Document::notes));
		auto again = Workspace::open(p.root);
		REQUIRE(again.notes.size() == 1);
		CHECK(again.notes[0].lines[0] == "Boots");
	}

	TEST_CASE("saved item identity survives opening an existing library and replacing a favorite")
	{
		Profile p;
		std::ofstream(p.root / "market.json")
		    << R"([{"name":"Orbs","text":"item","base_type":"Divine Orb","exchange_id":"divine",
        "currency":"exalted","filters":{"property.stock":{"enabled":true,"min":"3","max":"7"}},"conditions":[],"level":{}}])";
		auto data = Workspace::open(p.root);
		REQUIRE(data.market.entries.size() == 1);
		auto& entry = data.market.entries.front();
		REQUIRE(entry.draft);
		REQUIRE(entry.item);
		CHECK(entry.exchange());
		CHECK(entry.draft->groups.empty());
		CHECK(entry.draft->stock.min == 3);
		CHECK(entry.draft->stock.max == 7);
		entry.original.reset();
		entry.item->profile = ProfileId{retinue::poe2::companion::Profile::custom, 4};
		REQUIRE(data.save(Document::market));
		auto again = Workspace::open(p.root);
		REQUIRE(again.market.entries.size() == 1);
		auto& copy = again.market.entries.front();
		REQUIRE(copy.item);
		REQUIRE(copy.draft);
		CHECK(copy.item->instrument == "divine");
		CHECK(copy.item->base == "Divine Orb");
		CHECK(copy.item->profile == entry.item->profile);
		CHECK(copy.draft->stock.min == 3);
	}

	TEST_CASE("legacy condition keys and stock aliases never reinterpret native search documents")
	{
		Profile p;
		std::ofstream(p.root / "market.json") << R"([
			{"name":"Inherited","text":"ring","filters":{},"conditions":["mirrored","split","sanctified","corrupted"]},
			{"name":"Ambiguous","text":"orb","exchange_id":"divine","conditions":[],
			 "filters":{"stock":{"min":"1"},"property.stock":{"min":"3"}}}
		])";
		auto files = Workspace::open(p.root);
		auto& entries = files.market.entries;
		REQUIRE(entries.size() == 2);
		REQUIRE(entries[0].draft);
		CHECK(entries[0].draft->rarity.empty());
		CHECK(
			entries[0].draft->conditions == (std::vector<std::string>{"Mirrored", "Split", "Sanctified", "Corrupted"}));
		CHECK_FALSE(entries[1].draft);
		trade::Draft current;
		current.copied_item = "ring";
		current.conditions = {"Identified"};
		entries.push_back({"Current", "", "", current, {}});
		current.rarity = "any";
		entries.push_back({"Any", "", "", current, {}});
		REQUIRE(files.save(Document::market));
		auto reopened = Workspace::open(p.root);
		auto& rows = reopened.market.entries;
		REQUIRE(rows.size() == 4);
		CHECK_FALSE(rows[1].draft);
		REQUIRE(rows[2].draft);
		CHECK(rows[2].draft->conditions == current.conditions);
		CHECK(rows[2].draft->rarity.empty());
		REQUIRE(rows[3].draft);
		CHECK(rows[3].draft->rarity == "any");
	}

	TEST_CASE("folder changes survive reload and keep the subtree, its colors and direct searches distinct")
	{
		Profile p;
		auto data = Workspace::open(p.root);
		auto& lib = data.market;
		lib.folders = {"Child", "Root", "Middle"};
		lib.parents = {{"Middle", "Root"}, {"Child", "Middle"}};
		lib.colors["Middle"] = "sky-blue";
		trade::Draft d;
		d.base = "Ring";
		lib.entries.push_back({"Direct", "Middle", "", d, {}});
		lib.entries.push_back({"Deep", "Child", "", d, {}});
		REQUIRE(data.save(Document::market));
		lib.change_folder(2, "New");
		REQUIRE(data.save(Document::market));
		auto second = Workspace::open(p.root);
		auto& read = second.market;
		REQUIRE(read.entries.size() == 2);
		REQUIRE(read.folders.size() == 3);
		CHECK(read.path("Child") == "Root / New / Child");
		CHECK(read.entries[0].folder == "New");
		auto tree = read.subtree(2);
		REQUIRE(tree);
		REQUIRE(tree->size() == 4);
		CHECK((*tree)[0].color == "sky-blue");
		CHECK((*tree)[1].name == "Child");
		CHECK((*tree)[2].name == "Direct");
		CHECK((*tree)[2].parent == 0);
		CHECK((*tree)[3].parent == 1);
		read.change_folder(2, {});
		REQUIRE(second.save(Document::market));
		auto final = Workspace::open(p.root);
		REQUIRE(final.market.entries.size() == 2);
		CHECK(final.market.entries[0].folder.empty());
		CHECK(final.market.entries[1].folder == "Child");
		CHECK(final.market.path("Child") == "Root / Child");
		CHECK(final.market.colors.empty());
	}

	TEST_CASE("malformed trees cannot be written or shared and unsupported searches cannot silently disappear")
	{
		Profile p;
		auto data = Workspace::open(p.root);
		auto& lib = data.market;
		lib.folders = {"a", "b"};
		lib.parents = {{"a", "b"}, {"b", "a"}};
		CHECK_FALSE(lib.subtree(0));
		CHECK_FALSE(data.save(Document::market));
		CHECK_FALSE(fs::exists(p.root / "market.json"));
		lib.parents.erase("a");
		lib.entries.push_back({"Legacy", "b", "", {}, {}});
		CHECK_FALSE(lib.subtree(0));
		CHECK(lib.valid());
		lib.entries[0].folder = "missing";
		CHECK_FALSE(lib.valid());
	}

	TEST_CASE("preferences preserve profile identities, thresholds, bindings and unrelated options on disk")
	{
		Profile p;
		CHECK(Workspace::open(p.root).settings.tips.has_value());
		auto file = p.root / "evaluate.json";
		std::ofstream(file) << R"({"presets":{"stash_wheel":true},"keys":{"market":{"symbol":77,"alt":true}}})";
		auto data = Workspace::open(p.root);
		auto& s = data.settings;
		CHECK_FALSE(s.tips);
		CHECK(s.keys[unsigned(Shortcut::market)].symbol == 'm');
		s.tips.emplace()[unsigned(Tip::price)] = true;
		s.keys[0] = {'j', true};
		REQUIRE(s.stash_wheel);
		s.wheel = true;
		s.command_wheel = true;
		s.inbox.position = std::array{1400u, 23000u};
		s.windows[Panel::settings] = {84.5, 24};
		s.windows[Panel::evaluate] = {396, 81.75};
		s.windows[Panel::inspect] = {969, 94};
		s.windows[Panel::mini] = {652, 8};
		s.windows[Panel::recap_mini] = {270, 240};
		s.windows[Panel::recap_full] = {150, 128};
		s.inbox.visibility = "always";
		s.inbox.bottom_up = true;
		s.inbox.request_volume = 25;
		s.inbox.request_sound = false;
		s.inbox.arrival_volume = 45;
		s.inbox.party = true;
		s.replies.groups[0][0] = "Hi {trader}!";
		s.replies.groups[1].push_back("Buying {itemname}?");
		s.replies.groups[2].push_back("Interested.");
		s.presets.push_back({"Armour", "armour", 6, true});
		s.presets.push_back({"Hideout", "/hideout", 10, false});
		auto& book = s.profiles;
		auto& rule = book.rules.emplace_back();
		rule.key = {retinue::poe2::companion::Profile::custom, book.next_id++};
		rule.name = "Flasks";
		rule.applies.back() = true;
		rule.lower = -20;
		rule.types = {"implicit", "explicit"};
		book.defaults.back() = rule.key;
		book.show_hidden = true;
		std::swap(book.rules.front(), book.rules.back());
		s.warnings.clear();
		s.warnings["MapMonsterDamageIncrease"].minimum = 30;
		s.warnings["MapPlayerMaximumResists"].maximum = -5;
		REQUIRE(data.save(Document::settings));
		auto loaded = Workspace::open(p.root);
		CHECK(loaded.settings == s);
		std::ifstream in(file);
		std::string bytes;
		std::getline(in, bytes, '\0');
		CHECK(bytes.contains("stash_wheel"));
		s.presets[1].key = 6;
		CHECK_FALSE(data.save(Document::settings));
		s.presets[1].key = 10;
		book.rules.front().name = "quick price";
		CHECK_FALSE(data.save(Document::settings));
		CHECK(Workspace::open(p.root).settings == loaded.settings);
	}

} // namespace

namespace
{
	std::string notebook_bytes(Profile const& p)
	{
		std::ifstream in(p.root / "notes.json");
		std::string bytes;
		std::getline(in, bytes, '\0');
		return bytes;
	}

	TEST_CASE("notebooks with more than 512 notes keep extension fields across moves and edits")
	{
		Profile p;
		{
			std::ofstream out(p.root / "notes.json");
			out << R"({"extra":{"revision":18446744073709551617},"notes":[)"
			    << R"({"title":"Route","icon":"A","image":true,"lines":["/missing/map.png"],"tag":"first-row"},)";
			for (int i = 0; i < 511; ++i) out << R"({"title":"Route","icon":"","image":false,"lines":["text"]},)";
			out << R"({"title":"Route","icon":"","image":false,"lines":[""," Text ",""],"tag":"last-row"}]})";
		}
		auto data = Workspace::open(p.root);
		REQUIRE(data.notes.size() == 513);
		std::swap(data.notes.front(), data.notes.back());
		REQUIRE(data.save(Document::notes));
		data.notes.front().title = "Edited";
		REQUIRE(data.save(Document::notes));
		auto bytes = notebook_bytes(p);
		CHECK(bytes.contains("18446744073709551617"));
		REQUIRE(bytes.contains("first-row"));
		CHECK(bytes.find("last-row") < bytes.find("first-row"));
		auto loaded = Workspace::open(p.root);
		REQUIRE(loaded.notes.size() == 513);
		CHECK(loaded.notes.front().title == "Edited");
		CHECK(loaded.notes.front().lines == (std::vector<std::string>{"", " Text ", ""}));
		CHECK(loaded.notes.back().image);
		CHECK(loaded.notes.back().lines == std::vector<std::string>{"/missing/map.png"});
		loaded.notes.erase(loaded.notes.begin());
		REQUIRE(loaded.save(Document::notes));
		bytes = notebook_bytes(p);
		CHECK_FALSE(bytes.contains("last-row"));
		CHECK(bytes.contains("first-row"));
	}

	TEST_CASE("note limits count label characters and body bytes without line separators")
	{
		Profile p;
		auto data = Workspace::open(p.root);
		std::string mark = "\xf0\x9f\x8c\x90";
		Note limit{std::string(63, 'a') + mark, mark + mark + mark, {}};
		limit.lines.assign(16, std::string(4092, 'x') + mark);
		limit.lines.resize(512);
		data.notes.push_back(limit);
		REQUIRE(data.save(Document::notes));
		auto loaded = Workspace::open(p.root);
		REQUIRE(loaded.notes.size() == 1);
		CHECK(loaded.notes.front().title == limit.title);
		CHECK(loaded.notes.front().icon == limit.icon);
		CHECK(loaded.notes.front().lines == limit.lines);
		auto before = notebook_bytes(p);
		auto& note = loaded.notes.front();
		SUBCASE("65 characters")
		{
			note.title += "a";
		}
		SUBCASE("four characters")
		{
			note.icon += "a";
		}
		SUBCASE("513 lines")
		{
			note.lines.emplace_back();
		}
		SUBCASE("4097 bytes on one line")
		{
			note.lines = {note.lines.front() + "x"};
		}
		SUBCASE("65537 bytes overall")
		{
			note.lines.back() = "x";
		}
		SUBCASE("control in text")
		{
			note.lines = {"text\tmore"};
		}
		SUBCASE("blank body")
		{
			note.lines = {"", " \xc2\xa0"};
		}
		SUBCASE("relative image")
		{
			note.image = true;
			note.lines = {"map.png"};
		}
		SUBCASE("stale row")
		{
			note.original = 1;
		}
		CHECK_FALSE(loaded.save(Document::notes));
		CHECK(notebook_bytes(p) == before);
	}

	TEST_CASE("a malformed note blocks the entire notebook and cannot be overwritten")
	{
		Profile p;
		auto path = p.root / "notes.json";
		auto data = Workspace::open(p.root);
		data.notes.push_back({"Original", "", {"text"}});
		REQUIRE(data.save(Document::notes));
		for (auto row :
			{R"({"title":"A","image":false,"lines":["text"]})", R"({"title":"A","icon":"","lines":["text"]})",
				R"({"title":"A","icon":false,"image":false,"lines":["text"]})",
				R"({"title":"A","icon":"","image":0,"lines":["text"]})",
				R"({"title":"A","title":"B","icon":"","image":false,"lines":["text"]})",
				R"({"title":" \u3000","icon":"","image":false,"lines":["text"]})",
				R"({"title":"A\u009f","icon":"","image":false,"lines":["text"]})",
				R"({"title":"A","icon":"1234","image":false,"lines":["text"]})",
				R"({"title":"A","icon":"\u007f","image":false,"lines":["text"]})",
				R"({"title":"A","icon":"","image":false,"lines":[]})",
				R"({"title":"A","icon":"","image":false,"lines":["","\u2028 "]})",
				R"({"title":"A","icon":"","image":false,"lines":["text\nmore"]})",
				R"({"title":"A","icon":"","image":false,"lines":["text",null]})",
				R"({"title":"A","icon":"","image":true,"lines":["https://example.com/image.png"]})",
				R"({"title":"A","icon":"","image":true,"lines":["/map.png",""]})",
				R"({"title":"A","icon":"","image":true,"lines":["/map\u0000.png"]})"})
		{
			CAPTURE(row);
			std::string bytes = R"({"notes":[{"title":"Good","icon":"","image":false,"lines":["ok"]},)";
			bytes += row;
			bytes += "]}";
			std::ofstream(path) << bytes;
			CHECK_FALSE(data.save(Document::notes));
			auto rejected = Workspace::open(p.root);
			CHECK_FALSE(rejected.issues[unsigned(Document::notes)].empty());
			CHECK(rejected.notes.empty());
			rejected.notes.push_back({"Replacement", "", {"new"}});
			CHECK_FALSE(rejected.save(Document::notes));
			CHECK(notebook_bytes(p) == bytes);
		}
	}

	TEST_CASE("the 4 MiB limit includes notebook extensions and the encoded edits")
	{
		Profile p;
		auto path = p.root / "notes.json";
		constexpr std::size_t limit = 4u << 20;
		std::string bytes = R"({"extra":"","notes":[{"title":"A","icon":"","image":false,"lines":["text"]}]})";
		bytes.insert(bytes.find("\"\"") + 1, limit - bytes.size(), 'x');
		std::ofstream(path) << bytes;
		auto data = Workspace::open(p.root);
		REQUIRE(data.notes.size() == 1);
		data.notes.front().title = "B";
		REQUIRE(data.save(Document::notes));
		REQUIRE(fs::file_size(path) == limit);
		data.notes.front().title = "BC";
		CHECK_FALSE(data.save(Document::notes));
		auto loaded = Workspace::open(p.root);
		REQUIRE(loaded.notes.size() == 1);
		CHECK(loaded.notes.front().title == "B");
		std::ofstream(path, std::ios::app) << ' ';
		auto oversized = Workspace::open(p.root);
		CHECK_FALSE(oversized.issues[unsigned(Document::notes)].empty());
		CHECK_FALSE(oversized.save(Document::notes));
		CHECK(fs::file_size(path) == limit + 1);
	}
} // namespace
