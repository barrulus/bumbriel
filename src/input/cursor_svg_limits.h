#pragma once

#include <chrono>
#include <cstddef>

namespace umbriel {
  // Fixed safety budgets, independent of user-selected cursor size. Aggregate
  // load limits reject the whole theme; raster limits evict cache ownership.
  struct SvgCursorLimits {
    static constexpr size_t metadataBytes = 256 * 1024;
    static constexpr size_t themeMetadataBytes = 4 * 1024 * 1024;
    static constexpr size_t themeSourceBytes = 16 * 1024 * 1024;
    static constexpr size_t directoryEntries = 4096;
    static constexpr size_t cursorNames = 512;
    static constexpr size_t framesPerCursor = 256;
    static constexpr size_t frameReferences = 4096;
    static constexpr size_t sourceFiles = 4096;
    static constexpr size_t cacheBytes = 16 * 1024 * 1024;
    static constexpr size_t cacheEntries = 256;
    static constexpr int jsonDepth = 64;
    static constexpr auto loadTime = std::chrono::seconds(2);
  };
} // namespace umbriel
