module;

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

export module retinue.settings;
import retinue.result;

export namespace retinue::session
{
	// The accepted bytes are also the edit precondition. A missing document
	// and a document that could not be read are different states.
	class SettingsFile
	{
		std::filesystem::path path_;
		std::size_t limit_{};
		std::optional<std::string> contents_;

	public:
		static Result<SettingsFile> open(std::filesystem::path path, std::size_t limit);
		auto const& contents() const
		{
			return contents_;
		}
		Status replace(std::string bytes, bool preserve_mode = false);
		Status erase();

	private:
		Status commit(std::optional<std::string> bytes, bool preserve_mode);
	};
} // namespace retinue::session
