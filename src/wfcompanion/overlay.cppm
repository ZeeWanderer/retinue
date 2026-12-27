module;
#include <string_view>

export module retinue.wf.overlay;
export import :model;

export namespace retinue::wf
{
	void list_previews(bool animated);
	Status replay(char const* path, bool selection);
	Status preview(bool video, std::string_view name, char const* target, char const* background, char const* era,
		char const* scan);
} // namespace retinue::wf
