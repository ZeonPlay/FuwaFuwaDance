// MikuMikuDance project (.pmm) loader and writer.
#pragma once

#include <string>
#include <vector>

namespace mds {

struct App;

// Replaces the current scene with the project: models (with their keys),
// camera keys, music and the current frame.  Throws std::runtime_error.
void LoadPMM(App& app, const std::string& path);
// Saves the scene as a MikuMikuDance 9.32 project (format 0002).  Problems
// that do not stop the save (limits of the format) go to *warnings.
// Throws std::runtime_error.
void SavePMM(const App& app, const std::string& path, std::vector<std::string>* warnings = nullptr);

} // namespace mds
