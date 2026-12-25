#pragma once


#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lume::platform::windows::wallpaper {

// App-private background media storage shared with the music library.
class IProtectedMediaWriter {
public:
    virtual ~IProtectedMediaWriter() = default;
    virtual bool Append(const std::uint8_t* bytes, std::size_t size, std::string& error) noexcept = 0;
    virtual bool Finish(std::string& error) noexcept = 0;
};
using ProtectedWriterFactory = std::function<std::unique_ptr<IProtectedMediaWriter>(
    const std::string& stagingPath, std::string& error)>;
// Native authenticated cache v2. A per-library 32-byte key is protected using
// DPAPI CurrentUser in root/cache-key.bin. No legacy cache migration is attempted.
class EncryptedMediaReader final {
public:
    ~EncryptedMediaReader();
    EncryptedMediaReader(const EncryptedMediaReader&) = delete;
    EncryptedMediaReader& operator=(const EncryptedMediaReader&) = delete;
    static std::shared_ptr<EncryptedMediaReader> Open(const std::string& root,
        const std::string& path, std::string& error) noexcept;
    std::uint64_t Size() const noexcept;
    bool Read(std::uint64_t offset, char* buffer, std::size_t capacity,
        std::size_t& read) noexcept;
private:
    struct Impl;
    explicit EncryptedMediaReader(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
ProtectedWriterFactory MakeProtectedWriterFactory(const std::string& libraryRoot) noexcept;


} // namespace lume::platform::windows::wallpaper
