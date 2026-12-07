# Writes manifest.txt of a version folder (ADR 0026, docs/spec/versioned-install-v1.md §2)
# at install time: every file below ANVIL_MANIFEST_DIR but manifest.txt, sorted
# bytewise, with its SHA-256 and size. Run by `cmake --install --component anvil`
# after the folder's files are in place.
if(NOT ANVIL_MANIFEST_DIR OR NOT ANVIL_MANIFEST_VERSION)
    message(FATAL_ERROR "write-version-manifest: ANVIL_MANIFEST_DIR and ANVIL_MANIFEST_VERSION must be set")
endif()
# `cmake --install --prefix <relative>` gives a relative folder: file(INSTALL) puts the files
# below the working folder, but a glob of a relative folder finds none, which wrote an
# empty manifest. Resolve it against the working folder, as the install did.
get_filename_component(ANVIL_MANIFEST_DIR "${ANVIL_MANIFEST_DIR}" ABSOLUTE)
file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${ANVIL_MANIFEST_DIR}" "${ANVIL_MANIFEST_DIR}/*")
list(REMOVE_ITEM _files "manifest.txt")
if(NOT _files)
    # A version folder always has files; an empty manifest would let any folder pass its check.
    message(FATAL_ERROR "write-version-manifest: no files below ${ANVIL_MANIFEST_DIR}")
endif()
list(SORT _files COMPARE STRING CASE SENSITIVE)
set(_text "anvil-manifest 1\nversion ${ANVIL_MANIFEST_VERSION}\nloader_abi 1\ncore_min_loader_abi 1\n")
foreach(_f IN LISTS _files)
    if(IS_SYMLINK "${ANVIL_MANIFEST_DIR}/${_f}")
        message(FATAL_ERROR "write-version-manifest: ${_f} is a link")
    endif()
    file(SHA256 "${ANVIL_MANIFEST_DIR}/${_f}" _hash)
    file(SIZE "${ANVIL_MANIFEST_DIR}/${_f}" _size)
    string(TOLOWER "${_hash}" _hash)
    string(APPEND _text "file ${_hash} ${_size} ${_f}\n")
endforeach()
file(WRITE "${ANVIL_MANIFEST_DIR}/manifest.txt" "${_text}")
list(LENGTH _files _count)
message(STATUS "Manifest: ${ANVIL_MANIFEST_DIR}/manifest.txt (${_count} files)")
