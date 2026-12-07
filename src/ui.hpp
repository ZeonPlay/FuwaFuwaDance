// Dear ImGui editor interface: dockable Scene, Bones, Bone inspector,
// Morphs and Timeline panels around a central 3D viewport.
#pragma once

namespace mds {

struct App;

// Builds the whole UI for this frame and updates app.view* with the
// central viewport rectangle.  Also handles viewport mouse input and
// keyboard shortcuts.  Call between ImGui::NewFrame() and ImGui::Render().
void DrawUI(App& app);

// Keeps the quality / power settings and the overlay switch in imgui.ini.
// Call once after ImGui::CreateContext(), before the first frame.
void RegisterSettings(App& app);

} // namespace mds
