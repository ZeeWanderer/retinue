#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <utility>
#include <vector>
#include <webp/encode.h>
#include <doctest/doctest.h>

import retinue.test;
import retinue.files;
import retinue.pictures;
import retinue.session.service;

namespace
{
	using namespace retinue;
	using namespace retinue::session;
	namespace fs = std::filesystem;

	Status drain(Pictures& pictures)
	{
		auto until = Poll::Clock::now() + std::chrono::seconds(5);
		while (pictures.busy())
		{
			Poll poll;
			pictures.watch(poll);
			REQUIRE(poll.wait(until));
			REQUIRE(Poll::Clock::now() < until);
			auto result = pictures.advance();
			if (!result) return result;
		}
		return {};
	}

	struct PictureFiles
	{
		compute::Executor executor{2};
		fs::path root, source, cache;
		std::uint64_t size{};

		PictureFiles()
		{
			auto path = (fs::temp_directory_path() / "retinue-pictures-XXXXXX").string();
			REQUIRE(::mkdtemp(path.data()));
			root = path;
			source = root / "source.png";
			cache = root / "thumbnails";
			REQUIRE(fs::copy_file(fs::path(TEST_ART) / "warframe/platinum.png", source));
			size = fs::file_size(source);
		}

		~PictureFiles()
		{
			std::error_code ec;
			fs::remove_all(root, ec);
		}

		Result<Picture> load(unsigned edge = 8, std::string digest = TEST_ICON_DIGEST)
		{
			auto pictures = test::take(Pictures::open(executor, nullptr, cache));
			PictureRequest request{std::move(digest), source, size, PictureSlot{nullptr}, edge};
			REQUIRE(pictures->demand({&request, 1}));
			if (auto ok = drain(*pictures); !ok) return std::unexpected(ok.error());
			REQUIRE(request.slot());
			return request.slot();
		}

		fs::path thumbnail() const
		{
			for (auto const& entry : fs::directory_iterator(cache))
				if (entry.path().extension() == ".thumb") return entry.path();
			FAIL("expected a published thumbnail");
			return {};
		}
	};

	TEST_CASE("a new loader reuses a verified rendition without its source until cleared")
	{
		PictureFiles f;
		auto empty = test::take(thumbnail_storage(f.cache, false, {}));
		CHECK(empty.directory == f.cache.string());
		CHECK(empty.files == 0);
		CHECK_FALSE(fs::exists(f.cache));
		REQUIRE(f.load(0));
		CHECK_FALSE(fs::exists(f.cache));
		auto cold = test::take(f.load());
		REQUIRE(fs::remove(f.source));
		auto warm = test::take(f.load());
		CHECK(std::max(warm->width(), warm->height()) == 8);
		CHECK(test::take(paint::png(*warm)) == test::take(paint::png(*cold)));
		CHECK_FALSE(f.load(7));
		CHECK_FALSE(f.load(8, std::string(64, '0')));
		CHECK_FALSE(f.load(0));

		auto usage = test::take(thumbnail_storage(f.cache, false, {}));
		CHECK(usage.epoch == 0);
		CHECK_FALSE(usage.game);
		CHECK_FALSE(usage.cleared_bytes);
		CHECK(usage.files == 1);
		CHECK(usage.images == 1);
		CHECK(usage.bytes == fs::file_size(f.thumbnail()));
		auto cleared = test::take(thumbnail_storage(f.cache, true, {}));
		CHECK(cleared.cleared_bytes == usage.bytes);
		CHECK(cleared.files == 0);
		CHECK(cleared.images == 0);
		CHECK(cleared.bytes == 0);
		CHECK(test::take(thumbnail_storage(f.cache, false, {})).files == 0);
		auto missing = f.load();
		REQUIRE_FALSE(missing);
		CHECK(missing.error().code == Errc::io);
		CHECK(missing.error().detail == ENOENT);
	}

	TEST_CASE("corrupt, oversized and mis-keyed thumbnails fall back to source and are replaced")
	{
		PictureFiles f;
		REQUIRE(f.load());
		auto path = f.thumbnail();
		auto valid = test::take(files::read(path, 65536));
		SUBCASE("bad checksum with decodable pixels")
		{
			auto altered = valid;
			altered.front() ^= 1;
			REQUIRE(files::publish(path, altered));
		}
		SUBCASE("oversized")
		{
			fs::resize_file(path, 64 * 1024 * 1024);
		}
		SUBCASE("intact smaller rendition under the wrong key")
		{
			REQUIRE(fs::remove(path));
			REQUIRE(f.load(7));
			fs::rename(f.thumbnail(), path);
		}
		fs::rename(f.source, f.root / "hidden.png");
		auto unavailable = f.load();
		REQUIRE_FALSE(unavailable);
		CHECK(unavailable.error().detail == ENOENT);
		fs::rename(f.root / "hidden.png", f.source);
		REQUIRE(f.load());
		CHECK(test::take(files::read(path, 65536)) == valid);
		REQUIRE(fs::remove(f.source));
		REQUIRE(f.load());
	}

	TEST_CASE("thumbnail maintenance skips unrelated names, links, pipes and directories")
	{
		PictureFiles f;
		REQUIRE(f.load());
		auto path = f.thumbnail();
		auto bytes = fs::file_size(path);
		auto other = [&](char edge)
		{
			auto name = path.filename().string();
			name[name.rfind('-') + 1] = edge;
			return f.cache / name;
		};
		auto link = other('1'), pipe = other('2'), folder = other('3'), hard = other('4');
		fs::create_symlink(f.source, link);
		REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
		fs::create_directory(folder);
		fs::create_hard_link(f.source, hard);
		REQUIRE(files::publish(f.cache / "other.thumb", "unrelated"));
		REQUIRE(files::publish(path.string() + ".tmp", "in progress"));
		REQUIRE(files::publish(folder / path.filename(), "nested"));
		std::stop_source cancelled;
		cancelled.request_stop();
		auto stopped = thumbnail_storage(f.cache, true, cancelled.get_token());
		REQUIRE_FALSE(stopped);
		CHECK(stopped.error().code == Errc::cancelled);
		CHECK(test::take(thumbnail_storage(f.cache, false, {})).files == 1);
		CHECK(test::take(thumbnail_storage(f.cache, true, {})).cleared_bytes == bytes);
		CHECK_FALSE(fs::exists(path));
		CHECK(fs::is_symlink(link));
		CHECK(fs::is_fifo(pipe));
		CHECK(fs::is_regular_file(hard));
		CHECK(fs::exists(folder / path.filename()));
		CHECK(fs::exists(f.cache / "other.thumb"));
		CHECK(fs::exists(path.string() + ".tmp"));
		CHECK(fs::file_size(f.source) == f.size);
	}

	TEST_CASE("unavailable thumbnail storage never prevents verified source display")
	{
		PictureFiles f;
		SUBCASE("not a directory")
		{
			REQUIRE(files::publish(f.cache, "leave alone"));
			CHECK_FALSE(thumbnail_storage(f.cache, false, {}));
			REQUIRE(f.load());
			CHECK(test::take(files::read(f.cache, 64)) == "leave alone");
		}
		SUBCASE("directory symlink")
		{
			fs::create_directory_symlink(f.root, f.cache);
			CHECK_FALSE(thumbnail_storage(f.cache, true, {}));
			REQUIRE(f.load());
			CHECK(test::take(thumbnail_storage(f.root, false, {})).files == 0);
		}
		SUBCASE("entry symlink")
		{
			REQUIRE(f.load());
			auto path = f.thumbnail();
			REQUIRE(fs::remove(path));
			fs::create_symlink(f.source, path);
			REQUIRE(f.load());
			CHECK(fs::is_symlink(path));
			CHECK(fs::file_size(f.source) == f.size);
		}
	}

	TEST_CASE("only a refreshed descriptor retries pinned failures and retains successful pixels")
	{
		PictureFiles f;
		auto pictures = test::take(Pictures::open(f.executor, nullptr, f.cache));
		PictureRequest request{TEST_ICON_DIGEST, f.root / "bad.png", f.size, PictureSlot{nullptr}, 8,
			service::ReadImage{service::ImageSource::wf_catalog, "icon.png"}};
		REQUIRE(files::publish(request.path, std::string(f.size, 'x')));
		REQUIRE(pictures->demand({&request, 1}));
		REQUIRE_FALSE(drain(*pictures));
		auto failed = pictures->take_outcomes();
		REQUIRE(failed.results.size() == 1);
		CHECK_FALSE(failed.results.front().decoded);
		CHECK(test::take(thumbnail_storage(f.cache, false, {})).files == 0);
		request.path = f.source;
		REQUIRE(pictures->demand({&request, 1}));
		CHECK_FALSE(pictures->busy());
		CHECK_FALSE(request.slot());
		request.retry = true;
		REQUIRE(pictures->demand({&request, 1}));
		REQUIRE(drain(*pictures));
		auto pinned = request.slot();
		REQUIRE(pinned);
		auto recovered = pictures->take_outcomes();
		REQUIRE(recovered.results.size() == 1);
		CHECK(recovered.results.front().decoded);
		REQUIRE(thumbnail_storage(f.cache, true, {}));
		REQUIRE(fs::remove(f.source));
		REQUIRE(pictures->demand({&request, 1}));
		CHECK_FALSE(pictures->busy());
		CHECK(request.slot() == pinned);
		CHECK(pictures->take_outcomes().results.empty());
	}

	TEST_CASE("a scene shares one verified image, releases unused pixels and ignores obsolete work")
	{
		compute::Executor executor(2);
		auto pictures = test::take(Pictures::open(executor));
		PictureSlot first{nullptr}, second{nullptr}, late{nullptr};
		auto png = std::filesystem::path(TEST_ART) / "warframe/platinum.png";
		auto size = std::filesystem::file_size(png);
		auto digest = std::string(TEST_ICON_DIGEST);
		PictureRequest pair[]{{digest, png, size, first}, {digest, png, size, second}};
		pair[0].origin = service::ReadImage{service::ImageSource::wf_catalog, "one.png"};
		pair[1].origin = service::ReadImage{service::ImageSource::wf_catalog, "two.png"};
		REQUIRE(pictures->demand(pair));
		CHECK_FALSE(first());
		REQUIRE(drain(*pictures));
		REQUIRE(first());
		CHECK(first() == second());
		auto good = pictures->take_outcomes();
		REQUIRE(good.results.size() == 2);
		CHECK(good.results.front().name == "one.png");
		CHECK(good.results.back().name == "two.png");
		CHECK(good.results.front().decoded);
		CHECK(good.results.back().decoded);
		std::weak_ptr<paint::Image const> prior = first();
		PictureRequest reuse[]{{digest, png, size, late}};
		REQUIRE(pictures->demand(reuse));
		CHECK_FALSE(pictures->busy());
		CHECK(first() == late());
		auto original = pictures->bytes();
		auto edge = std::max(first()->width(), first()->height());
		REQUIRE(edge > 8);
		PictureSlot small{nullptr}, shared{nullptr};
		PictureRequest scaled[]{
			{digest, png, size, first}, {digest, png, size, small, 8}, {digest, png, size, shared, 8}};
		REQUIRE(pictures->demand(scaled));
		REQUIRE(drain(*pictures));
		REQUIRE(small());
		CHECK(small() == shared());
		CHECK(small() != first());
		CHECK(std::max(small()->width(), small()->height()) == 8);
		auto thumbnail = pictures->bytes() - original;
		CHECK(thumbnail <= 8 * 8 * 4);
		REQUIRE(pictures->demand(std::span(scaled).subspan(1)));
		CHECK(pictures->bytes() == thumbnail);
		REQUIRE(pictures->demand({}));
		CHECK(pictures->bytes() == 0);
		first.set(nullptr);
		second.set(nullptr);
		late.set(nullptr);
		CHECK(prior.expired());

		REQUIRE(pictures->demand(pair));
		REQUIRE(pictures->demand({}));
		REQUIRE(drain(*pictures));
		CHECK_FALSE(first());
		CHECK_FALSE(second());
		CHECK(pictures->take_outcomes().results.empty());
		reuse[0].digest = std::string(64, '0');
		reuse[0].origin = pair[0].origin;
		REQUIRE(pictures->demand(reuse));
		auto rejected = drain(*pictures);
		REQUIRE_FALSE(rejected);
		CHECK(rejected.error().code == Errc::invalid);
		CHECK_FALSE(late());
		auto bad = pictures->take_outcomes();
		REQUIRE(bad.results.size() == 1);
		CHECK(bad.results.front().name == "one.png");
		CHECK_FALSE(bad.results.front().decoded);
	}

	TEST_CASE("artwork reports batch by source and retries never replace a later observation")
	{
		using namespace std::chrono_literals;
		using service::ImageSource;
		using service::ReportArtwork;
		ArtworkChecks checks;
		const auto now = Poll::Clock::now();
		ReportArtwork batch;
		for (unsigned i = 0; i < ReportArtwork::limit; ++i)
			batch.results.emplace_back(ImageSource::wf_catalog, std::to_string(i) + ".png", false);
		checks.observe(std::move(batch), now);
		CHECK_FALSE(checks.next(now));
		auto sent = checks.next(now + 100ms);
		REQUIRE(sent);
		CHECK(sent->results.size() == ReportArtwork::limit);
		checks.observe(
			{{{ImageSource::wf_catalog, "0.png", true}, {ImageSource::wf_market, "0.png", false}}}, now + 101ms);
		CHECK_FALSE(checks.next(now + 1s));
		checks.finish(false, now + 1s);
		CHECK_FALSE(checks.next(now + 2s));
		auto retry = checks.next(now + 3s);
		REQUIRE(retry);
		REQUIRE(retry->results.size() == ReportArtwork::limit);
		CHECK(retry->results.front().source == ImageSource::wf_market);
		CHECK_FALSE(retry->results.front().decoded);
		CHECK(retry->results[1].name == "0.png");
		CHECK(retry->results[1].decoded);
		checks.finish(true, now + 3s);
		auto tail = checks.next(now + 3s);
		REQUIRE(tail);
		REQUIRE(tail->results.size() == 1);
		checks.finish(true, now + 3s);
		CHECK_FALSE(checks.deadline());
	}

	TEST_CASE("the installed catalog is the only source of named icons")
	{
		PictureFiles f;
		auto index = f.root / "icons.txt";
		auto load = [&](std::string text)
		{
			REQUIRE(files::publish(index, text));
			return load_icons(f.root, "icons.txt");
		};
		REQUIRE(fs::copy_file(fs::path(TEST_ART) / "wfgui/ui/nav_builds.svg", f.root / "vector.svg"));
		REQUIRE(files::publish(f.root / "unused.png", "unrelated"));
		CHECK_FALSE(load_icons(f.root, "icons.txt"));
		CHECK_FALSE(load("icon\n"));
		CHECK_FALSE(load("icon\t../source.png\n"));
		CHECK_FALSE(load("icon\tsource.png\nicon\tvector.svg\n"));
		auto icons = test::take(load("icon\tsource.png\ntool\tvector.svg\n"));
		CHECK(icons.size() == 2);
		CHECK(icons.at("icon").bitmap());
		CHECK_FALSE(icons.at("tool").bitmap());
	}

	TEST_CASE("WebP respects the pixel limit and produces premultiplied pixels")
	{
		std::uint8_t rgba[] = {255, 0, 0, 128, 0, 255, 0, 255};
		std::uint8_t* data{};
		auto bytes = WebPEncodeLosslessRGBA(rgba, 2, 1, 8, &data);
		REQUIRE(bytes > 0);
		auto encoded = std::as_bytes(std::span(data, bytes));
		CHECK_FALSE(paint::Image::decode(encoded, 1));
		auto image = test::take(paint::Image::decode(encoded, 2));
		WebPFree(data);
		REQUIRE(image.width() == 2);
		REQUIRE(image.height() == 1);
		auto buffer = test::take(paint::Buffer::allocate({2, 1}));
		paint::Recorder list;
		list.draw(paint::Picture{std::move(image), {0, 0, 2, 1}});
		paint::Output surface({2, 1});
		compute::Executor executor(1);
		compute::Graph graph;
		auto target =
			test::take(surface.prepare(std::move(buffer), {})).encode(graph, test::take(std::move(list).finish()));
		auto output = test::take(test::run(executor, std::move(graph), target).second.get());
		CHECK(output.buffer().pixels()[0] == 0x80800000u);
		CHECK(output.buffer().pixels()[1] == 0xff00ff00u);
	}
} // namespace
