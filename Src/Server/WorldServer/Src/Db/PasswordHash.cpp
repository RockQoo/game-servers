#include "pch.h"

#include "Db/PasswordHash.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <bcrypt.h>

namespace
{
    // SHA-256
    constexpr size_t kHashLength = 32;

    // base64: 3바이트(24비트)를 6비트 글자 4개로 쓴다.
    constexpr int32_t kBase64BytesPerGroup = 3;
    constexpr int32_t kBase64CharsPerGroup = 4;
    constexpr int32_t kBase64BitsPerChar = 6;
    constexpr int32_t kBase64CharMask = 0x3F;
    // 묶음 안 글자 자리(첫째 ~ 셋째)를 꺼내는 이동. 넷째는 이동 없음.
    constexpr int32_t kFirstCharShift = 18;
    constexpr int32_t kSecondCharShift = 12;
    constexpr int32_t kThirdCharShift = 6;
    // 묶음 안 바이트 자리(첫째·둘째)를 넣는 이동. 셋째는 이동 없음.
    constexpr int32_t kFirstByteShift = 16;
    constexpr int32_t kSecondByteShift = 8;
    constexpr int32_t kBitsPerByte = 8;
    constexpr int32_t kByteMask = 0xFF;
    // 알파벳 안 구역 시작: A~Z 0, a~z 26, 0~9 52, '+' 62, '/' 63
    constexpr int32_t kLowerFirstIndex = 26;
    constexpr int32_t kDigitFirstIndex = 52;
    constexpr int32_t kPlusIndex = 62;
    constexpr int32_t kSlashIndex = 63;

    // base64 를 직접 둔 이유: CryptStringToBinary 는 crypt32.lib 의존이 늘고 하는 일은 30줄이다.
    [[nodiscard]] int32_t DecodeChar(const char character) noexcept
    {
        if (character >= 'A' && character <= 'Z') { return character - 'A'; }
        if (character >= 'a' && character <= 'z') { return character - 'a' + kLowerFirstIndex; }
        if (character >= '0' && character <= '9') { return character - '0' + kDigitFirstIndex; }
        if (character == '+') { return kPlusIndex; }
        if (character == '/') { return kSlashIndex; }
        return -1;
    }

    [[nodiscard]] std::string EncodeBase64(const std::span<const uint8_t> data)
    {
        static constexpr std::string_view kAlphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        std::string out;
        out.reserve((data.size() + 2) / kBase64BytesPerGroup * kBase64CharsPerGroup);

        size_t index = 0;
        for (; index + 2 < data.size(); index += kBase64BytesPerGroup)
        {
            const uint32_t triple = (static_cast<uint32_t>(data[index]) << kFirstByteShift)
                                    | (static_cast<uint32_t>(data[index + 1]) << kSecondByteShift)
                                    | static_cast<uint32_t>(data[index + 2]);
            out.push_back(kAlphabet[(triple >> kFirstCharShift) & kBase64CharMask]);
            out.push_back(kAlphabet[(triple >> kSecondCharShift) & kBase64CharMask]);
            out.push_back(kAlphabet[(triple >> kThirdCharShift) & kBase64CharMask]);
            out.push_back(kAlphabet[triple & kBase64CharMask]);
        }

        // .NET Convert.ToBase64String 과 같은 '=' 채움이라 시드 해시와 형식이 섞여도 된다.
        if (const auto remaining = data.size() - index; remaining > 0)
        {
            uint32_t triple = static_cast<uint32_t>(data[index]) << kFirstByteShift;
            if (remaining == 2)
            {
                triple |= static_cast<uint32_t>(data[index + 1]) << kSecondByteShift;
            }

            out.push_back(kAlphabet[(triple >> kFirstCharShift) & kBase64CharMask]);
            out.push_back(kAlphabet[(triple >> kSecondCharShift) & kBase64CharMask]);
            out.push_back(remaining == 2 ? kAlphabet[(triple >> kThirdCharShift) & kBase64CharMask] : '=');
            out.push_back('=');
        }

        return out;
    }

    [[nodiscard]] bool TryDecodeBase64(const std::string_view text, std::vector<uint8_t>& outBytes)
    {
        outBytes.clear();
        outBytes.reserve(text.size() * kBase64BytesPerGroup / kBase64CharsPerGroup);

        uint32_t accumulator = 0;
        int32_t bitsCollected = 0;

        for (const char character : text)
        {
            if (character == '=')
            {
                break;
            }

            const int32_t value = DecodeChar(character);
            if (value < 0)
            {
                return false;
            }

            accumulator = (accumulator << kBase64BitsPerChar) | static_cast<uint32_t>(value);
            bitsCollected += kBase64BitsPerChar;

            if (bitsCollected >= kBitsPerByte)
            {
                bitsCollected -= kBitsPerByte;
                outBytes.push_back(static_cast<uint8_t>((accumulator >> bitsCollected) & kByteMask));
            }
        }

        return true;
    }

    // memcmp 를 쓰지 않는다: 일찍 반환하면 응답 시간으로 해시 앞부분을 한 바이트씩 맞춰볼 수 있다.
    [[nodiscard]] bool IsEqualInConstantTime(const std::vector<uint8_t>& leftBytes,
                                             const std::array<uint8_t, kHashLength>& rightBytes) noexcept
    {
        if (leftBytes.size() != rightBytes.size())
        {
            return false;
        }

        uint8_t difference = 0;
        for (size_t index = 0; index < leftBytes.size(); ++index)
        {
            difference |= static_cast<uint8_t>(leftBytes[index] ^ rightBytes[index]);
        }
        return difference == 0;
    }

    [[nodiscard]] bool TryDeriveKey(const std::string& password, const std::vector<uint8_t>& saltBytes,
                                    const uint64_t iterations,
                                    std::array<uint8_t, kHashLength>& outBytes)
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;

        // HMAC 플래그가 없으면 순수 SHA-256 핸들이 나와 PBKDF2가 실패한다.
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                                        nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)))
        {
            return false;
        }

        const auto status = BCryptDeriveKeyPBKDF2(
            algorithm,
            reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
            static_cast<ULONG>(password.size()),
            saltBytes.empty() ? nullptr : const_cast<PUCHAR>(saltBytes.data()),
            static_cast<ULONG>(saltBytes.size()),
            iterations,
            outBytes.data(), static_cast<ULONG>(outBytes.size()), 0);

        BCryptCloseAlgorithmProvider(algorithm, 0);
        return BCRYPT_SUCCESS(status);
    }

    // 반복 1000 은 시드와 같고 실서비스 값이 아니다: 로그인이 몰리는 부하 테스트에서 PBKDF2 CPU 가
    // DB 대기 시간을 가리지 않게. 올려도 형식이 횟수를 품어 기존 플레이어는 그대로 둔다.
    constexpr uint64_t kSignUpIterations = 1000;
    constexpr size_t kSaltLength = 16;
}

bool IsPasswordCorrect(const std::string& password, const std::string& storedHash)
{
    const auto firstDot = storedHash.find('.');
    if (firstDot == std::string::npos)
    {
        return false;
    }

    const auto secondDot = storedHash.find('.', firstDot + 1);
    if (secondDot == std::string::npos)
    {
        return false;
    }

    const std::string_view iterationsText(storedHash.data(), firstDot);
    uint64_t iterations = 0;
    const auto parsed = std::from_chars(iterationsText.data(),
                                        iterationsText.data() + iterationsText.size(), iterations);
    if (parsed.ec != std::errc{} || iterations == 0)
    {
        return false;
    }

    std::vector<uint8_t> saltBytes;
    std::vector<uint8_t> expectedBytes;
    if (!TryDecodeBase64(std::string_view(storedHash).substr(firstDot + 1, secondDot - firstDot - 1), saltBytes)
        || !TryDecodeBase64(std::string_view(storedHash).substr(secondDot + 1), expectedBytes))
    {
        return false;
    }

    std::array<uint8_t, kHashLength> derivedBytes{};
    if (!TryDeriveKey(password, saltBytes, iterations, derivedBytes))
    {
        return false;
    }

    return IsEqualInConstantTime(expectedBytes, derivedBytes);
}

std::string HashPassword(const std::string& password)
{
    // std::mt19937 은 시드만 알면 재현되므로 솔트에 쓸 수 없다.
    std::vector<uint8_t> saltBytes(kSaltLength);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, saltBytes.data(), static_cast<ULONG>(saltBytes.size()),
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
    {
        return {};
    }

    std::array<uint8_t, kHashLength> derivedBytes{};
    if (!TryDeriveKey(password, saltBytes, kSignUpIterations, derivedBytes))
    {
        return {};
    }

    return std::to_string(kSignUpIterations) + "." + EncodeBase64(saltBytes) + "." + EncodeBase64(derivedBytes);
}
