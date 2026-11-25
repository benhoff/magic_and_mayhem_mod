#pragma once
#include <array>
#include <cstdint>

// Owner-thread scalar observation of one completed synchronous native World.
// Empty on idle/source-only polls and unsupported asynchronous delivery. These
// are host wall spans (including driver waits), not GPU busy or CPU self time.
struct WorldProcessingTiming {
    std::uint64_t generation=0;
    // Total consumeResident, producer application, resource binding, scene
    // submission, remainder (validation, assembly and presentation included).
    std::array<double,5> milliseconds{};
    // Source records, visible draws, GL draws, upload bytes, image-cache
    // evictions, destination snapshot pixels. Counters describe this World only.
    std::array<std::uint64_t,6> work{};
};
