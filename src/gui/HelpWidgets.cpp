#include "HelpWidgets.hpp"

#include "compat/OpenUrl.hpp"
#include "pcan/PcanChannel.hpp"
#include "vector/VectorChannel.hpp"

#include <imgui.h>

namespace help {

namespace {

const ImVec4 COL_ERROR = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_OK    = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

struct Guide {
    const char* title;
    const char* url;
    const char* url_label;
    const char* steps[4];
};

const Guide& guide(Driver d)
{
    static const Guide pcan_guide{
        "PEAK PCAN driver (PCAN-Basic)",
        pcan::DRIVER_URL,
        "Open the PEAK download page",
        {
            "Open the PEAK download page (button below) and download the \"PEAK-System Driver Setup\" for Windows.",
            "Unzip it and run the setup. Keep \"PCAN-Basic API\" selected (Tools / APIs) - caneo uses its PCANBasic.dll.",
            "Plug in the adapter. The Windows device manager lists it under \"CAN-Hardware\" (e.g. PCAN-USB Pro FD).",
            "Click \"Check again\". caneo does not need a restart; nothing has to be copied next to caneo.exe.",
        },
    };
    static const Guide vector_guide{
        "Vector driver (XL Driver Library)",
        vxl::DRIVER_URL,
        "Open the Vector download page",
        {
            "Open the Vector page (button below) and download the \"Vector Driver Package\" / driver setup for Windows "
            "10 and 11. It is free of charge for Vector hardware, no CANoe license is needed.",
            "Run the setup and select the driver of your interface (VN1610, VN1630, VN1640, ...). It installs the XL Driver "
            "Library (vxlapi64.dll) that caneo uses.",
            "Plug in the interface; \"Vector Hardware Manager\" (or \"Vector Hardware Config\") shows its channels.",
            "Click \"Check again\". If the driver still cannot be opened, restart caneo.",
        },
    };
    return d == Driver::pcan ? pcan_guide : vector_guide;
}

}   // namespace

std::string doc_url(const std::string& path) { return std::string(REPO_URL) + "/blob/main/docs/" + path; }

void link_button(const char* label, const std::string& url, std::string* error)
{
    if (ImGui::Button(label)) {
        const auto e = platform::open_url(url);
        if (error) *error = e;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n(right-click: copy the address)", url.c_str());
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::SetClipboardText(url.c_str());
}

const char* driver_name(Driver d) { return d == Driver::pcan ? "PEAK PCAN" : "Vector"; }

bool driver_guide(Driver d, const std::string& error, float wrap_em)
{
    const Guide& g = guide(d);
    ImGui::PushID(static_cast<int>(d));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * wrap_em);

    ImGui::TextUnformatted(g.title);
    if (error.empty()) {
        ImGui::TextColored(COL_OK, "installed - the driver was found.");
    } else {
        ImGui::TextColored(COL_ERROR, "%s", error.c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("How to install it:");
        for (int i = 0; i < 4; ++i) {
            ImGui::Text("%d.", i + 1);
            ImGui::SameLine();
            ImGui::TextWrapped("%s", g.steps[i]);
        }
    }
    ImGui::PopTextWrapPos();

    static std::string open_error;
    link_button(g.url_label, g.url, &open_error);
    ImGui::SameLine();
    const bool retry = ImGui::Button("Check again");
    if (!open_error.empty()) ImGui::TextColored(COL_ERROR, "%s", open_error.c_str());
    ImGui::PopID();
    return retry;
}

}   // namespace help
