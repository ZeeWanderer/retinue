module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/pidfd.h>
#include <unistd.h>
#include <utility>
#include <vector>

module retinue.wf.screens;
import retinue.wf.commands;
import retinue.wf.image_p;
import retinue.pixels;
import retinue.tool;
import retinue.window_capture;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono_literals;
		using paint::PixelRows;

		struct Crop
		{
			int left, top, width, height;
		};
		struct Layout
		{
			double top, bottom, card, gap, bar_top, bar_bottom;
		};
		constexpr Layout layouts[]{// Exclude the card's bottom rule: it can absorb the second text line.
			{.3815, .4255, .121, .0053, .431, .458}, {.4027, .437, .1005, .0052, .441, .464}};

		bool close_color(std::uint32_t a, std::uint32_t b, int limit)
		{
			int d = 0;
			for (int shift : {0, 8, 16})
			{
				int v = int((a >> shift) & 255) - int((b >> shift) & 255);
				d += v * v;
			}
			return d < limit * limit;
		}

		// A reward has a thin continuous bar below the name. Probe its side,
		// avoiding the central ornament. A flat background is not a bar.
		bool has_bar(PixelRows image, Crop region)
		{
			auto [x, y, w, h] = region;
			if (w < 12 || h < 3 || x < 0 || x + w > image.size.width || y < 0 || y + h > image.size.height)
				return false;
			int mid = y + h / 2;
			auto row = image[mid];
			for (int i = x + w / 6 + 1; i < x + w * 5 / 6; ++i)
				if (!close_color(row[i - 1], row[i], 45)) return false;
			int hits = 0;
			for (int i = x; i < x + w; ++i)
			{
				int top = mid, bottom = mid;
				while (top > y && close_color(image[top - 1][i], image[top][i], 32)) --top;
				while (bottom + 1 < y + h && close_color(image[bottom + 1][i], image[bottom][i], 32)) ++bottom;
				auto thickness = bottom - top + 1;
				if (thickness >= 2 && thickness <= h * .30) ++hits;
			}
			return hits * 3 >= w * 2;
		}

		std::vector<Crop> rewards(PixelRows image)
		{
			auto [w, h] = image.size;
			auto reference = h * (16. / 9.);
			for (auto layout : layouts)
			{
				int band = 4 * int(reference * layout.card) + 3 * int(reference * layout.gap);
				int y = int(h * layout.bar_top);
				int height = int((int(h * layout.bar_bottom) - y) * .9);
				constexpr double probes[][2] = {{.40, .535}, {.28, .665}, {.15, .78}, {.01, .91}};
				for (int count = 4; count > 0; --count)
				{
					auto bar = [&](double offset)
					{
						return has_bar(image, {w / 2 - band / 2 + int(band * offset), y, int(band * .08), height});
					};
					if (!std::ranges::any_of(probes[count - 1], bar)) continue;
					bool tall = w == 2560 && h == 1600;
					int width = int(std::round(reference * layout.card * (tall ? .9 : 1)));
					int gap = int(std::round(reference * layout.gap));
					int x = (w - count * width - (count - 1) * gap) / 2;
					int top = int(std::round(h * layout.top * (tall ? 1.04 : 1)));
					int bottom = int(std::round(h * layout.bottom * (tall ? 1.013 : 1)));
					std::vector<Crop> slots;
					for (int i = 0; i < count; ++i) slots.push_back({x + i * (width + gap), top, width, bottom - top});
					return slots;
				}
			}
			return {};
		}

		Result<session::Fd> page(PixelRows image, Crop crop)
		{
			auto [x, y, w, h] = crop;
			if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > image.size.width || y + h > image.size.height ||
				w > 4096 || h > 1024 || w * h > 1'000'000)
				return fail(Errc::invalid, "relic text outside window");
			constexpr int border = 24;
			int width = w * 3 + 2 * border, height = h * 3 + 2 * border;
			std::string pixels = "P5\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
			auto header = pixels.size();
			pixels.resize(header + width * height, char(255));
			auto luma = [](std::uint32_t color)
			{
				return int(54 * ((color >> 16) & 255) + 183 * ((color >> 8) & 255) + 19 * (color & 255));
			};
			// Sample only the text, enlarging it before thresholding to retain thin strokes.
			for (int j = 0; j < h * 3; ++j)
			{
				auto a = image[y + j / 3] + x, b = image[y + std::min(j / 3 + 1, h - 1)] + x;
				auto dst = pixels.data() + header + (j + border) * width + border;
				for (int i = 0; i < w; ++i)
				{
					auto sample = [&](int k)
					{
						return (3 - j % 3) * luma(a[k]) + (j % 3) * luma(b[k]);
					};
					auto left = sample(i), right = sample(std::min(i + 1, w - 1));
					for (int t = 0; t < 3; ++t) *dst++ = (3 - t) * left + t * right >= 135 * 256 * 9 ? 0 : char(255);
				}
			}
			session::Fd result(::memfd_create("relic-label", MFD_CLOEXEC));
			if (result.get() < 3 || ::write(result.get(), pixels.data(), pixels.size()) != ssize_t(pixels.size()))
				return fail(Errc::io, "prepare OCR crop");
			return result;
		}

		Result<std::string> program()
		{
			if (auto custom = std::getenv("WFCOMPANION_TESSERACT"); custom && *custom) return custom;
			auto path = std::getenv("PATH");
			std::string directories = path ? path : "";
			directories += ":/home/linuxbrew/.linuxbrew/bin:/usr/local/bin:/usr/bin";
			for (std::string_view dirs = directories; !dirs.empty();)
			{
				auto split = dirs.find(':');
				if (split && dirs.front() == '/')
				{
					auto location = std::string(dirs.substr(0, split)) + "/tesseract";
					if (::access(location.c_str(), X_OK) == 0) return location;
				}
				if (split == dirs.npos) break;
				dirs.remove_prefix(split + 1);
			}
			return fail(Errc::io, "Tesseract not installed");
		}

		// One Tesseract invocation for the squad. Its list and each PGM are private
		// descriptors. Page separators preserve the ordinal even for an empty crop.
		Result<std::string> text(PixelRows image, std::span<Crop const> crops, std::stop_token stop)
		{
			auto exe = program();
			if (!exe) return std::unexpected(exe.error());
			session::Fd list(::memfd_create("relic-pages", MFD_CLOEXEC));
			session::Fd output(::memfd_create("relic-text", MFD_CLOEXEC));
			if (list.get() < 3 || output.get() < 3) return fail(Errc::io, "open OCR input");
			auto path = [](int fd)
			{
				return "/proc/self/fd/" + std::to_string(fd);
			};
			std::vector<session::Fd> files;
			std::vector<int> pass{list.get()};
			for (auto crop : crops)
			{
				if (stop.stop_requested()) return fail(Errc::cancelled, "relic screen closed");
				auto file = page(image, crop);
				if (!file) return std::unexpected(file.error());
				auto line = path(file->get()) + "\n";
				if (::write(list.get(), line.data(), line.size()) != ssize_t(line.size()))
					return fail(Errc::io, "write OCR input");
				pass.push_back(file->get());
				files.push_back(std::move(*file));
			}
			auto source = path(list.get());
			char out[] = "stdout", oem[] = "--oem", lstm[] = "1", psm[] = "--psm", block[] = "6", lang[] = "-l",
				 eng[] = "eng";
			char config[] = "-c",
				 alphabet[] =
					 "tessedit_char_whitelist=ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &-";
			char* argv[]{exe->data(), source.data(), out, oem, lstm, psm, block, lang, eng, config, alphabet, nullptr};
			auto child = session::spawn_tool(argv, {-1, output.get(), -1}, pass);
			if (!child) return std::unexpected(child.error());
			session::Fd pid(::pidfd_open(*child, 0));
			std::stop_callback cancel(stop,
				[&]
				{
					if (pid.get() >= 0) ::pidfd_send_signal(pid.get(), SIGKILL, nullptr, 0);
				});
			auto rc = session::finish_tool(*child, 5s);
			if (stop.stop_requested()) return fail(Errc::cancelled, "relic screen closed");
			if (!rc) return std::unexpected(rc.error());
			if (*rc) return fail(Errc::decode, "Tesseract failed to read relic labels", unsigned(*rc));
			std::string result(8192, '\0');
			auto n = ::pread(output.get(), result.data(), result.size(), 0);
			if (n <= 0 || n == ssize_t(result.size())) return fail(Errc::decode, "missing or excessive relic text");
			result.resize(n);
			return result;
		}

		std::string clean(std::string_view page)
		{
			std::string label, word;
			auto append = [&]
			{
				if (word.size() > 2 || word == "&" || word == "Bo" || word == "BO")
				{
					if (!label.empty()) label += ' ';
					label += word == "Fanq" ? "Fang" : word;
				}
				word.clear();
			};
			for (char c : page)
			{
				if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '&' || c == '-') word += c;
				else append();
			}
			append();
			if (label == "Forma Blueprint")
			{
				auto pos = page.find_first_of("123456789");
				if (pos != page.npos)
				{
					auto end = page.find_first_not_of("0123456789", pos);
					auto x = page.find_first_not_of(' ', end);
					if (x != page.npos && (page[x] == 'X' || page[x] == 'x'))
						return std::string(page.substr(pos, end - pos)) + " X " + label;
				}
			}
			return label;
		}

		Result<RelicLabels> read(PixelRows image, Opening opening, std::stop_token stop)
		{
			bool selection = opening.type == warframe::Signal::selection;
			auto [w, h] = image.size;
			if (w < 480 || h < 320 || w > 16384 || h > 16384) return fail(Errc::invalid, "invalid relic window size");
			auto crops = selection ? std::vector<Crop>{{w * 25 / 1000, h * 65 / 1000, w * 150 / 1000, h * 120 / 1000}} :
			                         rewards(image);
			if (crops.empty()) return fail(Errc::decode, "could not identify relic reward slots");
			auto raw = text(image, crops, stop);
			if (!raw) return std::unexpected(raw.error());
			RelicLabels labels{opening, {}, {}, {}, true};
			if (selection)
			{
				std::string letters;
				for (char c : *raw)
				{
					if (c >= 'A' && c <= 'Z') letters += char(c + 32);
					if (c >= 'a' && c <= 'z') letters += c;
				}
				for (std::string_view era : {"lith", "meso", "neo", "axi", "all", "requiem"})
				{
					if (!letters.contains(era)) continue;
					if (!labels.era.empty()) return fail(Errc::decode, "ambiguous relic era");
					labels.era = era;
				}
				if (labels.era.empty()) return fail(Errc::decode, "could not read relic era");
			}
			else
			{
				std::string_view rest = *raw;
				while (!rest.empty())
				{
					auto split = rest.find('\f');
					auto name = clean(rest.substr(0, split));
					if (name.size() < 3 || name.size() > 96) return fail(Errc::decode, "unreadable reward slot");
					labels.names.push_back(std::move(name));
					if (split == rest.npos) break;
					rest.remove_prefix(split + 1);
				}
				if (labels.names.size() != crops.size()) return fail(Errc::decode, "incomplete relic reward labels");
			}
			return labels;
		}
	} // namespace

	Result<RelicLabels> recognize(Opening opening, char const* path, std::stop_token stop)
	{
		if (stop.stop_requested()) return fail(Errc::cancelled, "relic screen closed");
		if (path)
		{
			auto image = saved_image(path);
			if (!image) return std::unexpected(image.error());
			auto pixels = paint::rows(*image);
			if (!pixels) return std::unexpected(pixels.error());
			return read(*pixels, opening, stop);
		}
		auto window = session::capture_window(application, game_class, stop);
		if (!window) return std::unexpected(window.error());
		return read(paint::rows(*window), opening, stop);
	}
} // namespace retinue::wf
