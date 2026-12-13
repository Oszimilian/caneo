// Headless test of ImNodesInsert (drop on link, snap-connect): ImGui + imnodes without a window,
// mouse input simulated through ImGuiIO.
#include "gui/ImNodesClipboard.hpp"
#include "gui/ImNodesInsert.hpp"

#include <imgui.h>
#include <imnodes.h>

#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int STRIDE = 1024, OUT = 512;
int attr(int node, bool out, int port) { return node * STRIDE + (out ? OUT : 0) + port; }
int node_of(int a) { return a / STRIDE; }

struct Editor {
    ImNodesInsert                      ins;
    std::vector<std::pair<int, int>>   links;   // (out attr, in attr)
    std::optional<std::pair<int, int>> snapped;
    bool                               first = true;
    int                                nodes = 2;
    std::vector<ImVec2>                start{ImVec2(50, 50), ImVec2(500, 300), ImVec2(300, 500)};
    bool                               highlighted = false;   // link 0 highlighted in the last frame

    void frame(ImVec2 mouse, bool down)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(1200, 800));
        ImGui::Begin("canvas", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
        ins.begin_frame();
        ImNodes::BeginNodeEditor();
        for (int n = 1; n <= nodes; ++n) {
            if (first) ImNodes::SetNodeGridSpacePos(n, start[static_cast<std::size_t>(n - 1)]);
            ins.begin_node(n);
            ImNodes::BeginNodeTitleBar();
            ImGui::Text("node %d", n);
            ImNodes::EndNodeTitleBar();
            ins.begin_in(attr(n, false, 0));
            ImGui::TextUnformatted("in");
            ins.end_in();
            ins.begin_out(attr(n, true, 0));
            ImGui::TextUnformatted("out");
            ins.end_out();
            ImNodes::EndNode();
        }
        for (std::size_t i = 0; i < links.size(); ++i) ImNodes::Link(static_cast<int>(i), links[i].first, links[i].second);
        ImNodes::EndNodeEditor();
        first = false;

        std::vector<ImNodesInsert::Link> il;
        for (const auto& [o, in] : links) il.push_back({node_of(o), o, node_of(in), in});
        const ImNodesInsert::Snap snap{[&](int, int in) {
                                           for (const auto& l : links) if (l.second == in) return false;
                                           return true;
                                       }};
        ins.update(il, [](int, std::size_t) { return true; }, &snap);
        if (auto made = ins.take_snap()) {
            snapped = made;
            links.push_back(*made);
        }
        highlighted = !links.empty() && ins.highlighted(0);
        ImGui::End();
        ImGui::Render();
    }
};

ImVec2 node_pos(int n) { return ImNodes::GetNodeScreenSpacePos(n); }

}   // namespace

int main()
{
    ImGui::CreateContext();
    ImNodes::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1200, 800);
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);

    int    rc = 0;
    Editor e;
    for (int i = 0; i < 3; ++i) e.frame(ImVec2(5, 5), false);

    // grab node 2 at its title bar, drag it so that its input sits right of node 1's output
    const ImVec2 n1 = node_pos(1), n2 = node_pos(2), d1 = ImNodes::GetNodeDimensions(1);
    const ImVec2 grab(n2.x + 10, n2.y + 8);
    std::printf("node1 %.0f,%.0f size %.0fx%.0f  node2 %.0f,%.0f\n", n1.x, n1.y, d1.x, d1.y, n2.x, n2.y);
    e.frame(grab, false);
    e.frame(grab, true);
    // target: node 2's left edge a few px right of node 1's right edge, same height
    const ImVec2 target(n1.x + d1.x + 6 + 10, n1.y + 8);
    for (int k = 1; k <= 20; ++k) {
        const float t = k / 20.0f;
        e.frame(ImVec2(grab.x + (target.x - grab.x) * t, grab.y + (target.y - grab.y) * t), true);
    }
    const ImVec2 p2 = node_pos(2);
    std::printf("node2 after drag %.0f,%.0f\n", p2.x, p2.y);
    e.frame(target, false);

    if (!e.snapped) {
        std::printf("FAIL: no snap link\n");
        rc = 1;
    } else {
        std::printf("snap link %d -> %d\n", e.snapped->first, e.snapped->second);
        if (*e.snapped != std::make_pair(attr(1, true, 0), attr(2, false, 0))) {
            std::printf("FAIL: wrong pins\n");
            rc = 1;
        }
    }
    // drop on link: nodes 1 -> 2 far apart and linked, node 3 dragged onto the middle of the link
    {
        ImNodes::DestroyContext();
        ImNodes::CreateContext();
        Editor l;
        l.nodes = 3;
        l.start = {ImVec2(50, 50), ImVec2(700, 50), ImVec2(300, 500)};
        l.links = {{attr(1, true, 0), attr(2, false, 0)}};
        for (int i = 0; i < 3; ++i) l.frame(ImVec2(5, 5), false);
        const ImVec2 a = node_pos(1), b = node_pos(2), d = ImNodes::GetNodeDimensions(1), n3 = node_pos(3);
        const ImVec2 grab(n3.x + 10, n3.y + 8);
        // link runs at about the height of the "out" row of node 1
        const ImVec2 mid((a.x + d.x + b.x) * 0.5f, a.y + d.y * 0.75f);
        const ImVec2 to(mid.x - 20 + 10, mid.y - 30 + 8);   // node 3 (about 60x75) centred on the link
        l.frame(grab, false);
        l.frame(grab, true);
        for (int k = 1; k <= 20; ++k) {
            const float t = k / 20.0f;
            l.frame(ImVec2(grab.x + (to.x - grab.x) * t, grab.y + (to.y - grab.y) * t), true);
        }
        if (!l.highlighted) {
            std::printf("FAIL: link under the dragged node not highlighted\n");
            rc = 1;
        } else {
            std::printf("link under the dragged node highlighted\n");
        }
        l.frame(to, false);

        // copy / paste: select nodes 1 + 2 (linked), copy, paste twice -> new ids, offset, link between the copies
        struct N { int id; float x, y; std::string name; };
        struct L { int from_node, from_port, to_node, to_port; };
        std::vector<N> ns{{1, 50, 50, "scope"}, {2, 700, 50, "b"}, {3, 300, 500, "c"}};
        std::vector<L> ls{{1, 0, 2, 0}, {3, 0, 1, 0}};
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(1);
        ImNodes::SelectNode(2);
        ImNodesClipboard<N, L> clip;
        int next = 1;
        const auto taken = [&](const std::string& c) { for (const auto& n : ns) if (n.name == c) return true; return false; };
        const auto fix   = [&](N& n, const N&) { n.name = ImNodesClipboard<N, L>::unique_name(n.name, taken); };
        if (clip.copy_selected(ns, ls) != 2) {
            std::printf("FAIL: copy did not take the 2 selected nodes\n");
            rc = 1;
        } else {
            clip.paste(ns, ls, next, std::nullopt, fix, [](const L&) { return true; });
            clip.paste(ns, ls, next, ImVec2(1000, 1000), fix, [](const L&) { return true; });
            const bool ok = ns.size() == 7 && ns[3].id == 4 && ns[4].id == 5 && ns[5].id == 6 && ns[3].x == 80 &&
                            ns[3].name == "scope 2" && ns[5].name == "scope 3" && ns[5].x == 1000 && ns[6].x == 1650 &&
                            ls.size() == 4 && ls[2].from_node == 4 && ls[2].to_node == 5 && ls[3].from_node == 6 && ls[3].to_node == 7;
            if (!ok) {
                std::printf("FAIL: paste result\n");
                rc = 1;
            } else {
                std::printf("copy / paste of 2 linked blocks ok\n");
            }
        }
    }
    ImNodes::DestroyContext();
    ImGui::DestroyContext();
    if (!rc) std::printf("imnodes insert test passed\n");
    return rc;
}
