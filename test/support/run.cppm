module;
#include <future>
#include <utility>
#include <doctest/doctest.h>

export module retinue.test;
export import retinue.compute;

export namespace test
{

	template <class T>
	T take(retinue::Result<T> result)
	{
		if (!result)
		{
			INFO(result.error().operation.data() << ": " << result.error().detail);
			REQUIRE(result.has_value());
		}
		return std::move(*result);
	}

	template <class T>
	auto run(retinue::compute::Executor& executor, retinue::compute::Graph graph, retinue::compute::Product<T> result)
	{
		using namespace retinue::compute;
		std::promise<retinue::Result<T>> promise;
		auto future = promise.get_future();
		auto submission = std::move(graph).submit(executor, result,
			[sink = std::move(promise)](retinue::Result<T> value) mutable noexcept
			{ sink.set_value(std::move(value)); });
		return std::pair(take(std::move(submission)), std::move(future));
	}

} // namespace test
