#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <io.h>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

namespace mikudancestudio::model_load {

struct InvalidModel {};

// Sequential reader over a CRT file handle. Reads are served from a 1 MiB
// heap buffer (the object itself lives on the stack) because the loaders
// issue mostly tiny reads; position_ is the logical offset, so the handle's
// own offset may be ahead of it by up to one buffer. Anything that hands
// the raw handle back out (Release) first seeks it to position_.
class ModelFile {
public:
    explicit ModelFile(int handle)
        : handle_(handle), end_(_filelengthi64(handle)), position_(_telli64(handle)) {}
    ModelFile(const ModelFile&) = delete;
    ModelFile& operator=(const ModelFile&) = delete;
    ~ModelFile() { Close(); }
    int Release() {
        // The PMD loader reads the 3-byte signature, then hands the handle
        // to the PMX loader, which resumes from the handle's offset.
        // Read-ahead has moved that offset, so put it back.
        if (handle_ >= 0 && position_ >= 0 && _lseeki64(handle_, position_, SEEK_SET) != position_)
            throw InvalidModel{};
        return std::exchange(handle_, -1);
    }
    void Close() {
        if (handle_ >= 0)
            _close(std::exchange(handle_, -1));
    }

    std::int64_t Position() const { return position_; }
    bool AtEnd() const { return position_ == end_; }

    void Require(std::uint64_t count, std::uint32_t stride = 1) const {
        if (position_ < 0 || position_ > end_ || !stride ||
            count > static_cast<std::uint64_t>(end_ - position_) / stride)
            throw InvalidModel{};
    }
    void ReadBytes(void* target, std::size_t bytes) {
        Require(bytes);
        if (handle_ < 0 || bytes > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
            throw InvalidModel{};
        if (!bytes)
            return;
        if (!target)
            throw InvalidModel{};
        // position_ only advances once every byte has been delivered, so a
        // short read / EOF / error leaves it unchanged, as the unbuffered
        // _read version did. Bytes already copied into target stay copied.
        auto* out = static_cast<char*>(target);
        std::size_t remaining = bytes;
        std::int64_t cursor = position_;
        while (remaining) {
            if (cursor >= bufferStart_ &&
                cursor < bufferStart_ + static_cast<std::int64_t>(bufferSize_)) {
                const auto available = static_cast<std::size_t>(
                    bufferStart_ + static_cast<std::int64_t>(bufferSize_) - cursor);
                const std::size_t chunk = available < remaining ? available : remaining;
                std::memcpy(out, buffer_.get() + (cursor - bufferStart_), chunk);
                out += chunk;
                cursor += static_cast<std::int64_t>(chunk);
                remaining -= chunk;
            } else {
                Refill(cursor);
            }
        }
        position_ = cursor;
    }
    void Skip(std::uint32_t bytes) {
        Require(bytes);
        if (!bytes)
            return;
        if (handle_ < 0)
            throw InvalidModel{};
        const std::int64_t target = position_ + bytes;
        if (target >= bufferStart_ &&
            target <= bufferStart_ + static_cast<std::int64_t>(bufferSize_)) {
            position_ = target;
            return;
        }
        if (_lseeki64(handle_, target, SEEK_SET) != target)
            throw InvalidModel{};
        bufferStart_ = target;
        bufferSize_ = 0;
        position_ = target;
    }
    template <class T> void Read(T& value) {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        ReadBytes(&value, sizeof value);
    }
    template <class T> T Read() {
        T value;
        Read(value);
        return value;
    }
    template <class T> bool ReadOptional(T& value) {
        if (AtEnd()) {
            value = {};
            return false;
        }
        Read(value);
        return true;
    }
    std::int32_t ReadIndex(unsigned width) {
        switch (width) {
        case 1:
            return Read<std::int8_t>();
        case 2:
            return Read<std::int16_t>();
        case 4:
            return Read<std::int32_t>();
        default:
            throw InvalidModel{};
        }
    }
    std::int32_t ReadVertexIndex(unsigned width) {
        switch (width) {
        case 1:
            return Read<std::uint8_t>();
        case 2:
            return Read<std::uint16_t>();
        case 4:
            return Read<std::int32_t>();
        default:
            throw InvalidModel{};
        }
    }

private:
    static constexpr std::size_t kBufferBytes = 1024 * 1024;

    // Fill the buffer starting at cursor (< end_, guaranteed by Require and
    // the caller's remaining count). A short _read is accepted as a short
    // buffer; the next refill then reports the EOF/error. Throws only when
    // no byte could be read at all.
    void Refill(std::int64_t cursor) {
        if (!buffer_)
            buffer_.reset(new char[kBufferBytes]);
        bufferStart_ = cursor;
        bufferSize_ = 0;
        if (_lseeki64(handle_, cursor, SEEK_SET) != cursor)
            throw InvalidModel{};
        const std::int64_t available = end_ - cursor;
        const auto want = static_cast<unsigned>(
            available < static_cast<std::int64_t>(kBufferBytes) ? available : kBufferBytes);
        const int got = _read(handle_, buffer_.get(), want);
        if (got <= 0)
            throw InvalidModel{};
        bufferSize_ = static_cast<std::size_t>(got);
    }

    int handle_;
    const std::int64_t end_;
    std::int64_t position_;
    std::unique_ptr<char[]> buffer_;
    std::int64_t bufferStart_ = 0;
    std::size_t bufferSize_ = 0;
};

} // namespace mikudancestudio::model_load
