#pragma once

// How a step of anvil_update ends, in a form a UI can word (update.hpp), and
// the steps it reports progress for.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace anvil::update {

enum class Error {
    None,
    Offline,           // the network could not be reached (no HTTP answer)
    PinInvalid,        // anvil.json missing (an HTTP error), not JSON, or not a valid pin
    PinUnsigned,       // the signature check refused the envelope, or `auto` without a key
    DownloadFailed,    // the package could not be downloaded from either URL
    HashMismatch,      // it arrived with another size or SHA-256 than the pin's
    ZipRefused,        // the zip checks refused it, or it is not a package
    ManifestMismatch,  // the version folder does not match its manifest.txt
    WriteDenied,       // Windows refused a write (error 5, e.g. a game under Program Files)
    DiskFull,          // error 112 or 39
    LoaderWaiting,     // staged, but the version needs the new loader, which could not be put in place yet
    Cancelled,         // the caller cancelled
    FileError,         // another file operation failed (a file in use, say); win32 names it
};

// "none", "offline", "pin-invalid", ...: for anvil.log and tests.
const char* error_name(Error error);

// What every result carries besides its own fields.
struct Outcome {
    Error error = Error::None;
    uint32_t win32 = 0;    // Windows' error code, when one caused it
    int http_status = 0;   // the HTTP status, when a server answered other than 200
    std::string path;      // the file or folder it concerns, when one
    std::string message;   // English, for anvil.log; "" without an error

    bool ok() const { return error == Error::None; }
};

// Error for a failed file operation of Windows' `code` on `path`: WriteDenied
// for error 5, DiskFull for 112 and 39, FileError otherwise.
Error file_error(uint32_t code);
// A Windows error with no HTTP answer that means the network is out of reach;
// a TLS or certificate failure (WinHTTP 12037, 12038, 12045, 12057, 12157,
// 12169, 12175, 12179) is not: a server answered with something unusable.
bool offline_error(uint32_t code);

// Sets `outcome` to a failure.
void set_failure(Outcome& outcome, Error error, std::string message, uint32_t win32 = 0,
                 const std::filesystem::path& path = {});

// The steps run() reports (update.hpp).
enum class Step { Download, Verify, Unpack, VerifyManifest, Stage, Loader, Switch };
const char* step_name(Step step);

// Progress of `step`: `done` of `total` (bytes for Download and Unpack, 0 of 1
// then 1 of 1 for the others). Called on the thread that runs the update.
using ProgressFn = std::function<void(Step step, uint64_t done, uint64_t total)>;

}  // namespace anvil::update
