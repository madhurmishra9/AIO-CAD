// SPDX-License-Identifier: GPL-3.0-or-later
// The parts the app measures its speed with, and that every device builds them alike.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>

#include "part/engine.h"
#include "part/sample.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
using Clock = std::chrono::steady_clock;
double ms(Clock::time_point since) { return std::chrono::duration<double, std::milli>(Clock::now() - since).count(); }
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSlow = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool kSlow = true;
#else
constexpr bool kSlow = false;
#endif
#else
constexpr bool kSlow = false;
#endif
}  // namespace

TEST(Sample, ThirtyFeaturesInTime) {
  auto d = std::make_shared<doc::Document>();
  d->begin("sample");
  const EntityId body = addFeatureSample(*d);
  d->commit();
  auto t = Clock::now();
  Engine engine(d);
  ASSERT_TRUE(engine.waitIdle(std::chrono::seconds(120)));
  const double all = ms(t);
  size_t features = 0;
  const PartPtr p = engine.state();
  for (const auto& s : p->steps) {
    EXPECT_EQ(s.status, StepState::Built) << s.type << " " << s.id << ": " << s.message;
    features += s.type != "sketch";
  }
  EXPECT_EQ(features, 30u);
  d->begin("wall");
  d->set(d->list("variable").at(0), "expression", std::string("3 mm"));
  d->commit();
  t = Clock::now();
  ASSERT_TRUE(engine.waitIdle(std::chrono::seconds(120)));
  const double again = ms(t);
  for (const auto& s : engine.state()->steps) EXPECT_EQ(s.status, StepState::Built) << s.type << ": " << s.message;
  std::printf("[ MEASURED ] 30 features: %.0f ms from nothing, %.0f ms after changing the wall; %zu triangles\n", all,
              again, p->meshes.at(body)->mesh.triangleCount());
  // The budget is 1.5 s on a phone; a build machine shared with others gets some slack.
  if (!kSlow) EXPECT_LT(all, 3000);
}

TEST(Sample, TwoHundredThousandTriangles) {
  auto d = std::make_shared<doc::Document>();
  d->begin("sample");
  const EntityId body = addTriangleSample(*d);
  d->commit();
  const auto t = Clock::now();
  Engine engine(d);
  ASSERT_TRUE(engine.waitIdle(std::chrono::seconds(240)));
  const PartPtr p = engine.state();
  for (const auto& s : p->steps) EXPECT_EQ(s.status, StepState::Built) << s.message;
  const size_t n = p->meshes.at(body)->mesh.triangleCount();
  std::printf("[ MEASURED ] %zu triangles: %.0f ms\n", n, ms(t));
  EXPECT_NEAR(double(n), 200000, 20000);
}
