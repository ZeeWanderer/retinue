module;
#include <cmath>
#include <concepts>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

export module retinue.ui:canvas;
import :composition;
import :observation;
import :program;
import retinue.ui.dialect;

export namespace retinue::ui
{
	/// Local logical coordinates. Resolved text keeps the shaped glyphs used to measure it.
	class GraphicsContext
	{
	public:
		struct ResolvedText
		{
			paint::Text glyphs;
			Size size;
		};

		GraphicsContext(double scale, Fonts fonts) : scale_(scale), fonts_(std::move(fonts)) {}
		GraphicsContext(detail::Builder& out, Fonts fonts) : scale_(out.scale), fonts_(std::move(fonts)), owner_(&out)
		{
		}

		ResolvedText resolve(std::string_view text, Font font, double width = std::numeric_limits<double>::infinity(),
			HorizontalAlignment alignment = HorizontalAlignment::leading)
		{
			if (text.empty()) return {};
			if (!fonts_ || font.family >= fonts_->size())
			{
				status_ = fail(Errc::font, "canvas font family");
				return {};
			}
			auto run = paint::shape(
				text, {(*fonts_)[font.family], font.size * scale_, width * scale_, alignmentFraction(alignment)});
			if (!run)
			{
				status_ = std::unexpected(run.error());
				return {};
			}
			return {*run, {(*run)->width / scale_, (*run)->height / scale_}};
		}

		void draw(ResolvedText const& text, Point at, Color color, std::optional<Rect> clip = {})
		{
			if (text.glyphs) drawClipped(paint::Label{text.glyphs, {at.x * scale_, at.y * scale_}, color}, clip);
		}
		bool draw(ImageResource const& source, Rect destination, std::optional<Rect> clip = {},
			Interpolation interpolation = Interpolation::linear)
		{
			if (!owner_) return false;
			auto image = owner_->pixels(source, {destination.width, destination.height}, interpolation);
			if (!image) return false;
			draw(*image, destination, clip, interpolation);
			return true;
		}
		void draw(paint::Asset const& image, Rect destination, std::optional<Rect> clip = {},
			Interpolation interpolation = Interpolation::linear)
		{
			drawClipped(paint::Picture{image, device(destination), 0, interpolation}, clip);
		}
		void fill(Rect rect, Color color, double radius = 0)
		{
			recorder_.draw(paint::Shape{device(rect), color, radius * scale_});
		}
		void fill(paint::Path path, Color color)
		{
			recorder_.vector(path.scale(scale_), {}, color, 0);
		}
		void stroke(paint::Path path, Color color, double width)
		{
			recorder_.vector(path.scale(scale_), {}, color, width * scale_);
		}

		Result<ir::Drawing> finish(Size size) &&
		{
			if (!status_) return std::unexpected(status_.error());
			size = {size.width * scale_, size.height * scale_};
			if (!std::isfinite(size.width + size.height) || size.width < 0 || size.height < 0)
				return fail(Errc::invalid, "canvas extent");
			auto scene = std::move(recorder_).finish();
			if (!scene) return std::unexpected(scene.error());
			return ir::Drawing{size, std::move(*scene)};
		}

	private:
		void drawClipped(auto item, std::optional<Rect> clip)
		{
			if (!clip) return recorder_.draw(std::move(item));
			paint::Recorder nested;
			nested.draw(std::move(item));
			auto child = std::move(nested).finish();
			if (child) recorder_.place(std::move(*child), {}, device(*clip));
			else status_ = std::unexpected(child.error());
		}
		Rect device(Rect rect) const
		{
			return {rect.x * scale_, rect.y * scale_, rect.width * scale_, rect.height * scale_};
		}
		double scale_;
		Fonts fonts_;
		detail::Builder* owner_{};
		paint::Recorder recorder_;
		Status status_;
	};

	/// Record a custom view and return its intrinsic size. Only the immutable
	/// command list crosses into layout and rendering, never the drawing closure.
	template <class Draw>
		requires std::same_as<std::invoke_result_t<Draw&, GraphicsContext&>, Size>
	auto Canvas([[clang::annotate("retinue", dialect::Role::retained)]] Draw draw)
	{
		return detail::Expression{[draw = std::move(draw)](detail::Builder& out) mutable
			{
				GraphicsContext context(out, inherited<FontFamilies>());
				auto extent = draw(context);
				auto result = std::move(context).finish(extent);
				if (!result) out.reject(result.error());
				return ir::leaf(result.value_or(ir::Drawing{}));
			}};
	}
} // namespace retinue::ui
