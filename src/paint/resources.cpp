module;

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <blend2d/blend2d.h>
#include <fontconfig/fontconfig.h>
#include <hb-ot.h>
#include <webp/decode.h>

module retinue.media;

namespace retinue::paint
{

	Result<Rect> Path::bounds() const
	{
		if (error_) return fail(Errc::invalid, "path construction", unsigned(error_));
		if (data_.is_empty()) return Rect{};
		BLBox box;
		if (auto error = data_.get_vertex_bounding_box(&box))
			return fail(Errc::invalid, "path bounds", unsigned(error));
		return Rect{box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0};
	}

	Image::Image(BLImage image) : image_(std::move(image))
	{
		// Assign once at pixel creation. An address would make cache collisions
		// depend on the allocator and could be reused after a scene is retired.
		static std::atomic<std::uint64_t> next{1};
		generation_ = next.fetch_add(1, std::memory_order_relaxed);
	}

	Result<Image> Image::open(char const* path)
	{
		BLImage image;
		auto code = image.read_from_file(path);
		if (code != BL_SUCCESS) return fail(Errc::decode, "image file", unsigned(code));
		return Image(std::move(image));
	}

	Result<Image> Image::decode(std::span<std::byte const> encoded, std::size_t max_pixels, int max_side)
	{
		auto fits = [max_pixels, max_side](int w, int h)
		{
			return w > 0 && h > 0 && w <= max_side && h <= max_side && std::size_t(w) <= max_pixels / std::size_t(h);
		};
		auto* data = reinterpret_cast<std::uint8_t const*>(encoded.data());
		auto size = encoded.size();
		if (!size) return fail(Errc::decode, "empty image");
		BLImage image;
		int w, h;
		if (WebPGetInfo(data, size, &w, &h))
		{
			if (!fits(w, h)) return fail(Errc::invalid, "image exceeds pixel budget");
			WebPDecoderConfig config;
			if (!WebPInitDecoderConfig(&config)) return fail(Errc::decode, "WebP decoder");
			BLImageData target;
			if (image.create(w, h, BL_FORMAT_PRGB32) || image.make_mutable(&target))
				return fail(Errc::allocation, "WebP pixels");
			// Decode premultiplied BGRA directly into the little-endian PRGB32 target.
			config.output.colorspace = MODE_bgrA;
			config.output.is_external_memory = 1;
			auto& out = config.output.u.RGBA;
			out.rgba = static_cast<std::uint8_t*>(target.pixel_data);
			out.stride = int(target.stride);
			out.size = std::size_t(target.stride) * h;
			auto status = WebPDecode(data, size, &config);
			WebPFreeDecBuffer(&config.output);
			if (status != VP8_STATUS_OK) return fail(Errc::decode, "WebP decode", unsigned(status));
			return Image(std::move(image));
		}
		BLImageCodec codec;
		BLImageDecoder decoder;
		BLImageInfo info{};
		if (codec.find_by_data(data, size) || codec.create_decoder(&decoder) || decoder.read_info(info, data, size))
			return fail(Errc::decode, "image header");
		if (!fits(info.size.w, info.size.h)) return fail(Errc::invalid, "image exceeds pixel budget");
		auto result = decoder.read_frame(image, data, size);
		if (result != BL_SUCCESS) return fail(Errc::decode, "image decode", unsigned(result));
		return Image(std::move(image));
	}

	Result<Image> Image::resample(int width, int height) const
	{
		if (width <= 0 || height <= 0) return fail(Errc::invalid, "image size");
		if (width == this->width() && height == this->height()) return *this;
		BLImage result;
		auto code = BLImage::scale(result, image_, {width, height}, BL_IMAGE_SCALE_FILTER_LANCZOS);
		if (code != BL_SUCCESS) return fail(Errc::raster, "image scale", unsigned(code));
		return Image(std::move(result));
	}

	Result<Face> Face::open(char const* path, unsigned index)
	{
		if (!path) return fail(Errc::invalid, "font path");
		std::unique_ptr<hb_blob_t, decltype(&hb_blob_destroy)> blob(
			hb_blob_create_from_file_or_fail(path), hb_blob_destroy);
		if (!blob) return fail(Errc::io, "font file");
		hb_blob_make_immutable(blob.get());
		unsigned size;
		auto* bytes = hb_blob_get_data(blob.get(), &size);
		BLFontData data;
		auto result = data.create_from_data(
			bytes, size, [](void*, void*, void* owner) noexcept { hb_blob_destroy(static_cast<hb_blob_t*>(owner)); },
			blob.get());
		if (result != BL_SUCCESS) return fail(Errc::font, "font data", unsigned(result));
		auto* backing = blob.release(); // BLFontData owns this reference.
		BLFontFace face;
		result = face.create_from_data(data, index);
		if (result != BL_SUCCESS) return fail(Errc::font, "font face", unsigned(result));
		if (face.outline_type() == BL_FONT_OUTLINE_TYPE_NONE) return fail(Errc::font, "missing outlines");
		std::unique_ptr<hb_face_t, decltype(&hb_face_destroy)> hb_face(hb_face_create(backing, index), hb_face_destroy);
		auto* font = hb_font_create(hb_face.get());
		if (font == hb_font_get_empty()) return fail(Errc::allocation, "shaping font");
		hb_ot_font_set_funcs(font);
		hb_font_make_immutable(font);
		return Face(std::move(face), font);
	}

	bool Face::covers(char32_t cp) const
	{
		hb_codepoint_t glyph = 0;
		return hb_font_get_nominal_glyph(font_.get(), cp, &glyph) && glyph != 0;
	}

	Result<std::optional<Face>> Face::system_fallback(std::span<char32_t const> required)
	{
		if (required.empty()) return std::nullopt;
		// A relocatable vcpkg build does not own the system's font directories.
		static auto config = []
		{
			std::unique_ptr<FcConfig, decltype(&FcConfigDestroy)> cfg(FcConfigCreate(), FcConfigDestroy);
			char const* file = std::getenv("FONTCONFIG_FILE");
			if (!file) file = "/etc/fonts/fonts.conf";
			if (cfg && (!FcConfigParseAndLoad(cfg.get(), reinterpret_cast<FcChar8 const*>(file), FcTrue) ||
						   !FcConfigBuildFonts(cfg.get())))
				cfg.reset();
			return cfg;
		}();
		if (!config) return fail(Errc::font, "fontconfig setup");
		std::unique_ptr<FcCharSet, decltype(&FcCharSetDestroy)> chars(FcCharSetCreate(), FcCharSetDestroy);
		std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern(FcPatternCreate(), FcPatternDestroy);
		if (!chars || !pattern) return fail(Errc::allocation, "font match");
		for (auto cp : required)
			if (!FcCharSetAddChar(chars.get(), cp)) return fail(Errc::allocation, "font charset");
		FcPatternAddCharSet(pattern.get(), FC_CHARSET, chars.get());
		FcPatternAddBool(pattern.get(), FC_OUTLINE, FcTrue);
		FcPatternAddBool(pattern.get(), FC_COLOR, FcFalse);
		FcConfigSubstitute(config.get(), pattern.get(), FcMatchPattern);
		FcDefaultSubstitute(pattern.get());
		FcResult status;
		std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> matches(
			FcFontSort(config.get(), pattern.get(), FcFalse, nullptr, &status), FcFontSetDestroy);
		if (!matches) return fail(Errc::font, "font enumeration", unsigned(status));
		for (int i = 0; i < matches->nfont; ++i)
		{
			auto* entry = matches->fonts[i];
			FcChar8* path = nullptr;
			FcCharSet* coverage = nullptr;
			FcBool color = FcFalse;
			int index = 0;
			if (FcPatternGetCharSet(entry, FC_CHARSET, 0, &coverage) != FcResultMatch ||
				!FcCharSetIsSubset(chars.get(), coverage) ||
				FcPatternGetString(entry, FC_FILE, 0, &path) != FcResultMatch)
				continue;
			FcPatternGetBool(entry, FC_COLOR, 0, &color);
			if (color) continue;
			FcPatternGetInteger(entry, FC_INDEX, 0, &index);
			auto candidate = open(reinterpret_cast<char const*>(path), unsigned(index) & 0xffff);
			if (candidate) return std::move(*candidate);
		}
		return std::nullopt;
	}

} // namespace retinue::paint
