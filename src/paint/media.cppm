module;

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <blend2d/blend2d.h>
#include <hb.h>

export module retinue.media;
export import retinue.geometry;
export import retinue.result;

export namespace retinue::paint
{

	// Local, device-independent geometry. BLPath copies share immutable vertices.
	class Path
	{
	public:
		Path& move(double x, double y)
		{
			return check(data_.move_to(x, y));
		}
		Path& line(double x, double y)
		{
			return check(data_.line_to(x, y));
		}
		Path& quad(double x, double y, double u, double v)
		{
			return check(data_.quad_to(x, y, u, v));
		}
		Path& scale(double factor)
		{
			return check(data_.transform(BLMatrix2D::make_scaling(factor)));
		}
		Path& close()
		{
			return check(data_.close());
		}
		[[nodiscard]] bool empty() const
		{
			return data_.is_empty();
		}
		[[nodiscard]] Result<Rect> bounds() const;
		[[nodiscard]] BLPath const& native() const
		{
			return data_;
		}
		bool operator==(Path const&) const = default;

	private:
		BLPath data_;
		BLResult error_{};
		Path& check(BLResult result)
		{
			if (!error_) error_ = result;
			return *this;
		}
	};

	class Image
	{
	public:
		static Result<Image> decode(std::span<std::byte const> encoded,
			std::size_t max_pixels = std::numeric_limits<std::size_t>::max(),
			int max_side = std::numeric_limits<int>::max());
		static Result<Image> open(char const* path);
		[[nodiscard]] Result<Image> resample(int width, int height) const;
		[[nodiscard]] int width() const
		{
			return image_.width();
		}
		[[nodiscard]] int height() const
		{
			return image_.height();
		}
		[[nodiscard]] BLImage const& native() const
		{
			return image_;
		}
		/// Copies share this process-local identity. Decoding or resampling new pixels creates another.
		[[nodiscard]] std::uint64_t generation() const
		{
			return generation_;
		}
		[[nodiscard]] bool shares_pixels(Image const& other) const
		{
			return generation_ == other.generation_;
		}

	private:
		friend class Asset;
		explicit Image(BLImage image);
		BLImage image_;
		std::uint64_t generation_;
	};

	/// An immutable illustration. Bitmap copies share pixels; packaged SVG icons
	/// retain paths until the renderer knows their final device size.
	class Asset
	{
	public:
		Asset(Image image) : source_(std::move(image)) {}
		/// Read trusted application artwork. Use Image::decode for remote bitmaps.
		static Result<Asset> open(char const* path);
		[[nodiscard]] double width() const;
		[[nodiscard]] double height() const;
		[[nodiscard]] Image const* bitmap() const
		{
			return std::get_if<Image>(&source_);
		}
		[[nodiscard]] std::uint64_t identity() const
		{
			return id_;
		}
		bool operator==(Asset const& other) const
		{
			if (auto image = bitmap()) return other.bitmap() && image->shares_pixels(*other.bitmap());
			return id_ == other.id_;
		}
		/// Export a raster rendition, preserving aspect ratio.
		[[nodiscard]] Result<Image> rasterize(int edge) const;
		BLResult draw_symbol(BLContext& context, Rect box) const;

	private:
		struct Symbol;
		using Geometry = std::shared_ptr<Symbol const>;
		explicit Asset(Geometry symbol) : source_(std::move(symbol)) {}
		std::variant<Image, Geometry> source_;
		std::uint64_t id_{};
	};

	enum class Interpolation
	{
		linear,
		none
	};

	// A face pins one source for both shaper and rasterizer. Host lookup is a
	// resource acquisition step; the layout pass never touches the filesystem.
	class Face
	{
	public:
		static Result<Face> open(char const* path, unsigned index = 0);
		static Result<std::optional<Face>> system_fallback(std::span<char32_t const> required);
		[[nodiscard]] bool covers(char32_t cp) const;
		[[nodiscard]] hb_font_t* shaper() const
		{
			return font_.get();
		}
		[[nodiscard]] BLFontFace const& native() const
		{
			return face_;
		}

	private:
		Face(BLFontFace face, hb_font_t* font) : face_(std::move(face)), font_(font, hb_font_destroy) {}
		BLFontFace face_;
		std::shared_ptr<hb_font_t> font_;
	};

	struct Glyph
	{
		std::uint32_t id;
		std::uint32_t cluster;
		BLPoint position;
	};

	struct Glyphs
	{
		BLFont font;
		std::vector<Glyph> glyphs;
	};

	// Byte ranges refer to the original UTF-8. Leading and trailing follow text
	// direction, not screen order.
	struct Cluster
	{
		std::uint32_t begin, end;
		double leading, trailing;
	};

	struct TextLine
	{
		std::uint32_t begin, end;
		double top, baseline, height, width;
		std::vector<Cluster> clusters;
		[[nodiscard]] std::uint32_t hit(double x) const;
		[[nodiscard]] double caret(std::uint32_t byte) const;
	};

	struct Paragraph
	{
		std::vector<Glyphs> runs;
		std::vector<TextLine> lines;
		[[nodiscard]] std::size_t row_at(std::uint32_t byte) const;
		[[nodiscard]] TextLine const& line_at(double y) const;
		std::vector<char32_t> missing;
		Rect ink;
		double width{}, height{};
	};

	using Text = std::shared_ptr<Paragraph const>;

	struct Typography
	{
		std::span<Face const> faces;
		double size;
		double wrap = std::numeric_limits<double>::infinity();
		double line_alignment{}; // Fraction of the space left by a shorter line.
	};

	[[nodiscard]] Result<Text> shape(std::string_view utf8, Typography style);
	[[nodiscard]] Result<std::vector<std::uint32_t>> text_boundaries(std::string_view utf8, bool multiline = false);

} // namespace retinue::paint
