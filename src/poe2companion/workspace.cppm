module;
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.poe2.companion.workspace;
export import retinue.poe2.companion.preferences;
import retinue.settings;

export namespace retinue::poe2::companion
{
	struct Note
	{
		static constexpr std::size_t max_lines = 512, max_line_bytes = 4096, max_text_bytes = 65536;

		std::string title, icon;
		std::vector<std::string> lines;
		bool image{};
		std::optional<std::size_t> original{};

		std::string problem() const;
	};

	struct Notebook
	{
		session::SettingsFile source;
		std::vector<Note> entries;
		static Result<Notebook> read(std::filesystem::path const&);
	};

	struct SavedItem
	{
		std::string base, category, instrument;
		std::optional<ProfileId> profile;
		bool legacy_gem{};
	};
	struct Saved
	{
		std::string name, folder, color;
		std::optional<trade::Draft> draft;
		std::optional<std::size_t> original;
		std::optional<SavedItem> item{};
		bool exchange() const
		{
			return (item && !item->instrument.empty()) || (draft && !draft->want.empty());
		}
	};
	struct Library
	{
		std::vector<std::string> folders;
		std::vector<Saved> entries;
		std::map<std::string, std::string> parents, colors;

		bool valid() const;
		std::string path(std::string const& folder) const;
		void change_folder(unsigned index, std::string replacement);
		Result<trade::Collection> subtree(unsigned index) const;
	};

	enum class Document
	{
		settings,
		market,
		notes
	};
	class Workspace
	{
		std::array<std::optional<session::SettingsFile>, 3> sources_;

	public:
		Settings settings;
		Library market;
		std::filesystem::path notes_path;
		std::vector<Note> notes;
		std::array<std::string, 3> issues;
		static Workspace open(std::filesystem::path const& directory);
		void accept_notes(Result<Notebook>);
		Status save(Document);
	};
} // namespace retinue::poe2::companion
