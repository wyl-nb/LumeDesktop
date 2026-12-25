#include "platform/windows/wallpaper/protected_media.h"
#include "core/wallpaper/library.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

namespace lume::platform::windows::wallpaper {
namespace {
namespace fs = std::filesystem;
constexpr std::size_t kChunk = 64u * 1024u;
constexpr std::size_t kHeader = 80u;
using Key = std::array<unsigned char, 32>;
struct File {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~File() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    void Close() { if (value != INVALID_HANDLE_VALUE) { CloseHandle(value); value = INVALID_HANDLE_VALUE; } }
};
void Put32(unsigned char* p, std::uint32_t n) { for (int i = 0; i < 4; ++i) p[i] = static_cast<unsigned char>(n >> (i * 8)); }
void Put64(unsigned char* p, std::uint64_t n) { for (int i = 0; i < 8; ++i) p[i] = static_cast<unsigned char>(n >> (i * 8)); }
std::uint32_t Get32(const unsigned char* p) { std::uint32_t n = 0; for (int i = 3; i >= 0; --i) n = (n << 8) | p[i]; return n; }
std::uint64_t Get64(const unsigned char* p) { std::uint64_t n = 0; for (int i = 7; i >= 0; --i) n = (n << 8) | p[i]; return n; }
bool Random(unsigned char* p, std::size_t n) {
    return BCryptGenRandom(nullptr, p, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
}
std::string Hex(const unsigned char* bytes, std::size_t size) {
    constexpr char table[] = "0123456789abcdef"; std::string result(size * 2, '0');
    for (std::size_t i = 0; i < size; ++i) {
        result[2 * i] = table[bytes[i] >> 4]; result[2 * i + 1] = table[bytes[i] & 15];
    }
    return result;
}
std::string Unique() {
    std::array<unsigned char, 16> bytes{};
    if (!Random(bytes.data(), bytes.size())) throw std::runtime_error("random");
    return Hex(bytes.data(), bytes.size());
}
bool ReadAt(HANDLE file, std::uint64_t offset, void* output, std::size_t length) {
    LARGE_INTEGER position{}; position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN)) return false;
    auto* bytes = static_cast<unsigned char*>(output);
    while (length) {
        DWORD count = 0;
        if (!ReadFile(file, bytes, static_cast<DWORD>(std::min<std::size_t>(length, MAXDWORD)), &count, nullptr) || !count)
            return false;
        bytes += count; length -= count;
    }
    return true;
}
bool WriteAll(HANDLE file, const void* input, std::size_t length) {
    const auto* bytes = static_cast<const unsigned char*>(input);
    while (length) {
        DWORD count = 0;
        if (!WriteFile(file, bytes, static_cast<DWORD>(std::min<std::size_t>(length, MAXDWORD)), &count, nullptr) || !count)
            return false;
        bytes += count; length -= count;
    }
    return true;
}
bool LoadKey(const std::string& root, Key& key, std::string& error, bool create) {
    if (root.empty() || root.find('\0') != std::string::npos) {
        error = "WALLPAPER_PROTECTION_ROOT"; return false;
    }
    const auto directory = fs::u8path(root);
    const auto path = directory / "cache-key.bin";
    if (!fs::exists(path)) {
        if (!create) { error = "WALLPAPER_PROTECTION_KEY_LOST"; return false; }
        fs::create_directories(directory);
        const auto media = directory / "media";
        if (fs::exists(media)) {
            for (const auto& entry : fs::directory_iterator(media)) {
                if (entry.path().filename().u8string().find(".apk") != std::string::npos) {
                    error = "WALLPAPER_PROTECTION_KEY_LOST"; return false;
                }
            }
        }
        if (!Random(key.data(), key.size())) { error = "WALLPAPER_PROTECTION_RANDOM"; return false; }
        DATA_BLOB plain{static_cast<DWORD>(key.size()), key.data()}, encoded{};
        if (!CryptProtectData(&plain, L"Lume native wallpaper cache", nullptr, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &encoded)) {
            SecureZeroMemory(key.data(), key.size()); error = "WALLPAPER_PROTECTION_DPAPI"; return false;
        }
        const auto staging = directory / ("cache-key.bin." + Unique() + ".tmp");
        File output; output.value = CreateFileW(staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        const bool written = output.value != INVALID_HANDLE_VALUE &&
            WriteAll(output.value, encoded.pbData, encoded.cbData) && FlushFileBuffers(output.value);
        output.Close(); LocalFree(encoded.pbData); SecureZeroMemory(key.data(), key.size());
        if (!written || (!MoveFileExW(staging.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH) &&
            GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)) {
            std::error_code ignored; fs::remove(staging, ignored);
            error = "WALLPAPER_PROTECTION_KEY_WRITE"; return false;
        }
        std::error_code ignored; fs::remove(staging, ignored);
    }
    const auto size = fs::file_size(path);
    if (!size || size > 65536) { error = "WALLPAPER_PROTECTION_KEY_INVALID"; return false; }
    std::vector<unsigned char> encoded(static_cast<std::size_t>(size));
    std::ifstream input(path, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()))) {
        error = "WALLPAPER_PROTECTION_KEY_READ"; return false;
    }
    DATA_BLOB blob{static_cast<DWORD>(encoded.size()), encoded.data()}, plain{};
    if (!CryptUnprotectData(&blob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
        error = "WALLPAPER_PROTECTION_DPAPI"; return false;
    }
    const bool ok = plain.cbData == key.size();
    if (ok) std::memcpy(key.data(), plain.pbData, key.size());
    SecureZeroMemory(plain.pbData, plain.cbData); LocalFree(plain.pbData);
    if (!ok) error = "WALLPAPER_PROTECTION_KEY_INVALID";
    return ok;
}
class Cipher {
public:
    ~Cipher() {
        if (key_) BCryptDestroyKey(key_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
        if (!storage_.empty()) SecureZeroMemory(storage_.data(), storage_.size());
    }
    bool Initialize(const Key& master, const unsigned char* salt) {
        // A distinct HMAC-derived AES key for every file avoids cross-file nonce reuse.
        BCRYPT_ALG_HANDLE hmac = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
        if (BCryptOpenAlgorithmProvider(&hmac, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
            return false;
        DWORD bytes = 0, length = 0;
        bool ok = BCryptGetProperty(hmac, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length),
            sizeof(length), &bytes, 0) >= 0;
        std::vector<unsigned char> object(length); Key derived{};
        if (ok) ok = BCryptCreateHash(hmac, &hash, object.data(), length, const_cast<PUCHAR>(master.data()),
            static_cast<ULONG>(master.size()), 0) >= 0;
        const unsigned char domain[] = "Lume native wallpaper v2";
        if (ok) ok = BCryptHashData(hash, const_cast<PUCHAR>(domain), sizeof(domain), 0) >= 0 &&
            BCryptHashData(hash, const_cast<PUCHAR>(salt), 16, 0) >= 0 &&
            BCryptFinishHash(hash, derived.data(), static_cast<ULONG>(derived.size()), 0) >= 0;
        if (hash) BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(hmac, 0);
        if (ok) ok = BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_AES_ALGORITHM, nullptr, 0) >= 0 &&
            BCryptSetProperty(algorithm_, BCRYPT_CHAINING_MODE,
                reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                sizeof(BCRYPT_CHAIN_MODE_GCM), 0) >= 0 &&
            BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length),
                sizeof(length), &bytes, 0) >= 0;
        if (ok) {
            storage_.resize(length);
            ok = BCryptGenerateSymmetricKey(algorithm_, &key_, storage_.data(), length, derived.data(),
                static_cast<ULONG>(derived.size()), 0) >= 0;
        }
        SecureZeroMemory(derived.data(), derived.size());
        return ok;
    }
    bool Transform(bool encrypt, const unsigned char* input, std::size_t size, unsigned char* output,
        const unsigned char* prefix, std::uint32_t index, const unsigned char* aad,
        std::size_t aadSize, unsigned char* tag) {
        std::array<unsigned char, 12> nonce{};
        std::memcpy(nonce.data(), prefix, 8); Put32(nonce.data() + 8, index);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO mode;
        BCRYPT_INIT_AUTH_MODE_INFO(mode);
        mode.pbNonce = nonce.data(); mode.cbNonce = static_cast<ULONG>(nonce.size());
        mode.pbAuthData = const_cast<PUCHAR>(aad); mode.cbAuthData = static_cast<ULONG>(aadSize);
        mode.pbTag = tag; mode.cbTag = 16;
        ULONG processed = 0;
        unsigned char empty = 0;
        const auto in = size ? const_cast<PUCHAR>(input) : &empty;
        const auto out = size ? output : &empty;
        const auto status = encrypt ?
            BCryptEncrypt(key_, in, static_cast<ULONG>(size), &mode, nullptr, 0, out,
                static_cast<ULONG>(size), &processed, 0) :
            BCryptDecrypt(key_, in, static_cast<ULONG>(size), &mode, nullptr, 0, out,
                static_cast<ULONG>(size), &processed, 0);
        return status >= 0 && processed == size;
    }
private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
    std::vector<unsigned char> storage_;
};
std::array<unsigned char, 24> RecordAad(const unsigned char* header, std::uint32_t index, std::uint32_t size) {
    std::array<unsigned char, 24> aad{};
    std::memcpy(aad.data(), header + 32, 16);
    Put32(aad.data() + 16, index); Put32(aad.data() + 20, size);
    return aad;
}
class EncryptedWriter final : public IProtectedMediaWriter {
public:
    ~EncryptedWriter() override { SecureZeroMemory(pending_.data(), pending_.size()); }
    bool Initialize(const std::string& root, const std::string& staging, std::string& error) {
        Key key{};
        if (!LoadKey(root, key, error, true)) return false;
        std::memcpy(header_.data(), "LUMEWP02", 8);
        Put32(header_.data() + 8, kChunk);
        const bool generated = Random(header_.data() + 24, 24) && cipher_.Initialize(key, header_.data() + 32);
        SecureZeroMemory(key.data(), key.size());
        if (!generated) { error = "WALLPAPER_PROTECTION_CIPHER"; return false; }
        file_.value = CreateFileW(fs::u8path(staging).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_.value == INVALID_HANDLE_VALUE || !WriteAll(file_.value, header_.data(), header_.size())) {
            error = "WALLPAPER_PROTECTION_CREATE"; return false;
        }
        return true;
    }
    bool Append(const std::uint8_t* bytes, std::size_t size, std::string& error) noexcept override {
        try {
            if (finished_ || failed_ || (!bytes && size) || size > lume::wallpaper::kMaxWallpaperBytes - total_)
                return Fail(error, "WALLPAPER_PROTECTION_APPEND");
            total_ += size;
            while (size) {
                const auto count = std::min(size, kChunk - pendingSize_);
                std::memcpy(pending_.data() + pendingSize_, bytes, count);
                bytes += count; size -= count; pendingSize_ += count;
                if (pendingSize_ == kChunk && !FlushRecord(error)) return false;
            }
            return true;
        } catch (...) { return Fail(error, "WALLPAPER_PROTECTION_APPEND"); }
    }
    bool Finish(std::string& error) noexcept override {
        try {
            if (finished_ || failed_ || !total_) return Fail(error, "WALLPAPER_PROTECTION_FINISH");
            if (pendingSize_ && !FlushRecord(error)) return false;
            Put64(header_.data() + 16, total_); Put32(header_.data() + 48, 1);
            if (!cipher_.Transform(true, nullptr, 0, nullptr, header_.data() + 24, 0xffffffffu,
                header_.data(), 64, header_.data() + 64)) return Fail(error, "WALLPAPER_PROTECTION_HEADER");
            LARGE_INTEGER zero{};
            if (!SetFilePointerEx(file_.value, zero, nullptr, FILE_BEGIN) ||
                !WriteAll(file_.value, header_.data(), header_.size()) || !FlushFileBuffers(file_.value))
                return Fail(error, "WALLPAPER_PROTECTION_FLUSH");
            file_.Close(); finished_ = true; return true;
        } catch (...) { return Fail(error, "WALLPAPER_PROTECTION_FINISH"); }
    }
private:
    bool Fail(std::string& error, const char* text) noexcept { failed_ = true; error = text; return false; }
    bool FlushRecord(std::string& error) {
        std::array<unsigned char, kChunk + 16> encoded{};
        const auto aad = RecordAad(header_.data(), index_, static_cast<std::uint32_t>(pendingSize_));
        if (!cipher_.Transform(true, pending_.data(), pendingSize_, encoded.data(), header_.data() + 24,
            index_, aad.data(), aad.size(), encoded.data() + pendingSize_) ||
            !WriteAll(file_.value, encoded.data(), pendingSize_ + 16))
            return Fail(error, "WALLPAPER_PROTECTION_RECORD");
        SecureZeroMemory(pending_.data(), pendingSize_); pendingSize_ = 0; ++index_; return true;
    }
    File file_; Cipher cipher_;
    std::array<unsigned char, kHeader> header_{};
    std::array<unsigned char, kChunk> pending_{};
    std::size_t pendingSize_ = 0;
    std::uint64_t total_ = 0;
    std::uint32_t index_ = 0;
    bool finished_ = false, failed_ = false;
};

} // namespace

struct EncryptedMediaReader::Impl {
    File file;
    Cipher cipher;
    std::array<unsigned char, kHeader> header{};
    std::uint64_t size = 0;
    std::mutex mutex;
};
EncryptedMediaReader::EncryptedMediaReader(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
EncryptedMediaReader::~EncryptedMediaReader() = default;
std::uint64_t EncryptedMediaReader::Size() const noexcept { return impl_->size; }
std::shared_ptr<EncryptedMediaReader> EncryptedMediaReader::Open(
    const std::string& root, const std::string& path, std::string& error) noexcept {
    try {
        auto state = std::make_unique<Impl>(); Key key{};
        if (!LoadKey(root, key, error, false)) return {};
        state->file.value = CreateFileW(fs::u8path(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER physical{};
        bool ok = state->file.value != INVALID_HANDLE_VALUE &&
            ReadAt(state->file.value, 0, state->header.data(), state->header.size()) &&
            std::memcmp(state->header.data(), "LUMEWP02", 8) == 0 &&
            Get32(state->header.data() + 8) == kChunk && Get32(state->header.data() + 48) == 1 &&
            state->cipher.Initialize(key, state->header.data() + 32) &&
            state->cipher.Transform(false, nullptr, 0, nullptr, state->header.data() + 24, 0xffffffffu,
                state->header.data(), 64, state->header.data() + 64) &&
            GetFileSizeEx(state->file.value, &physical);
        SecureZeroMemory(key.data(), key.size());
        state->size = Get64(state->header.data() + 16);
        const auto records = (state->size + kChunk - 1) / kChunk;
        ok = ok && state->size > 0 && state->size <= lume::wallpaper::kMaxWallpaperBytes &&
            physical.QuadPart == static_cast<LONGLONG>(kHeader + state->size + records * 16);
        if (!ok) { error = "WALLPAPER_PROTECTED_FILE_INVALID"; return {}; }
        return std::shared_ptr<EncryptedMediaReader>(new EncryptedMediaReader(std::move(state)));
    } catch (...) { error = "WALLPAPER_PROTECTED_OPEN"; return {}; }
}
bool EncryptedMediaReader::Read(std::uint64_t offset, char* buffer, std::size_t capacity, std::size_t& read) noexcept {
    read = 0;
    try {
        if ((!buffer && capacity) || offset > impl_->size) return false;
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto desired = static_cast<std::size_t>(std::min<std::uint64_t>(capacity, impl_->size - offset));
        std::array<unsigned char, kChunk + 16> encoded{};
        std::array<unsigned char, kChunk> plain{};
        while (read < desired) {
            const auto index = static_cast<std::uint32_t>(offset / kChunk);
            const auto within = static_cast<std::size_t>(offset % kChunk);
            const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(kChunk, impl_->size - std::uint64_t(index) * kChunk));
            const auto aad = RecordAad(impl_->header.data(), index, static_cast<std::uint32_t>(size));
            if (!ReadAt(impl_->file.value, kHeader + std::uint64_t(index) * (kChunk + 16), encoded.data(), size + 16) ||
                !impl_->cipher.Transform(false, encoded.data(), size, plain.data(), impl_->header.data() + 24,
                    index, aad.data(), aad.size(), encoded.data() + size)) {
                SecureZeroMemory(plain.data(), plain.size());
                if (read) SecureZeroMemory(buffer, read);
                read = 0; return false;
            }
            const auto count = std::min(desired - read, size - within);
            std::memcpy(buffer + read, plain.data() + within, count);
            SecureZeroMemory(plain.data(), plain.size());
            offset += count; read += count;
        }
        return true;
    } catch (...) { if (buffer && read) SecureZeroMemory(buffer, read); read = 0; return false; }
}
ProtectedWriterFactory MakeProtectedWriterFactory(const std::string& libraryRoot) noexcept {
    try {
        return [libraryRoot](const std::string& staging, std::string& error) -> std::unique_ptr<IProtectedMediaWriter> {
            try {
                auto writer = std::make_unique<EncryptedWriter>();
                if (!writer->Initialize(libraryRoot, staging, error)) return {};
                return writer;
            } catch (...) { error = "WALLPAPER_PROTECTION_CREATE"; return {}; }
        };
    } catch (...) { return {}; }
}

} // namespace lume::platform::windows::wallpaper
