module;

#include <algorithm>
#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.checks;
export import retinue.result;

export namespace retinue::image
{
	enum class State
	{
		verified,
		failed,
		blocked,
		unknown
	};

	struct Check
	{
		std::string id, label;
		State state;
		std::string detail;
	};

	class Checks
	{
		std::vector<Check> rows_;

	public:
		auto const& rows() const
		{
			return rows_;
		}
		bool verified() const
		{
			return !rows_.empty() && std::ranges::all_of(rows_, [](auto& c) { return c.state == State::verified; });
		}

		void record(std::string id, std::string label, std::initializer_list<std::string_view> requires_all,
			Status const& status, std::string_view detail, State failure = State::failed)
		{
			Check row{std::move(id), std::move(label), status ? State::verified : failure,
				std::string(status ? detail : status.error().operation)};
			for (auto key : requires_all)
			{
				auto dep = std::ranges::find(rows_, key, &Check::id);
				if (dep == rows_.end() || dep->state != State::verified)
				{
					row.state = State::blocked;
					row.detail = "requires " + std::string(key);
					break;
				}
			}
			rows_.push_back(std::move(row));
		}
	};

	template <typename T>
	Status evidence(Result<T> const& value)
	{
		if (!value) return std::unexpected(value.error());
		return {};
	}
} // namespace retinue::image
