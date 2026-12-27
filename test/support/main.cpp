#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include <cstdio>
#include <cstdlib>

namespace
{
	using namespace doctest;

	// With exceptions disabled doctest logs REQUIRE but returns to the test,
	// which may dereference the very object whose validity it just rejected.
	struct StopOnRequire final : IReporter
	{
		explicit StopOnRequire(ContextOptions const&) {}
		void log_assert(AssertData const& a) override
		{
			if (!a.m_failed || !(a.m_at & assertType::is_require)) return;
			std::fprintf(stderr, "%s:%d: %s: REQUIRE(%s) failed: %s\n", a.m_file, a.m_line, a.m_test_case->m_name,
				a.m_expr, a.m_decomp.c_str());
			std::_Exit(EXIT_FAILURE);
		}
		void report_query(QueryData const&) override {}
		void test_run_start() override {}
		void test_run_end(TestRunStats const&) override {}
		void test_case_start(TestCaseData const&) override {}
		void test_case_reenter(TestCaseData const&) override {}
		void test_case_end(CurrentTestCaseStats const&) override {}
		void test_case_exception(TestCaseException const&) override {}
		void subcase_start(SubcaseSignature const&) override {}
		void subcase_end() override {}
		void log_message(MessageData const&) override {}
		void test_case_skipped(TestCaseData const&) override {}
	};
	REGISTER_LISTENER("stop-on-require", 0, StopOnRequire);
} // namespace
