// Regression test for MSW-16262.
//
// A glibc "double free or corruption (fasttop)" SIGABRT crashed the camera-viewer-server LPR
// analytics process after ~13h of streaming. Root cause: a HailoROI/HailoDetection object shared
// across pipeline-stage threads was flattened via flatten_hailo_roi() (which snapshots the
// sub-object list, then removes matched entries) while ANOTHER thread concurrently mutated the
// same sub-object vector. The flatten used the index-based HailoMainObject::remove_object(uint),
// which has no bounds check, so once the live vector diverged from the snapshot it erased the
// wrong slot (or past end()), double-releasing a small sub-object control block -> "fasttop".
//
// This test reproduces that exact interleaving using the REAL flatten_hailo_roi() and the REAL
// add_object/remove_objects_typed/get_objects methods on a single shared ROI driven by three
// threads:
//   - mutator   : grows and clears the sub-object vector (mimics OCR-post add + commit remove)
//   - flattener : flatten_hailo_roi(roi, fresh_parent, HAILO_DETECTION) (mimics the aggregator)
//   - reader    : get_objects() snapshot (mimics the analytics-DB sink)
//
// On the pre-fix code this crashes (SIGSEGV / double free) within ~2 seconds. With the fix
// (by-pointer removal in flatten_hailo_roi + bounds-checked remove_object(uint)) it runs cleanly:
// no out-of-bounds erase is possible regardless of interleaving. Built/run under ThreadSanitizer,
// it additionally surfaces the underlying data race directly.

#include <gtest/gtest.h>
#include <hailo_postprocess_tools/objects/hailo_objects.hpp>
#include <hailo_postprocess_tools/objects/hailo_common.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace
{

constexpr auto STRESS_DURATION = std::chrono::seconds(2);
constexpr int INITIAL_SUBOBJECTS = 16;

HailoDetectionPtr make_detection(float offset)
{
    return std::make_shared<HailoDetection>(HailoBBox(offset, offset, 0.1f, 0.1f), "lp", 0.9f);
}

} // namespace

// Hammer one shared ROI from three threads that mirror the real LPR fan-out, exercising the
// flatten + concurrent-mutate path that produced the MSW-16262 double free.
TEST(MetadataObjectConcurrency, ConcurrentFlattenAndMutateDoesNotCorruptHeap)
{
    auto shared_roi = std::make_shared<HailoROI>(HailoBBox(0.0f, 0.0f, 1.0f, 1.0f));
    for (int i = 0; i < INITIAL_SUBOBJECTS; ++i)
    {
        shared_roi->add_object(make_detection(static_cast<float>(i) * 0.01f));
    }

    std::atomic<bool> stop{false};

    std::thread mutator([&] {
        float offset = 0.0f;
        while (!stop.load(std::memory_order_relaxed))
        {
            shared_roi->add_object(make_detection(offset));
            offset += 0.001f;
            if (offset > 0.9f)
            {
                offset = 0.0f;
            }
            shared_roi->remove_objects_typed(HAILO_DETECTION);
        }
    });

    std::thread flattener([&] {
        while (!stop.load(std::memory_order_relaxed))
        {
            auto parent = std::make_shared<HailoROI>(HailoBBox(0.0f, 0.0f, 1.0f, 1.0f));
            hailo_common::flatten_hailo_roi(shared_roi, parent, HAILO_DETECTION);
        }
    });

    std::thread reader([&] {
        while (!stop.load(std::memory_order_relaxed))
        {
            auto objects = shared_roi->get_objects();
            for (const auto &object : objects)
            {
                (void)object->get_type();
            }
        }
    });

    std::this_thread::sleep_for(STRESS_DURATION);
    stop.store(true, std::memory_order_relaxed);
    mutator.join();
    flattener.join();
    reader.join();

    // Reaching here without a SIGSEGV/abort means no out-of-bounds erase / double free occurred.
    SUCCEED();
}
