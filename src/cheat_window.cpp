#include "cheat_window.h"
#include "core.h"

namespace {
bool input_text(const char *label, std::string &value) {
    return ImGui::InputText(label, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize,
                            [](ImGuiInputTextCallbackData *data) {
                                auto &text = *static_cast<std::string *>(data->UserData);
                                text.resize(data->BufTextLen);
                                data->Buf = text.data();
                                return 0;
                            }, &value);
}
} // namespace

void CheatWindow::reset() {
    visible = dirty = false;
    selected = -1;
    draft.clear();
    last_file.clear();
    error.clear();
    browser.Close();
}

void CheatWindow::draw_list() {
    const float height = std::max(ImGui::GetTextLineHeightWithSpacing() * 4,
                                  ImGui::GetContentRegionAvail().y * .55f);
    if (ImGui::BeginTable("Cheat list", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                            ImGuiTableFlags_ScrollY, ImVec2(0, height))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Enabled", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Cheat", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Handler", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(int(draft.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                auto &cheat = draft[i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                dirty |= ImGui::Checkbox("##enabled", &cheat.enabled);
                ImGui::TableSetColumnIndex(1);
                const auto &name = cheat.description.empty() ? cheat.code : cheat.description;
                const auto label = (name.empty() ? "Unnamed cheat" : name) + std::string("###select");
                if (ImGui::Selectable(label.c_str(), selected == i))
                    selected = i;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !name.empty()) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35);
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(cheat.memory ? "Memory" : "Emulator");
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (selected < 0)
        return;
    ImGui::PushID(selected);
    auto &cheat = draft[selected];
    dirty |= input_text("Description", cheat.description);
    if (cheat.memory) {
        ImGui::Text("Memory address 0x%08X   Value 0x%X   %u-bit", unsigned(cheat.memory->address),
                    unsigned(cheat.memory->value), 1u << cheat.memory->size_index);
    } else {
        dirty |= input_text("Code", cheat.code);
    }
    if (ImGui::Button("Remove selected")) {
        draft.erase(draft.begin() + selected);
        selected = -1;
        dirty = true;
    }
    ImGui::PopID();
}

void CheatWindow::open_browser(const fs::path &directory, bool save) {
    saving = save;
    BrowserConfig config;
    config.path = (last_file.empty() ? directory : last_file.parent_path()).u8string();
    if (save) {
        config.flags = BrowserFlags_ConfirmOverwrite;
        config.filePathName = last_file.empty() ? "cheats.cht" : last_file.filename().u8string();
    }
    browser.OpenDialog("CheatFile", save ? "Save cheat file" : "Load cheat file", ".cht", config);
}

void CheatWindow::draw(Core &core, const fs::path &directory) {
    if (visible && core.loaded()) {
        const float em = ImGui::GetFontSize();
        ImGui::SetNextWindowSize(ImVec2(em * 39, em * 29), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Cheats", &visible)) {
            if (ImGui::Button("Load .cht..."))
                open_browser(directory, false);
            ImGui::SameLine();
            ImGui::BeginDisabled(draft.empty());
            if (ImGui::Button("Save .cht as..."))
                open_browser(directory, true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(draft.size() >= max_cheats);
            if (ImGui::Button("Add code")) {
                draft.emplace_back();
                selected = int(draft.size()) - 1;
                dirty = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(draft.empty());
            if (ImGui::Button("Clear list")) {
                draft.clear();
                selected = -1;
                dirty = true;
            }
            ImGui::EndDisabled();

            draw_list();
            ImGui::BeginDisabled(!dirty);
            if (ImGui::Button("Apply changes")) {
                try {
                    core.set_cheats(draft);
                    dirty = false;
                    error.clear();
                } catch (const std::exception &e) {
                    error = e.what();
                }
            }
            ImGui::EndDisabled();
            if (dirty) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Unapplied changes");
            }
            if (!error.empty())
                ImGui::TextWrapped("%s", error.c_str());
            if (core.cheat_memory_unavailable())
                ImGui::TextWrapped("One or more active cheats could not access the requested core memory.");
        }
        ImGui::End();
    }
    if (browser.Display("CheatFile")) {
        if (browser.IsOk()) {
            const auto path = fs::u8path(browser.GetFilePathName());
            try {
                if (saving) {
                    save_cheat_file(path, draft);
                } else {
                    draft = load_cheat_file(path);
                    selected = -1;
                    dirty = true;
                    visible = true;
                }
                last_file = path;
                error.clear();
            } catch (const std::exception &e) {
                error = e.what();
                visible = true;
            }
        }
        browser.Close();
    }
}
