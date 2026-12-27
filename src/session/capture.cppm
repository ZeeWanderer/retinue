module;

#include <stop_token>
#include <string>

export module retinue.window_capture;
export import retinue.raster;

export namespace retinue::session
{
	// Synchronous: call from a job or standalone command, never on the desktop event owner.
	Result<paint::Buffer> capture_window(
		std::string const& app_id, std::string const& window_class, std::stop_token stop = {});
} // namespace retinue::session
