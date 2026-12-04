#include "panels.hpp"

#include <cstring>
#include <memory>
#include <new>

namespace overlay {

namespace {

// The first scripts past Latin, Greek and Cyrillic that Segoe UI has: Hangul
// Jamo, then the CJK blocks up to the end of Hangul, the compatibility forms,
// the fullwidth forms, and the supplementary ideographs.
bool cjk_code_point(std::uint32_t c) {
    return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2E80 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

// ImGui ends a label at "##" and reads the rest as an id.
std::string shown_label(std::string text) {
    for (std::size_t at = text.find("##"); at != std::string::npos; at = text.find("##", at + 2)) text.insert(at + 1, " ");
    return text;
}

}  // namespace

bool has_cjk(std::string_view utf8) {
    for (std::size_t i = 0; i < utf8.size();) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 1;
        std::uint32_t code = lead;
        if ((lead & 0xE0) == 0xC0) {
            length = 2, code = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3, code = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4, code = lead & 0x07;
        }
        if (i + length > utf8.size()) return false;
        for (std::size_t k = 1; k < length; ++k) code = (code << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        if (cjk_code_point(code)) return true;
        i += length;
    }
    return false;
}

bool PanelStore::known(const AnvilPanel* panel) const {
    for (const AnvilPanel& p : panels_) {
        if (&p == panel) return true;
    }
    return false;
}

AnvilResult PanelStore::create(const char* title, AnvilPanel** out) {
    if (title == nullptr || *title == '\0' || out == nullptr || std::strlen(title) > kMaxText) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(mutex_);
    if (panels_.size() >= kMaxPanels) return ANVIL_ERROR_OUT_OF_MEMORY;
    AnvilPanel& panel = panels_.emplace_back();
    panel.index = static_cast<std::uint32_t>(panels_.size() - 1);
    panel.title = shown_label(title);
    if (has_cjk(panel.title)) wants_cjk_.store(true, std::memory_order_release);
    *out = &panel;
    return ANVIL_OK;
}

AnvilResult PanelStore::set_rows(AnvilPanel* panel, const AnvilPanelRow* rows, std::uint32_t count, std::uint32_t row_size) {
    if (panel == nullptr || (count != 0 && rows == nullptr) || count > kMaxRows ||
        row_size < offsetof(AnvilPanelRow, id) + sizeof(std::uint64_t)) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    std::vector<AnvilPanel::Row> copy;
    copy.reserve(count);
    bool cjk = false;
    // The 1.29.0 fields, each read only when row_size covers it; the 1.29.0
    // kinds need the whole row (ADR 0019).
    const bool has_indent = row_size >= offsetof(AnvilPanelRow, indent) + sizeof(std::uint32_t);
    const bool has_state = row_size >= offsetof(AnvilPanelRow, state) + sizeof(std::uint32_t);
    const bool whole = row_size >= ANVIL_PANEL_ROW_SIZE_2;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* row = reinterpret_cast<const AnvilPanelRow*>(reinterpret_cast<const char*>(rows) + i * std::size_t{row_size});
        if (row->kind < ANVIL_PANEL_TEXT || row->kind > ANVIL_PANEL_COLUMNS) return ANVIL_ERROR_INVALID_ARGUMENT;
        // A swatch's colour is behind the first rows' fields.
        if (row->kind == ANVIL_PANEL_SWATCH &&
            (row_size < offsetof(AnvilPanelRow, color) + sizeof(row->color) || (row->color >> 24) != 0)) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        if (row->kind >= ANVIL_PANEL_HEADING && !whole) return ANVIL_ERROR_INVALID_ARGUMENT;
        if (row->kind != ANVIL_PANEL_SEPARATOR && row->label == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
        AnvilPanel::Row& to = copy.emplace_back();
        to.kind = row->kind;
        to.id = row->id;
        if (has_indent) {
            if (row->indent > ANVIL_PANEL_MAX_INDENT) return ANVIL_ERROR_INVALID_ARGUMENT;
            to.indent = row->indent;
        }
        if (has_state && row->kind >= ANVIL_PANEL_HEADING) to.state = row->state != 0;
        if (row->kind == ANVIL_PANEL_SWATCH) to.color = row->color;
        if (row->kind == ANVIL_PANEL_SEPARATOR) continue;
        const std::size_t label = strnlen_s(row->label, kMaxText + 1);
        const std::size_t value = row->value != nullptr ? strnlen_s(row->value, kMaxText + 1) : 0;
        if (label > kMaxText || value > kMaxText) return ANVIL_ERROR_INVALID_ARGUMENT;
        to.label.assign(row->label, label);
        if (row->kind == ANVIL_PANEL_BUTTON || row->kind == ANVIL_PANEL_HEADING || row->kind == ANVIL_PANEL_CHECKBOX) {
            to.label = shown_label(std::move(to.label));
        }
        if (row->value != nullptr && row->kind != ANVIL_PANEL_COLUMNS && row->kind != ANVIL_PANEL_CHECKBOX) {
            to.value.assign(row->value, value);
            to.has_value = true;
        }
        cjk = cjk || has_cjk(to.label) || has_cjk(to.value);
        if (row->kind != ANVIL_PANEL_COLUMNS) continue;
        if (row->cell_count >= ANVIL_PANEL_MAX_CELLS || (row->cell_count != 0 && row->cells == nullptr)) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        to.cells.reserve(row->cell_count);
        for (std::uint32_t c = 0; c < row->cell_count; ++c) {
            const char* cell = row->cells[c];
            if (cell == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
            const std::size_t length = strnlen_s(cell, kMaxText + 1);
            if (length > kMaxText) return ANVIL_ERROR_INVALID_ARGUMENT;
            cjk = cjk || has_cjk(to.cells.emplace_back(cell, length));
        }
    }
    std::lock_guard lock(mutex_);
    if (!known(panel)) return ANVIL_ERROR_INVALID_ARGUMENT;
    panel->rows = std::move(copy);
    if (cjk) wants_cjk_.store(true, std::memory_order_release);
    return ANVIL_OK;
}

AnvilResult PanelStore::on_click(AnvilPanel* panel, AnvilPanelClick click, void* context) {
    std::lock_guard lock(mutex_);
    if (!known(panel)) return ANVIL_ERROR_INVALID_ARGUMENT;
    panel->click = click;
    panel->context = context;
    return ANVIL_OK;
}

void PanelStore::set_shown_locked(AnvilPanel& panel, bool shown) {
    if (panel.shown == shown) return;
    panel.shown = shown;
    if (shown) {
        shown_count_.fetch_add(1, std::memory_order_acq_rel);
    } else {
        shown_count_.fetch_sub(1, std::memory_order_acq_rel);
    }
    sync_locked(panel);
}

// ---- events (ADR 0019) ----------------------------------------------------------

// One piece of main-thread work: kind 0 tells the handler whether the panel is
// shown, any other kind is that event.
struct PanelStore::Work {
    PanelStore* store;
    AnvilPanel* panel;
    std::uint32_t kind;
    std::uint64_t id;
    std::uint32_t state;
};

bool PanelStore::post_locked(Work* work) {
    if (post_ != nullptr && post_(&PanelStore::run_work, work) == ANVIL_OK) return true;
    delete work;
    return false;
}

void PanelStore::sync_locked(AnvilPanel& panel) {
    if (panel.event == nullptr || panel.sync_queued) return;
    if (auto* work = new (std::nothrow) Work{this, &panel, 0, 0, 0}) panel.sync_queued = post_locked(work);
}

void PanelStore::run_work(void* context) {
    const std::unique_ptr<Work> work(static_cast<Work*>(context));
    work->store->run(*work);
}

void PanelStore::run(const Work& work) {
    AnvilPanelEvent event{sizeof(AnvilPanelEvent), work.kind, work.panel, work.id, work.state, 0};
    AnvilPanelEventHandler handler = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(mutex_);
        AnvilPanel& panel = *work.panel;
        if (work.kind == 0) {
            panel.sync_queued = false;
            if (panel.shown == panel.told_shown) return;
            panel.told_shown = panel.shown;
            event.kind = panel.shown ? ANVIL_PANEL_EVENT_SHOWN : ANVIL_PANEL_EVENT_HIDDEN;
            panel.refresh_started = false;
        } else if (work.kind == ANVIL_PANEL_EVENT_REFRESH) {
            panel.refresh_queued = false;
            if (!panel.shown || !panel.told_shown) return;
        }
        handler = panel.event;
        context = panel.event_context;
    }
    // Outside the lock: the handler may call the service.
    if (handler != nullptr) handler(context, &event);
}

AnvilResult PanelStore::on_event(AnvilPanel* panel, AnvilPanelEventHandler handler, void* context) {
    std::lock_guard lock(mutex_);
    if (!known(panel)) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (post_ == nullptr) return ANVIL_ERROR_UNSUPPORTED;
    panel->event = handler;
    panel->event_context = context;
    // A new handler has heard nothing yet: on a shown panel it hears SHOWN.
    panel->told_shown = false;
    sync_locked(*panel);
    return ANVIL_OK;
}

AnvilResult PanelStore::set_refresh(AnvilPanel* panel, std::uint32_t interval_ms) {
    if (interval_ms != 0 && (interval_ms < kMinRefreshMs || interval_ms > kMaxRefreshMs)) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(mutex_);
    if (!known(panel)) return ANVIL_ERROR_INVALID_ARGUMENT;
    panel->refresh_ms = interval_ms;
    panel->refresh_started = false;
    return ANVIL_OK;
}

void PanelStore::drew_locked(AnvilPanel& panel, std::uint64_t now_ms) {
    if (panel.event == nullptr || panel.refresh_ms == 0 || !panel.told_shown || panel.refresh_queued) return;
    // The interval counts from the first frame that drew the panel after SHOWN.
    if (!panel.refresh_started) {
        panel.refresh_started = true;
        panel.refresh_from = now_ms;
        return;
    }
    if (now_ms - panel.refresh_from < panel.refresh_ms) return;
    if (auto* work = new (std::nothrow) Work{this, &panel, ANVIL_PANEL_EVENT_REFRESH, 0, 0}) {
        panel.refresh_from = now_ms;
        panel.refresh_queued = post_locked(work);
    }
}

void PanelStore::flip_locked(AnvilPanel& panel, std::size_t row) {
    if (row >= panel.rows.size()) return;
    AnvilPanel::Row& r = panel.rows[row];
    if (r.kind != ANVIL_PANEL_HEADING && r.kind != ANVIL_PANEL_CHECKBOX) return;
    r.state = !r.state;
    if (panel.event == nullptr) return;
    if (auto* work = new (std::nothrow) Work{this, &panel, ANVIL_PANEL_EVENT_CHANGED, r.id, r.state ? 1u : 0u}) {
        post_locked(work);
    }
}

AnvilResult PanelStore::show(AnvilPanel* panel, bool shown) {
    std::lock_guard lock(mutex_);
    if (!known(panel)) return ANVIL_ERROR_INVALID_ARGUMENT;
    set_shown_locked(*panel, shown);
    return ANVIL_OK;
}

bool PanelStore::shown(const AnvilPanel* panel) const {
    std::lock_guard lock(mutex_);
    return known(panel) && panel->shown;
}

void PanelStore::deliver(const AnvilPanel* panel, std::uint64_t id) const {
    AnvilPanelClick click = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(mutex_);
        if (!known(panel)) return;
        click = panel->click;
        context = panel->context;
    }
    if (click != nullptr) click(context, id);
}

}  // namespace overlay
