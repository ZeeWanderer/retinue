module;

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <picosha2.h>

module retinue.pictures;
import :thumbnails_p;
import retinue.compute;
import retinue.operation;
import retinue.session.service;

namespace retinue::session
{
	Result<IconCatalog> load_icons(std::filesystem::path const& root, std::filesystem::path const& index)
	{
		std::ifstream catalog(root / index);
		IconCatalog icons;
		for (std::string line; std::getline(catalog, line);)
		{
			auto split = line.find('\t');
			if (!split || split == std::string::npos) return fail(Errc::invalid, "invalid icon entry");
			auto path = line.substr(split + 1);
			if (path.starts_with('/') || path.contains("..") || path.contains('\0') ||
				!(path.ends_with(".png") || path.ends_with(".svg")))
				return fail(Errc::invalid, "invalid icon path");
			auto asset = paint::Asset::open((root / path).c_str());
			if (!asset) return std::unexpected(asset.error());
			if (!icons.emplace(line.substr(0, split), std::move(*asset)).second)
				return fail(Errc::invalid, "duplicate icon");
		}
		if (!catalog.eof() || catalog.bad() || icons.empty()) return fail(Errc::io, "missing icon catalog");
		return icons;
	}

	namespace
	{
		constexpr std::size_t max_image_pixels = 4 * 1024 * 1024;
		constexpr std::size_t max_scene_pixels = 16 * 1024 * 1024;

		struct File
		{
			std::string digest, path;
			std::uint64_t size;
			std::size_t pixels;
			unsigned edge;

			bool valid() const
			{
				return thumbnails::valid_digest(digest) && size && size <= 8 * 1024 * 1024 && path.starts_with('/') &&
				       !path.contains('\0');
			}
		};

		using Bytes = std::vector<unsigned char>;

		Result<Bytes> read_object(File const& file)
		{
			if (!file.valid()) return fail(Errc::invalid, "image descriptor");
			Fd fd(::open(file.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
			if (fd.get() < 0) return fail(Errc::io, "open image object", errno);
			struct stat st{};
			if (::fstat(fd.get(), &st) || !S_ISREG(st.st_mode) || std::uint64_t(st.st_size) != file.size)
				return fail(Errc::invalid, "image object size");
			Bytes data(file.size);
			for (std::size_t offset = 0; offset < data.size();)
			{
				auto n = ::read(fd.get(), data.data() + offset, data.size() - offset);
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "read image object", n < 0 ? errno : 0);
				offset += n;
			}
			return data;
		}

		Result<paint::Image> render(File const& file, Bytes const& data)
		{
			if (picosha2::hash256_hex_string(data) != file.digest) return fail(Errc::invalid, "image digest mismatch");
			auto image =
				paint::Image::decode(std::as_bytes(std::span(data)), file.edge ? max_image_pixels : file.pixels);
			if (!image || !file.edge) return image;
			auto w = image->width(), h = image->height();
			double factor = std::min(1., double(file.edge) / std::max(w, h));
			auto width = std::max(1, int(std::round(w * factor)));
			auto height = std::max(1, int(std::round(h * factor)));
			if (std::size_t(width) * height > file.pixels) return fail(Errc::invalid, "picture scene budget");
			if (factor == 1.) return image;
			return image->resample(width, height);
		}

		struct Rendered
		{
			paint::Image image;
			std::string encoded;
		};
	} // namespace

	Result<service::ArtworkUsage> thumbnail_storage(std::string const& directory, bool clear, std::stop_token stop)
	{
		return thumbnails::storage(directory, clear, stop);
	}

	struct Pictures::State
	{
		struct Entry
		{
			File file;
			std::vector<PictureSlot> slots;
			Picture image;
			std::optional<service::ReadImage> origin;
			std::vector<service::ReadImage> aliases;
			bool missing{};
			bool failed{};
		};
		using Key = std::pair<std::string, unsigned>;
		std::map<Key, Entry> demand;
		std::map<Key, Read> repairs;
		std::optional<Key> active;
		compute::Executor& executor;
		Report report;
		std::string thumbnail_directory;
		Operation<paint::Image> pending;
		service::ReportArtwork outcomes;

		void observed(Entry const& entry, bool decoded)
		{
			for (auto& source : entry.aliases)
				if (source.source != service::ImageSource::poe_cdn)
					outcomes.results.emplace_back(source.source, source.name, decoded);
		}

		State(compute::Executor& pool, Report handler, std::string directory)
			: executor(pool), report(handler), thumbnail_directory(std::move(directory))
		{
		}

		Status load(File file)
		{
			compute::Graph graph;
			if (thumbnail_directory.empty() || !file.edge || file.edge > thumbnails::max_edge || !file.valid())
			{
				auto bytes = graph.blocking([file](std::stop_token) { return read_object(file); });
				auto pixels = graph.produce(
					[file = std::move(file)](compute::Team&, Bytes const& data) { return render(file, data); }, bytes);
				return pending.start(executor, std::move(graph), pixels);
			}

			auto cache = graph.blocking([directory = thumbnail_directory, digest = file.digest, edge = file.edge](
											std::stop_token) { return thumbnails::lookup(directory, digest, edge); });
			auto hit = graph.produce([edge = file.edge, pixels = file.pixels](compute::Team&, auto const& entry)
				{ return thumbnails::decode(entry, edge, pixels); }, cache);
			auto bytes = graph.blocking(
				[file](std::stop_token, auto const& cached) -> Result<Bytes>
				{
					if (cached) return Bytes{};
					return read_object(file);
				},
				hit);
			auto rendered = graph.produce(
				[file = std::move(file)](
					compute::Team&, auto const& cached, Bytes const& data, auto const& entry) -> Result<Rendered>
				{
					if (cached) return Rendered{*cached, {}};
					auto image = render(file, data);
					if (!image) return std::unexpected(image.error());
					auto encoded = thumbnails::encode(entry, *image, file.edge);
					return Rendered{std::move(*image), std::move(encoded)};
				},
				hit, bytes, cache);
			auto pixels = graph.blocking(
				[](std::stop_token stop, Rendered const& result, auto const& entry)
				{
					if (!stop.stop_requested()) entry.publish(result.encoded);
					return result.image;
				},
				rendered, cache);
			return pending.start(executor, std::move(graph), pixels);
		}

		void reject(Entry& entry, Error error, Status& status)
		{
			entry.failed = true;
			if (report) report(error);
			else status = std::unexpected(error);
		}

		Status schedule()
		{
			if (active) return {};
			Status status;
			auto remaining = max_scene_pixels;
			Entry* next = nullptr;
			for (auto& [key, entry] : demand)
			{
				if (entry.image) remaining -= std::size_t(entry.image->width()) * entry.image->height();
				else if (entry.failed) continue;
				else if (entry.missing)
				{
					if (repairs.size() >= 4 || !entry.origin) continue;
					auto& read = repairs[key];
					auto ok = read.start(std::move(*entry.origin), Poll::Clock::now() + std::chrono::seconds(30));
					entry.origin.reset();
					if (!ok)
					{
						repairs.erase(key);
						reject(entry, ok.error(), status);
					}
				}
				else if (!next) next = &entry;
			}
			if (!next) return status;
			auto file = next->file;
			file.pixels = std::min(remaining, max_image_pixels);
			if (auto ok = load(std::move(file)); !ok) return ok;
			active.emplace(next->file.digest, next->file.edge);
			return status;
		}
	};

	Pictures::Pictures(std::unique_ptr<State> state) : state_(std::move(state)) {}
	Pictures::~Pictures() = default;

	Result<std::unique_ptr<Pictures>> Pictures::open(
		compute::Executor& executor, Report handler, std::string thumbnail_directory)
	{
		auto state = std::make_unique<State>(executor, handler, std::move(thumbnail_directory));
		if (auto ok = state->pending.open(); !ok) return std::unexpected(ok.error());
		return std::unique_ptr<Pictures>(new Pictures(std::move(state)));
	}

	Status Pictures::demand(std::span<PictureRequest const> values)
	{
		auto& s = *state_;
		for (auto& [_, entry] : s.demand)
		{
			entry.slots.clear();
			entry.aliases.clear();
		}
		for (auto& value : values)
		{
			if (value.digest.empty()) continue;
			auto [it, inserted] = s.demand.try_emplace(State::Key{value.digest, value.edge});
			auto& entry = it->second;
			if (inserted || (entry.failed && value.retry))
			{
				entry.file = {value.digest, value.path, value.size, 0, value.edge};
				entry.origin = value.origin;
				entry.failed = entry.missing = false;
			}
			entry.slots.push_back(value.slot);
			if (value.origin) entry.aliases.push_back(*value.origin);
			if (entry.image) value.slot.set(entry.image);
		}
		std::erase_if(s.demand, [](auto& pair) { return pair.second.slots.empty(); });
		std::erase_if(s.repairs, [&](auto& pair) { return !s.demand.contains(pair.first); });
		return s.schedule();
	}

	Status Pictures::advance()
	{
		auto& s = *state_;
		if (!busy()) return {};
		Status status;
		// Unlink does not affect already open files. Only a descriptor whose
		// open lost the race needs another read, never a decode or digest failure.
		for (auto it = s.repairs.begin(); it != s.repairs.end();)
		{
			auto response = it->second.take(Poll::Clock::now());
			if (response && !*response)
			{
				++it;
				continue;
			}
			auto& entry = s.demand.find(it->first)->second;
			auto* file = response && **response ? std::get_if<service::ImageObject>(&***response) : nullptr;
			if (file && file->digest == entry.file.digest && file->size == entry.file.size)
			{
				entry.file.path = std::move(file->path);
				entry.missing = false;
			}
			else s.reject(entry, {Errc::io, "artwork changed or unavailable"}, status);
			it = s.repairs.erase(it);
		}
		if (s.active)
		{
			auto result = s.pending.take();
			if (!result) return status;
			auto it = s.demand.find(*s.active);
			s.active.reset();
			if (it != s.demand.end())
			{
				auto& entry = it->second;
				auto& image = *result;
				if (image)
				{
					entry.image = std::make_shared<paint::Image>(std::move(*image));
					s.observed(entry, true);
					for (auto& slot : entry.slots) slot.set(entry.image);
				}
				else if (entry.origin && image.error().code == Errc::io && image.error().detail == ENOENT)
				{
					entry.missing = true;
				}
				else
				{
					s.observed(entry, false);
					s.reject(entry, image.error(), status);
				}
			}
		}
		if (auto ok = s.schedule(); !ok) return ok;
		return status;
	}

	service::ReportArtwork Pictures::take_outcomes()
	{
		return std::exchange(state_->outcomes, {});
	}

	bool Pictures::busy() const
	{
		return state_->active.has_value() || !state_->repairs.empty();
	}

	std::size_t Pictures::bytes() const
	{
		std::size_t size{};
		for (auto& [_, entry] : state_->demand)
			if (entry.image) size += std::size_t(entry.image->width()) * entry.image->height() * 4;
		return size;
	}

	void Pictures::watch(Poll& poll) const
	{
		state_->pending.watch(poll);
		std::optional<Poll::Clock::time_point> until;
		for (auto& [_, read] : state_->repairs) read.watch(poll, until);
		if (until) poll.wake_at(*until);
	}
} // namespace retinue::session
