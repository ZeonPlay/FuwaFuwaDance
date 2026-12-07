#include "fs.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace mds {

std::vector<char> ReadFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        throw std::runtime_error("cannot open " + path);
    const auto size = static_cast<std::size_t>(in.tellg());
    std::vector<char> data(size);
    in.seekg(0);
    if (size > 0 && !in.read(data.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("cannot read " + path);
    return data;
}

std::string DirectoryOf(const std::string& path) {
    return fs::path(path).parent_path().string();
}

std::string FileNameOf(const std::string& path) {
    return fs::path(path).filename().string();
}

std::string LowerExtension(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

namespace {

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

} // namespace

std::string ResolvePath(const std::string& base, const std::string& relative) {
    if (relative.empty())
        return "";
    std::string rel = relative;
    std::replace(rel.begin(), rel.end(), '\\', '/');

    fs::path direct = fs::path(base) / rel;
    std::error_code ec;
    if (fs::is_regular_file(direct, ec))
        return direct.string();

    // Walk component by component, matching case-insensitively.
    fs::path current = base.empty() ? fs::path(".") : fs::path(base);
    std::size_t start = 0;
    while (start <= rel.size()) {
        std::size_t slash = rel.find('/', start);
        std::string part = rel.substr(start, slash == std::string::npos ? std::string::npos
                                                                         : slash - start);
        start = slash == std::string::npos ? rel.size() + 1 : slash + 1;
        if (part.empty() || part == ".")
            continue;
        if (part == "..") {
            current = current.parent_path();
            continue;
        }
        fs::path candidate = current / part;
        if (fs::exists(candidate, ec)) {
            current = candidate;
            continue;
        }
        bool found = false;
        for (const auto& entry : fs::directory_iterator(current, ec)) {
            if (EqualsIgnoreCase(entry.path().filename().string(), part)) {
                current = entry.path();
                found = true;
                break;
            }
        }
        if (!found)
            return "";
    }
    return fs::is_regular_file(current, ec) ? current.string() : "";
}

} // namespace mds
