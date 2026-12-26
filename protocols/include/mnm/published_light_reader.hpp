#pragma once

#include "published_light_v1.h"

#include <cstdint>
#include <cstring>
#include <stdexcept>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mnm::protocol {

class PublishedLightReader {
public:
    explicit PublishedLightReader(const char* path) {
        static_assert(__atomic_always_lock_free(sizeof(std::uint32_t), nullptr));
        const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("Cannot open published light");
        struct stat info{};
        const auto* mapping = fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_PL_BYTES
            ? MAP_FAILED : mmap(nullptr, MNM_PL_BYTES, PROT_READ, MAP_SHARED, fd, 0);
        close(fd);
        if (mapping == MAP_FAILED) throw std::runtime_error("Invalid published light mapping");
        words_ = static_cast<const std::uint32_t*>(mapping);
        if (std::memcmp(words_, MNM_PL_MAGIC, 8) || read(MNM_PL_SIZE) != MNM_PL_BYTES) {
            munmap(const_cast<std::uint32_t*>(words_), MNM_PL_BYTES);
            throw std::runtime_error("Invalid published light header");
        }
    }

    ~PublishedLightReader() { munmap(const_cast<std::uint32_t*>(words_), MNM_PL_BYTES); }
    PublishedLightReader(const PublishedLightReader&) = delete;
    PublishedLightReader& operator=(const PublishedLightReader&) = delete;

    bool current(std::uint32_t serial) const noexcept {
        // Keep all reads from the field ahead of the trailing serial check.
        __atomic_thread_fence(__ATOMIC_ACQ_REL);
        return serial && !(serial & 1) &&
            __atomic_load_n(words_ + MNM_PL_SERIAL, __ATOMIC_ACQUIRE) == serial;
    }

    struct Latest {
        std::uint32_t serial = 0;
        std::uint32_t generation = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t layers = 0;
        const std::uint8_t* samples = nullptr;
    };

    Latest latest() const noexcept {
        const auto serial = __atomic_load_n(words_ + MNM_PL_SERIAL, __ATOMIC_ACQUIRE);
        if (!serial || (serial & 1u)) return {};
        const Latest out{
            serial, read(MNM_PL_GENERATION), read(MNM_PL_WIDTH),
            read(MNM_PL_HEIGHT), read(MNM_PL_LAYERS),
            reinterpret_cast<const std::uint8_t*>(words_) + MNM_PL_HEADER
        };
        if (!out.generation || !out.width || out.width > MNM_TH_MAX_XY ||
            !out.height || out.height > MNM_TH_MAX_XY || !out.layers || out.layers > MNM_TH_MAX_Z ||
            !current(serial)) {
            return {};
        }
        return out;
    }

    const std::uint8_t* bind(std::uint32_t serial, std::uint32_t generation, std::uint32_t tick,
                            std::uint32_t width, std::uint32_t height, std::uint32_t layers) const {
        if (!generation || !width || width > MNM_TH_MAX_XY || !height || height > MNM_TH_MAX_XY ||
            !layers || layers > MNM_TH_MAX_Z ||
            !current(serial) || read(MNM_PL_GENERATION) != generation || read(MNM_PL_TICK) != tick ||
            read(MNM_PL_WIDTH) != width || read(MNM_PL_HEIGHT) != height || read(MNM_PL_LAYERS) != layers)
            throw std::invalid_argument("Published light identity changed");
        return reinterpret_cast<const std::uint8_t*>(words_) + MNM_PL_HEADER;
    }

private:
    std::uint32_t read(unsigned index) const noexcept {
        return __atomic_load_n(words_ + index, __ATOMIC_RELAXED);
    }

    const std::uint32_t* words_;
};

}
