#include "update/outcome.hpp"

#include "update/files.hpp"

#include <windows.h>

namespace anvil::update {

const char* error_name(Error error) {
    switch (error) {
    case Error::None: return "none";
    case Error::Offline: return "offline";
    case Error::PinInvalid: return "pin-invalid";
    case Error::PinUnsigned: return "pin-unsigned";
    case Error::DownloadFailed: return "download-failed";
    case Error::HashMismatch: return "hash-mismatch";
    case Error::ZipRefused: return "zip-refused";
    case Error::ManifestMismatch: return "manifest-mismatch";
    case Error::WriteDenied: return "write-denied";
    case Error::DiskFull: return "disk-full";
    case Error::LoaderWaiting: return "loader-waiting";
    case Error::Cancelled: return "cancelled";
    case Error::FileError: return "file-error";
    }
    return "unknown";
}

bool offline_error(uint32_t code) {
    switch (code) {
    case 0:
    case 12037: case 12038: case 12045: case 12057: case 12157: case 12169: case 12175: case 12179:
        return false;
    default:
        return true;
    }
}

Error file_error(uint32_t code) {
    if (code == ERROR_ACCESS_DENIED) return Error::WriteDenied;
    if (code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL) return Error::DiskFull;
    return Error::FileError;
}

void set_failure(Outcome& outcome, Error error, std::string message, uint32_t win32, const std::filesystem::path& path) {
    outcome.error = error;
    outcome.message = std::move(message);
    outcome.win32 = win32;
    if (!path.empty()) outcome.path = detail::utf8(path);
}

const char* step_name(Step step) {
    switch (step) {
    case Step::Download: return "download";
    case Step::Verify: return "verify";
    case Step::Unpack: return "unpack";
    case Step::VerifyManifest: return "verify-manifest";
    case Step::Stage: return "stage";
    case Step::Loader: return "loader";
    case Step::Switch: return "switch";
    }
    return "unknown";
}

}  // namespace anvil::update
