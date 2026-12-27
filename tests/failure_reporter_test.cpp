// Failure reporter: how a fatal failure (an exception nobody caught, or a
// direct terminate) is reported before the program aborts.
#include <gtest/gtest.h>

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>

#include "fake_dom.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/failure_reporter.hpp"

using namespace graft;
using graft::test::FakeDom;

namespace {

// Reports a failure the way the terminate handler does: from inside
// the catch block of the exception that escaped.
template <typename Thrown>
void report_while_handling(FailureReporter& reporter, Thrown thrown) {
  try {
    throw thrown;
  } catch (...) {
    reporter.report();
  }
}

}  // namespace

TEST(FailureReporter, ACustomCallbackReceivesTheMessageOfTheFailureInFlight) {
  FailureReporter reporter;
  std::string received;
  reporter.set_callback([&received](const Failure& failure) { received = failure.message; });

  report_while_handling(reporter, std::runtime_error{"boom"});
  EXPECT_EQ(received, "boom");
}

TEST(FailureReporter, AFailureThatIsNotAnExceptionClassIsDescribed) {
  FailureReporter reporter;
  std::string received;
  reporter.set_callback([&received](const Failure& failure) { received = failure.message; });

  report_while_handling(reporter, 42);
  EXPECT_EQ(received, "an exception of an unknown type");
}

TEST(FailureReporter, TerminationWithoutAnExceptionIsDescribed) {
  FailureReporter reporter;
  std::string received;
  reporter.set_callback([&received](const Failure& failure) { received = failure.message; });

  reporter.report();
  EXPECT_EQ(received, "terminate was called with no active exception");
}

TEST(FailureReporter, TheDefaultCallbackWritesTheMessageToStandardError) {
  FailureReporter reporter;
  reporter.install_default();

  testing::internal::CaptureStderr();
  report_while_handling(reporter, std::runtime_error{"boom"});
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "graft failure: boom\n");
}

TEST(FailureReporter, InstallingTheDefaultKeepsACustomCallback) {
  FailureReporter reporter;
  std::string received;
  reporter.set_callback([&received](const Failure& failure) { received = failure.message; });
  reporter.install_default();

  testing::internal::CaptureStderr();
  report_while_handling(reporter, std::runtime_error{"boom"});
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
  EXPECT_EQ(received, "boom");
}

TEST(FailureReporter, ACustomCallbackReplacesTheDefaultOne) {
  FailureReporter reporter;
  reporter.install_default();
  std::string received;
  reporter.set_callback([&received](const Failure& failure) { received = failure.message; });

  testing::internal::CaptureStderr();
  report_while_handling(reporter, std::runtime_error{"boom"});
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
  EXPECT_EQ(received, "boom");
}

TEST(FailureReporter, ACallbackThatThrowsDoesNotEscapeTheReport) {
  FailureReporter reporter;
  reporter.set_callback([](const Failure&) { throw std::runtime_error{"callback failed"}; });
  EXPECT_NO_THROW(report_while_handling(reporter, std::runtime_error{"boom"}));
}

TEST(FailureReporter, MountingAnAppInstallsTheTerminateHandler) {
  const std::terminate_handler original = std::get_terminate();
  const std::terminate_handler sentinel = [] { std::abort(); };
  std::set_terminate(sentinel);

  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto app = MountedApp::mount(dom, element("div").build(), host);
  ASSERT_TRUE(app.has_value());
  EXPECT_NE(std::get_terminate(), sentinel);

  std::set_terminate(original);
}

TEST(FailureReporter, HydratingAnAppInstallsTheTerminateHandler) {
  const std::terminate_handler original = std::get_terminate();
  const std::terminate_handler sentinel = [] { std::abort(); };
  std::set_terminate(sentinel);

  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  ASSERT_TRUE(dom.append_child(host, *dom.create_element("div", std::nullopt)).has_value());
  auto app = MountedApp::hydrate(dom, element("div").build(), host);
  ASSERT_TRUE(app.has_value());
  EXPECT_NE(std::get_terminate(), sentinel);

  std::set_terminate(original);
}

TEST(FailureReporterDeathTest, TerminateRunsTheCustomCallbackThenAborts) {
  EXPECT_DEATH(
      {
        set_failure_callback([](const Failure& failure) {
          std::fprintf(stderr, "custom callback saw: %s\n", failure.message.c_str());
        });
        std::terminate();
      },
      "custom callback saw: terminate was called with no active exception");
}

TEST(FailureReporterDeathTest, TerminateInsideACatchBlockReportsTheExceptionMessage) {
  EXPECT_DEATH(
      {
        set_failure_callback([](const Failure& failure) {
          std::fprintf(stderr, "custom callback saw: %s\n", failure.message.c_str());
        });
        try {
          throw std::runtime_error{"fatal"};
        } catch (...) {
          std::terminate();
        }
      },
      "custom callback saw: fatal");
}

TEST(FailureReporterDeathTest, AnExceptionAtABrowserEntryPointIsReportedThenAborts) {
  EXPECT_DEATH(
      {
        set_failure_callback([](const Failure& failure) {
          std::fprintf(stderr, "custom callback saw: %s\n", failure.message.c_str());
        });
        run_or_abort([] { throw std::runtime_error{"boundary"}; });
      },
      "custom callback saw: boundary");
}
