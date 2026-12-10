// The text's fonts of the overlay and the Manager: a Latin font of Windows with
// Anvil's Chinese, Japanese or Korean subset (i18n/cjk_font.hpp) merged into it.
#pragma once

#include "i18n/cjk_font.hpp"

#include <imgui.h>

#include <filesystem>
#include <string>
#include <system_error>

namespace anvil::ui {

// Merges the CJK subset into `font`; nothing for a language without one.
inline void merge_cjk(ImFontAtlas& atlas, ImFont* font, float size, float scale, const i18n::FontData& cjk) {
    if (font == nullptr || cjk.size == 0) return;
    ImFontConfig merge;
    merge.MergeMode = true;
    merge.DstFont = font;
    merge.FontDataOwnedByAtlas = false;  // the binary's resource
    merge.OversampleH = 1;               // ImGui's advice for CJK: a quarter of the atlas
    merge.PixelSnapH = true;
    // Source Han Sans fills more of its height with its ascent and
    // descent than Segoe UI, so the same size draws smaller ideographs.
    merge.GlyphOffset.y = 1.0f * scale;
    atlas.AddFontFromMemoryTTF(const_cast<void*>(cjk.data), static_cast<int>(cjk.size), size * 1.12f, &merge);
}

// The font of `file` at `size`, the subset merged into it; null when there is no such file.
inline ImFont* add_font(ImFontAtlas& atlas, const std::filesystem::path& file, float size, float scale,
                        const i18n::FontData& cjk) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return nullptr;
    ImFontConfig config;
    config.OversampleH = 2;
    const auto name = file.u8string();  // ImGui opens it as UTF-8
    ImFont* font = atlas.AddFontFromFileTTF(reinterpret_cast<const char*>(name.c_str()), size, &config);
    merge_cjk(atlas, font, size, scale, cjk);
    return font;
}

// The text's font. Windows has Segoe UI; under Wine and Proton the fonts'
// folder usually lacks it, and Tahoma or Arial have the same letters. Without
// any, ImGui's own, which is small and Latin only. `size` becomes the font's.
inline ImFont* add_text_font(ImFontAtlas& atlas, const std::filesystem::path& folder, float& size, float scale,
                             const i18n::FontData& cjk) {
    for (const wchar_t* name : {L"segoeui.ttf", L"tahoma.ttf", L"arial.ttf"}) {
        if (ImFont* font = add_font(atlas, folder / name, size, scale, cjk)) return font;
    }
    size = 13.0f * scale;
    ImFontConfig config;
    config.SizePixels = size;
    ImFont* font = atlas.AddFontDefault(&config);
    merge_cjk(atlas, font, size, scale, cjk);
    return font;
}

}  // namespace anvil::ui
