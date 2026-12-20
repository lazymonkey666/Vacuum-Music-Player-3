#include "pch.h"
#include "PluginManager.h"
#include "LuaProxyUtil.h"

#include <AppState.h>
#include <ManageConfig.h>
#include <platform/platform.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <stdexcept>
#include <tuple>

#if PLATFORM_WINDOWS
#include <winhttp.h>
#else
#include <curl/curl.h>
#endif

namespace {

constexpr size_t kMaxHostReadBytes = 8 * 1024 * 1024;
constexpr size_t kMaxHttpResponseBytes = 8 * 1024 * 1024;

std::string LowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

void RequirePermission(const std::shared_ptr<LuaPluginContext>& ctx,
                       const std::string& permission) {
    if (!ctx->HasPermission(permission)) {
        throw std::runtime_error("permission denied: " + permission);
    }
}

std::filesystem::path CanonicalExisting(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path result = std::filesystem::weakly_canonical(path, ec);
    if (ec) throw std::runtime_error("cannot resolve path: " + PathToUtf8(path));
    return result;
}

bool SamePathComponent(const std::filesystem::path& left,
                       const std::filesystem::path& right) {
#if PLATFORM_WINDOWS
    std::wstring a = left.native();
    std::wstring b = right.native();
    std::transform(a.begin(), a.end(), a.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    std::transform(b.begin(), b.end(), b.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return a == b;
#else
    return left == right;
#endif
}

bool IsPathInside(const std::filesystem::path& root,
                  const std::filesystem::path& candidate) {
    auto rootIt = root.begin();
    auto candidateIt = candidate.begin();
    for (; rootIt != root.end(); ++rootIt, ++candidateIt) {
        if (candidateIt == candidate.end()) return false;
        if (!SamePathComponent(*rootIt, *candidateIt)) return false;
    }
    return true;
}

std::string ReadMusicFile(const std::string& relativeUtf8) {
    if (relativeUtf8.empty() || relativeUtf8.find('\0') != std::string::npos) {
        throw std::runtime_error("fs.read: empty or invalid path");
    }
#if PLATFORM_WINDOWS
    // 拒绝驱动器、UNC 和 NTFS Alternate Data Streams。
    if (relativeUtf8.find(':') != std::string::npos) {
        throw std::runtime_error("fs.read: absolute paths and streams are not allowed");
    }
#endif

    const std::filesystem::path relative(Utf8ToPath(relativeUtf8));
    if (relative.has_root_name() || relative.has_root_directory()) {
        throw std::runtime_error("fs.read: absolute paths are not allowed");
    }
    for (const auto& component : relative) {
        if (component == "..") {
            throw std::runtime_error("fs.read: parent traversal is not allowed");
        }
    }

    const std::string musicFolder = ManageConfig::GetInstance()
        .GetValue<std::string>("music_folder", "");
    if (musicFolder.empty()) {
        throw std::runtime_error("fs.read: music_folder is not configured");
    }

    const std::filesystem::path root = CanonicalExisting(Utf8ToPath(musicFolder));
    if (!std::filesystem::is_directory(root)) {
        throw std::runtime_error("fs.read: music_folder is not a directory");
    }

    const std::filesystem::path candidate = CanonicalExisting(root / relative);
    if (!IsPathInside(root, candidate)) {
        throw std::runtime_error("fs.read: path escapes music_folder");
    }
    if (!std::filesystem::is_regular_file(candidate)) {
        throw std::runtime_error("fs.read: not a regular file");
    }

    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(candidate, ec);
    if (ec) throw std::runtime_error("fs.read: cannot stat file");
    if (size > kMaxHostReadBytes) {
        throw std::runtime_error("fs.read: file exceeds 8 MiB limit");
    }

    std::ifstream file(candidate, std::ios::binary);
    if (!file) throw std::runtime_error("fs.read: cannot open file");
    std::string data(static_cast<size_t>(size), '\0');
    if (size != 0 && !file.read(data.data(), static_cast<std::streamsize>(size))) {
        throw std::runtime_error("fs.read: cannot read file");
    }
    return data;
}

void ValidateHttpUrl(const std::string& url) {
    if (url.empty() || url.size() > 4096 || url.find('\0') != std::string::npos) {
        throw std::runtime_error("http.get: invalid URL");
    }
    const std::string lowered = LowerAscii(url);
    if (lowered.rfind("http://", 0) != 0 && lowered.rfind("https://", 0) != 0) {
        throw std::runtime_error("http.get: only http and https are allowed");
    }
}

#if PLATFORM_WINDOWS

struct WinHttpHandle {
    HINTERNET value = nullptr;
    WinHttpHandle() = default;
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    ~WinHttpHandle() { if (value) WinHttpCloseHandle(value); }
};

std::string HttpGetWindows(const std::string& url) {
    const std::wstring wideUrl = Utf8ToPath(url);
    if (wideUrl.empty()) throw std::runtime_error("http.get: invalid URL encoding");

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &components)) {
        throw std::runtime_error("http.get: malformed URL");
    }
    if (components.nScheme != INTERNET_SCHEME_HTTP
        && components.nScheme != INTERNET_SCHEME_HTTPS) {
        throw std::runtime_error("http.get: only http and https are allowed");
    }

    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring requestPath(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength != 0) {
        requestPath.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    }
    if (requestPath.empty()) requestPath = L"/";

    WinHttpHandle session;
    session.value = WinHttpOpen(L"VacuumMusicPlayer-LuaPlugin/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.value) throw std::runtime_error("http.get: WinHttpOpen failed");

    WinHttpHandle connection;
    connection.value = WinHttpConnect(session.value, host.c_str(),
        components.nPort, 0);
    if (!connection.value) throw std::runtime_error("http.get: WinHttpConnect failed");

    WinHttpHandle request;
    request.value = WinHttpOpenRequest(connection.value, L"GET", requestPath.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!request.value) throw std::runtime_error("http.get: WinHttpOpenRequest failed");

    // 禁止自动重定向，避免插件借 3xx 访问未授权主机。
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY,
        &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(request.value, WINHTTP_NO_REQUEST_DATA, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        throw std::runtime_error("http.get: request failed");
    }
    if (!WinHttpReceiveResponse(request.value, nullptr)) {
        throw std::runtime_error("http.get: no response");
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        throw std::runtime_error("http.get: cannot read status");
    }
    if (statusCode < 200 || statusCode >= 300) {
        throw std::runtime_error("http.get: HTTP " + std::to_string(statusCode));
    }

    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available)) {
            throw std::runtime_error("http.get: cannot query response data");
        }
        if (available == 0) break;
        if (body.size() + available > kMaxHttpResponseBytes) {
            throw std::runtime_error("http.get: response exceeds 8 MiB limit");
        }
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.value, body.data() + offset, available, &read)) {
            throw std::runtime_error("http.get: cannot read response");
        }
        body.resize(offset + read);
        if (read == 0) break;
    }
    return body;
}

#else

size_t CurlWriteCallback(char* data, size_t size, size_t count, void* userdata) {
    const size_t bytes = size * count;
    auto* body = static_cast<std::string*>(userdata);
    if (body->size() + bytes > kMaxHttpResponseBytes) return 0;
    body->append(data, bytes);
    return bytes;
}

std::string HttpGetPosix(const std::string& url) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("http.get: curl_easy_init failed");

    std::string body;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, CurlWriteCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "VacuumMusicPlayer-LuaPlugin/1.0");
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);

    const CURLcode result = curl_easy_perform(curl.get());
    if (result != CURLE_OK) {
        throw std::runtime_error(std::string("http.get: ") + curl_easy_strerror(result));
    }
    return body;
}

#endif

std::string HttpGet(const std::string& url) {
    ValidateHttpUrl(url);
#if PLATFORM_WINDOWS
    return HttpGetWindows(url);
#else
    return HttpGetPosix(url);
#endif
}

} // namespace

void PluginManager::BindHostApi(const std::shared_ptr<LuaPluginContext>& ctx) {
    sol::table host = ctx->env.create_named("host");

    host.set("log", [ctx](const std::string& message, sol::optional<std::string> level) {
        const std::string line = "[LuaPlugin:" + ctx->id + "]["
            + level.value_or("info") + "] " + message.substr(0, 4096) + "\n";
        OutputDebugStringA(line.c_str());
    });
    host.set("has_permission", [ctx](const std::string& permission) {
        return ctx->HasPermission(permission);
    });
    host.set("defer", [ctx](sol::protected_function callback) {
        std::lock_guard<std::mutex> lock(ctx->callMutex);
        if (ctx->shuttingDown) throw std::runtime_error("plugin is shutting down");
        ctx->callQueue.emplace_back([ctx, callback]() mutable {
            sol::protected_function_result result = callback();
            if (!result.valid()) lua_plugin::LogLuaError(ctx, "host.defer", result);
        });
        ctx->callCv.notify_one();
    });

    sol::table fs = host.create_named("fs");
    fs.set("read", [ctx](const std::string& relativePath) {
        RequirePermission(ctx, "fs.read:music_dir");
        return ReadMusicFile(relativePath);
    });

    sol::table http = host.create_named("http");
    http.set("get", [ctx](const std::string& url) {
        RequirePermission(ctx, "network.http");
        return HttpGet(url);
    });

    if (ctx->type == PluginType::PlaybackBackend) {
        sol::table backend = host.create_named("backend");
        backend.set("loaded", [](uint64_t taskId, bool ok, uint64_t durationMs,
                                 const std::string& error) {
            g_sm.OnBackendLoaded(taskId, ok, durationMs, error);
        });
        backend.set("played", [](uint64_t taskId, uint64_t durationMs, int trackIndex) {
            g_sm.OnBackendPlayed(taskId, durationMs, trackIndex);
        });
        backend.set("paused", [](uint64_t taskId, bool ok) {
            g_sm.OnBackendPaused(taskId, ok);
        });
        backend.set("seeked", [](uint64_t taskId, uint64_t positionMs) {
            g_sm.OnBackendSeeked(taskId, positionMs);
        });
        backend.set("ended", [](uint64_t taskId) {
            g_sm.OnBackendEnded(taskId);
        });
    }
}
