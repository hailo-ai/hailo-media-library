#include <gtest/gtest.h>
#include <stddef.h>
#include <media_library/buffer_pool.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "hailo_analytics/pipeline/core/stage.hpp"

#include "core_tests_common.hpp"
#include "hailo_analytics/pipeline/core/buffer.hpp"
#include "hailo_analytics/pipeline/routing/freeze_stage.hpp"
#include "test_tier.hpp"

namespace
{

using hailo_analytics::pipeline::Buffer;
using hailo_analytics::pipeline::BufferPtr;
using hailo_analytics::pipeline::routing::FreezeStage;

static constexpr size_t QUEUE_SIZE = 4;

BufferPtr make_buffer()
{
    auto hailo_buffer = std::make_shared<hailo_media_library_buffer>();
    return std::make_shared<Buffer>(hailo_buffer);
}

class FreezeStageHarness
{
  public:
    FreezeStageHarness()
        : m_stage(std::make_shared<FreezeStage>("freeze_under_test", QUEUE_SIZE)),
          m_sink(std::make_shared<SimpleStage>("sink"))
    {
        m_stage->add_subscriber(m_sink);
    }

    std::shared_ptr<FreezeStage> stage()
    {
        return m_stage;
    }

    const std::vector<std::pair<BufferPtr, std::string>> &captured() const
    {
        return m_sink->pushed_data;
    }

  private:
    std::shared_ptr<FreezeStage> m_stage;
    std::shared_ptr<SimpleStage> m_sink;
};

} // namespace

TEST(FreezeStageTest, PR_NIGHTLY_TIER(PassThroughWhenNotFrozen))
{
    FreezeStageHarness harness;

    auto first = make_buffer();
    auto second = make_buffer();
    ASSERT_EQ(harness.stage()->process(first), AppStatus::SUCCESS);
    ASSERT_EQ(harness.stage()->process(second), AppStatus::SUCCESS);

    ASSERT_EQ(harness.captured().size(), 2u);
    EXPECT_EQ(harness.captured()[0].first.get(), first.get());
    EXPECT_EQ(harness.captured()[1].first.get(), second.get());
    EXPECT_EQ(harness.stage()->get_saved_buffer(), nullptr) << "Pass-through must not cache the buffer";
}

TEST(FreezeStageTest, PR_NIGHTLY_TIER(FirstFrozenFrameCachedAndForwarded))
{
    FreezeStageHarness harness;
    harness.stage()->set_freeze(true);

    auto first = make_buffer();
    ASSERT_EQ(harness.stage()->process(first), AppStatus::SUCCESS);

    ASSERT_EQ(harness.captured().size(), 1u);
    EXPECT_EQ(harness.captured()[0].first.get(), first.get());
    EXPECT_EQ(harness.stage()->get_saved_buffer().get(), first.get())
        << "First frame while frozen must be cached as the snapshot";
}

TEST(FreezeStageTest, PR_NIGHTLY_TIER(SubsequentFramesEmitCachedSnapshot))
{
    FreezeStageHarness harness;
    harness.stage()->set_freeze(true);

    auto first = make_buffer();
    auto second = make_buffer();
    auto third = make_buffer();
    ASSERT_EQ(harness.stage()->process(first), AppStatus::SUCCESS);
    ASSERT_EQ(harness.stage()->process(second), AppStatus::SUCCESS);
    ASSERT_EQ(harness.stage()->process(third), AppStatus::SUCCESS);

    ASSERT_EQ(harness.captured().size(), 3u);
    EXPECT_EQ(harness.captured()[0].first.get(), first.get());
    EXPECT_EQ(harness.captured()[1].first.get(), first.get()) << "Subsequent frozen frames must emit the snapshot";
    EXPECT_EQ(harness.captured()[2].first.get(), first.get());
}

TEST(FreezeStageTest, PR_NIGHTLY_TIER(UnfreezingDropsCachedSnapshotAndResumesPassThrough))
{
    FreezeStageHarness harness;
    harness.stage()->set_freeze(true);

    auto first = make_buffer();
    auto second = make_buffer();
    ASSERT_EQ(harness.stage()->process(first), AppStatus::SUCCESS);
    ASSERT_EQ(harness.stage()->process(second), AppStatus::SUCCESS);
    ASSERT_NE(harness.stage()->get_saved_buffer(), nullptr);

    harness.stage()->set_freeze(false);
    auto third = make_buffer();
    ASSERT_EQ(harness.stage()->process(third), AppStatus::SUCCESS);

    ASSERT_EQ(harness.captured().size(), 3u);
    EXPECT_EQ(harness.captured()[2].first.get(), third.get())
        << "After unfreezing, the live input buffer must flow through unchanged";
    EXPECT_EQ(harness.stage()->get_saved_buffer(), nullptr)
        << "Cached snapshot must be released as soon as freeze=false is observed";
}

TEST(FreezeStageTest, PR_NIGHTLY_TIER(DeinitDropsCachedSnapshot))
{
    FreezeStageHarness harness;
    harness.stage()->set_freeze(true);

    auto first = make_buffer();
    ASSERT_EQ(harness.stage()->process(first), AppStatus::SUCCESS);
    ASSERT_NE(harness.stage()->get_saved_buffer(), nullptr);

    ASSERT_EQ(harness.stage()->deinit(), AppStatus::SUCCESS);
    EXPECT_EQ(harness.stage()->get_saved_buffer(), nullptr);
}

TEST(FreezeStageTest, PR_NIGHTLY_TIER(IsFreezeMirrorsSetFreeze))
{
    FreezeStageHarness harness;
    EXPECT_FALSE(harness.stage()->is_freeze());

    harness.stage()->set_freeze(true);
    EXPECT_TRUE(harness.stage()->is_freeze());

    harness.stage()->set_freeze(false);
    EXPECT_FALSE(harness.stage()->is_freeze());
}
