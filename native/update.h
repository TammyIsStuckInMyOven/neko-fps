#pragma once
#include "core.h"

struct HttpHandle {
    HINTERNET handle;
    HttpHandle(HINTERNET value) : handle(value) {
        if (!handle)
            throw std::runtime_error("Network unavailable");
    }
    ~HttpHandle() { WinHttpCloseHandle(handle); }
};

string fetch(const string &name, size_t limit) {
    auto url = wide("/neko/" + name);
    HttpHandle session(WinHttpOpen(L"NekoFPS-Updater/2.0 (Windows)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   nullptr, nullptr, 0));
    WinHttpSetTimeouts(session.handle, 5000, 5000, 8000, 15000);
    HttpHandle connection(WinHttpConnect(session.handle, L"abdulla.one", INTERNET_DEFAULT_HTTPS_PORT, 0));
    HttpHandle request(WinHttpOpenRequest(connection.handle, L"GET", url.c_str(), nullptr, nullptr, nullptr,
                                          WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpSendRequest(request.handle, nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr) ||
        !WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &status, &size, nullptr) ||
        status != 200)
        throw std::runtime_error("Cannot reach the release server");
    string response;
    char bytes[32768];
    DWORD length;
    do {
        if (!WinHttpReadData(request.handle, bytes, sizeof(bytes), &length) ||
            response.size() + length > limit)
            throw std::runtime_error("Incomplete or oversized update");
        response.append(bytes, length);
    } while (length);
    return response;
}

string decode64(const string &encoded, DWORD format) {
    DWORD length = 0;
    if (!CryptStringToBinaryA(encoded.data(), (DWORD)encoded.size(), format, nullptr, &length, nullptr,
                              nullptr))
        throw std::runtime_error("Invalid update data");
    string result(length, 0);
    if (!CryptStringToBinaryA(encoded.data(), (DWORD)encoded.size(), format, (BYTE *)result.data(), &length,
                              nullptr, nullptr))
        throw std::runtime_error("Invalid update data");
    return result;
}

std::array<BYTE, 32> digest(const string &data) {
    BCRYPT_ALG_HANDLE algorithm{};
    std::array<BYTE, 32> value{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        throw std::runtime_error("SHA-256 is unavailable");
    auto result =
        BCryptHash(algorithm, nullptr, 0, (BYTE *)data.data(), (ULONG)data.size(), value.data(), 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!BCRYPT_SUCCESS(result))
        throw std::runtime_error("Checksum failed");
    return value;
}

string checksum(const string &data) {
    string hex;
    const char *chars = "0123456789abcdef";
    for (auto b : digest(data)) {
        hex += chars[b >> 4];
        hex += chars[b & 15];
    }
    return hex;
}

std::array<int, 3> versionNumbers(const string &value) {
    std::array<int, 3> parts{};
    int index = 0, digits = 0;
    for (char c : value) {
        if (c == '.' && digits && index < 2) {
            ++index;
            digits = 0;
        } else if (c >= '0' && c <= '9' && ++digits <= 6)
            parts[index] = parts[index] * 10 + c - '0';
        else
            throw std::runtime_error("Invalid version");
    }
    if (!digits || index != 2)
        throw std::runtime_error("Incomplete version");
    return parts;
}

void verify(const Json &release) {
    string tag = release.at("version"), hash = release.at("sha256");
    auto signature = decode64(release.at("signature"), CRYPT_STRING_BASE64);
    auto cert = decode64(resource(SIGNER), CRYPT_STRING_BASE64HEADER);
    auto context = CertCreateCertificateContext(X509_ASN_ENCODING, (BYTE *)cert.data(), (DWORD)cert.size());
    if (!context)
        throw std::runtime_error("Missing release certificate");
    BCRYPT_KEY_HANDLE key{};
    bool ok = CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, &context->pCertInfo->SubjectPublicKeyInfo, 0,
                                          nullptr, &key);
    CertFreeCertificateContext(context);
    if (!ok)
        throw std::runtime_error("Invalid release key");
    auto message = digest(string("NekoFPS|native-") + platform + "|" + tag + "|" + hash);
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    auto result = BCryptVerifySignature(key, &padding, message.data(), 32, (BYTE *)signature.data(),
                                        (ULONG)signature.size(), BCRYPT_PAD_PKCS1);
    BCryptDestroyKey(key);
    if (!BCRYPT_SUCCESS(result))
        throw std::runtime_error("Invalid release signature");
}

struct Release {
    string tag, data;
};

Release downloadUpdate(bool force = false) {
    auto metadata = Json::parse(fetch(string("latest-") + platform + ".json", 4096));
    verify(metadata);
    string tag = metadata.at("version");
    if (!force && versionNumbers(tag) <= versionNumbers(version))
        return {};
    auto data = fetch(string("Neko-FPS-") + platform + ".exe", 25 * 1024 * 1024);
    if (checksum(data) != metadata.at("sha256").get<string>())
        throw std::runtime_error("Update checksum mismatch");
    return {tag, std::move(data)};
}

void installUpdate(const string &data) {
    auto path = executable(), backup = path, staged = path;
    backup.replace_extension(L".neko-previous");
    staged += L".neko-update";
    saveFile(staged, data);
    if (!MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(staged.c_str());
        throw std::runtime_error("Cannot replace this copy. Download the latest installer at abdulla.one/neko.");
    }
    if (!MoveFileW(staged.c_str(), path.c_str())) {
        MoveFileW(backup.c_str(), path.c_str());
        DeleteFileW(staged.c_str());
        throw std::runtime_error("Could not install the update");
    }
}
