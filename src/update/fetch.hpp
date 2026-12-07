#pragma once

// How anvil_update reaches the network (ADR 0026 point 12): one injectable
// function, so the tests need no network, and the download of a pinned file
// to anvil/data/anvil/update/ with its size and SHA-256 checked.
#include "update/outcome.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::update {

struct Artifact;

// What a GET is for: the small limits of the catalog's reads (60 s in all) or
// a download's (60 s without a byte), anvil#540.
enum class FetchKind { Small, Download };

struct FetchResult {
    bool ok = false;         // the whole body went to the sink
    bool cancelled = false;  // the sink said stop
    int http_status = 0;     // a server's answer other than 200
    uint32_t win32 = 0;      // the error of a request that got no answer
    std::string error;       // why not, in English for anvil.log
};

// A piece of the body as it arrives; false stops the request (cancelled).
using Sink = std::function<bool(std::string_view piece)>;
// One HTTPS GET of `url`, its body (at most `limit` bytes, more is an error)
// handed to `sink`.
using Fetch = std::function<FetchResult(const std::string& url, uint64_t limit, FetchKind kind, const Sink& sink)>;

// The real one: WinHTTP through anvil_net (https_get_to), sent as `agent`
// ("Anvil/1.29.0"). Only https:// URLs; anything else fails without a request.
Fetch https_fetch(std::wstring agent);

// The test source (ANVIL_UPDATE_TEST_SOURCE, for a test on a copy of the
// game, in the anvil-update plugin and the Manager): every URL is served from
// `folder`/<the URL's last path component>; a missing file answers 404.
// `pace_ms` waits that long before each 64 KB piece, so a test can watch a
// download's progress and cancel it (test_source_pace_ms()).
Fetch folder_fetch(std::filesystem::path folder, unsigned pace_ms = 0);
// ANVIL_UPDATE_TEST_PACE_MS: the test source's wait per 64 KB piece, at most
// 1000; 0 when it is unset or not a number.
unsigned test_source_pace_ms();
// The name a URL maps to there: its last path component, "" for none or one
// that is not a plain file name.
std::string url_file_name(std::string_view url);

// GETs `url` whole into `body`.
FetchResult fetch_text(const Fetch& fetch, const std::string& url, uint64_t limit, std::string& body);

// anvil/data/anvil/update below the anvil folder: the downloads' folder.
std::filesystem::path update_dir(const std::filesystem::path& anvil_dir);

// Bytes received so far and the pinned size.
using Progress = std::function<void(uint64_t received, uint64_t total)>;
// Polled before each URL and between pieces; true cancels the download.
using Cancelled = std::function<bool()>;

// error: Offline or DownloadFailed (both URLs failed; the last one's status or
// Windows error), HashMismatch, Cancelled, or a file error writing it.
struct DownloadResult : Outcome {
    std::filesystem::path file;    // the checked file, when ok()
    std::vector<std::string> log;  // one line per attempt, for anvil.log
};

// Downloads `artifact` to `dir`/`file_name`: first its url, then its
// fallback_url, each into `file_name`.part, which must end with exactly the
// pinned size and SHA-256 before it is renamed to `file_name` (replacing an
// older one). A cancel stops at once and removes the part file; a failed
// attempt removes it too. `progress` and `cancelled` may be empty.
DownloadResult download(const Fetch& fetch, const Artifact& artifact, const std::filesystem::path& dir,
                        std::string_view file_name, const Progress& progress = {}, const Cancelled& cancelled = {});

}  // namespace anvil::update
