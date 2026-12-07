#include "update/fetch.hpp"

#include "core/versions.hpp"
#include "net/https.hpp"
#include "update/files.hpp"
#include "update/pin.hpp"

#include <windows.h>

#include <chrono>
#include <cwchar>
#include <fstream>
#include <thread>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;
using detail::utf8;
using detail::widen;

// "https://host/path" split; empty host for anything else.
std::pair<std::wstring, std::wstring> split_https(const std::string& url) {
    constexpr std::string_view kScheme = "https://";
    if (!url.starts_with(kScheme)) return {};
    const size_t slash = url.find('/', kScheme.size());
    const std::string host = url.substr(kScheme.size(), slash == std::string::npos ? std::string::npos
                                                                                     : slash - kScheme.size());
    // A host name only: no port, no credentials.
    if (host.empty() || host.find_first_of(":@") != std::string::npos) return {};
    return {widen(host), slash == std::string::npos ? std::wstring(L"/") : widen(url.substr(slash))};
}

}  // namespace

Fetch https_fetch(std::wstring agent) {
    return [agent = std::move(agent)](const std::string& url, uint64_t limit, FetchKind kind, const Sink& sink) {
        FetchResult out;
        const auto [host, path] = split_https(url);
        if (host.empty()) {
            out.error = "not an https link: " + url;
            return out;
        }
        const net::Timeouts timeouts = kind == FetchKind::Download ? net::download_timeouts()
                                                                   : net::small_request_timeouts();
        std::string error;
        std::string english;
        net::GetFailure failure;
        out.ok = net::https_get_to(host.c_str(), path.c_str(), nullptr, limit, timeouts, detail::narrow(host), agent,
                                   sink, error, &english, &out.cancelled, &failure);
        out.http_status = failure.http_status;
        out.win32 = failure.win32;
        if (!out.ok && !out.cancelled) out.error = english;
        return out;
    };
}

FetchResult fetch_text(const Fetch& fetch, const std::string& url, uint64_t limit, std::string& body) {
    body.clear();
    return fetch(url, limit, FetchKind::Small, [&](std::string_view piece) {
        body.append(piece);
        return true;
    });
}

fs::path update_dir(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "update"; }

DownloadResult download(const Fetch& fetch, const Artifact& artifact, const fs::path& dir, std::string_view file_name,
                        const Progress& progress, const Cancelled& cancelled) {
    DownloadResult out;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        const auto code = static_cast<uint32_t>(ec.value());
        set_failure(out, file_error(code), detail::with_code("cannot create " + utf8(dir), code), code, dir);
        out.log.push_back(out.message);
        return out;
    }
    const fs::path target = dir / widen(file_name);
    fs::path part = target;
    part += L".part";
    const auto cancel = [&](const std::string& url) {
        set_failure(out, Error::Cancelled, "cancelled");
        out.log.push_back("download of " + url + " cancelled");
        return out;
    };
    for (const std::string& url : {artifact.url, artifact.fallback_url}) {
        if (url.empty()) continue;
        if (cancelled && cancelled()) return cancel(url);
        const HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            set_failure(out, file_error(code), detail::with_code("cannot write " + utf8(part), code), code, part);
            out.log.push_back(out.message);
            return out;
        }
        uint64_t received = 0;
        DWORD write_error = 0;
        bool stopped = false;
        bool too_long = false;
        // The limit is the largest pin's; the sink stops at the pinned size, so a longer
        // body is a size mismatch, not a failed download.
        const FetchResult got = fetch(url, kMaxArtifactBytes + 1, FetchKind::Download, [&](std::string_view piece) {
            if (cancelled && cancelled()) {
                stopped = true;
                return false;
            }
            if (piece.size() > artifact.size - received) {
                too_long = true;
                return false;
            }
            DWORD written = 0;
            if (!WriteFile(file, piece.data(), static_cast<DWORD>(piece.size()), &written, nullptr) ||
                written != piece.size()) {
                write_error = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
                return false;
            }
            received += piece.size();
            if (progress) progress(received, artifact.size);
            return true;
        });
        CloseHandle(file);
        if (stopped) {
            DeleteFileW(part.c_str());
            return cancel(url);
        }
        Outcome attempt;
        if (write_error != 0) {
            set_failure(attempt, file_error(write_error), detail::with_code("cannot write " + utf8(part), write_error),
                        write_error, part);
        } else if (too_long) {
            set_failure(attempt, Error::HashMismatch,
                        url + ": it has more bytes than the pin's " + std::to_string(artifact.size));
        } else if (!got.ok) {
            // No answer at all (a Windows error) is being offline; anything else a failed download.
            set_failure(attempt, got.http_status == 0 && offline_error(got.win32) ? Error::Offline : Error::DownloadFailed,
                        url + ": " + (got.error.empty() ? std::string("the download failed") : got.error), got.win32);
            attempt.http_status = got.http_status;
        } else if (received != artifact.size) {
            set_failure(attempt, Error::HashMismatch,
                        url + ": it has " + std::to_string(received) + " bytes, the pin says " +
                            std::to_string(artifact.size));
        } else if (const std::string sha = versions::sha256_file(part); sha != artifact.sha256) {
            set_failure(attempt, Error::HashMismatch,
                        url + ": its SHA-256 is " + (sha.empty() ? std::string("unreadable") : sha) +
                            ", the pin says " + artifact.sha256);
        } else if (!MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD code = GetLastError();
            set_failure(attempt, file_error(code), detail::with_code("cannot rename it to " + utf8(target), code), code,
                        target);
        } else {
            static_cast<Outcome&>(out) = Outcome{};
            out.file = target;
            out.path = utf8(target);
            out.log.push_back("downloaded " + url + ": " + std::to_string(received) + " bytes, SHA-256 checked");
            return out;
        }
        DeleteFileW(part.c_str());
        out.log.push_back("download of " + attempt.message);
        // A file error here is this computer's, not the URL's: the fallback would meet it too.
        const bool local = attempt.error == Error::WriteDenied || attempt.error == Error::DiskFull ||
                           attempt.error == Error::FileError;
        static_cast<Outcome&>(out) = std::move(attempt);
        if (local) return out;
    }
    if (out.ok()) set_failure(out, Error::DownloadFailed, "the pin names no URL");
    return out;
}

std::string url_file_name(std::string_view url) {
    const size_t query = url.find_first_of("?#");
    if (query != std::string_view::npos) url = url.substr(0, query);
    const size_t slash = url.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? url : url.substr(slash + 1);
    if (name.empty() || name == "." || name == ".." || name.find_first_of("\\:") != std::string_view::npos) return {};
    return std::string(name);
}

unsigned test_source_pace_ms() {
    wchar_t value[16] = {};
    const DWORD n = GetEnvironmentVariableW(L"ANVIL_UPDATE_TEST_PACE_MS", value, static_cast<DWORD>(std::size(value)));
    if (n == 0 || n >= std::size(value)) return 0;
    wchar_t* end = nullptr;
    const unsigned long ms = std::wcstoul(value, &end, 10);
    return end == value + n ? static_cast<unsigned>(ms < 1000 ? ms : 1000) : 0;
}

Fetch folder_fetch(fs::path folder, unsigned pace_ms) {
    return [folder = std::move(folder), pace_ms](const std::string& url, uint64_t limit, FetchKind,
                                                 const Sink& sink) {
        FetchResult out;
        const std::string name = url_file_name(url);
        std::error_code ec;
        const fs::path file = name.empty() ? fs::path() : folder / detail::widen(name);
        if (name.empty() || !fs::is_regular_file(file, ec)) {
            out.http_status = 404;
            out.error = "the test source has no file for " + url;
            return out;
        }
        if (fs::file_size(file, ec) > limit || ec) {
            out.error = "the test source's " + name + " is larger than expected";
            return out;
        }
        std::ifstream in(file, std::ios::binary);
        std::string piece(64 * 1024, '\0');
        while (in) {
            in.read(piece.data(), static_cast<std::streamsize>(piece.size()));
            const std::streamsize got = in.gcount();
            if (got <= 0) break;
            if (pace_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(pace_ms));
            if (!sink(std::string_view(piece.data(), static_cast<size_t>(got)))) {
                out.cancelled = true;
                return out;
            }
        }
        if (in.bad()) {
            out.error = "the test source's " + name + " cannot be read";
            return out;
        }
        out.ok = true;
        return out;
    };
}

}  // namespace anvil::update
