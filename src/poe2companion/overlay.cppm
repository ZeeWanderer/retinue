module;
#include <filesystem>

export module retinue.poe2.companion.overlay;
export import retinue.poe2.companion.presentation;

export namespace retinue::poe2::companion
{
	Result<Assets> open_art(std::filesystem::path root = {});
	ui::ViewTree overlay(Panels&, Assets, int width, int height, bool returning_hud = false);
} // namespace retinue::poe2::companion
