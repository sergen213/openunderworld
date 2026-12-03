// Project meshes (ProjectMesh.hpp).
#include "formats/ProjectMesh.hpp"

#include "cdc/Cdc.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>

namespace ou::formats {

using cdc::FormatError;

static_assert(sizeof(scene::Vertex) == 72, "the .oumesh vertex layout is scene::Vertex");

namespace {
constexpr char kMagic[8] = {'O', 'U', 'M', 'E', 'S', 'H', 0, 0};

template <class T>
void put(std::string& out, const T& v) {
    out.append(reinterpret_cast<const char*>(&v), sizeof(T));
}

struct Reader {
    const std::vector<char>& d;
    size_t at = 0;
    std::string where;
    const char* take(size_t n) {
        if (n > d.size() - at) throw FormatError(where + ": truncated");
        const char* p = d.data() + at;
        at += n;
        return p;
    }
    template <class T>
    T get() {
        T v;
        std::memcpy(&v, take(sizeof(T)), sizeof(T));
        return v;
    }
    uint32_t count(size_t each) { // a count whose payload must fit what is left
        const uint32_t n = get<uint32_t>();
        if (each && n > (d.size() - at) / each) throw FormatError(where + ": count " + std::to_string(n) + " past the end");
        return n;
    }
};

uint32_t pathHash(const std::filesystem::path& p) {
    uint32_t h = 2166136261u; // FNV-1a
    for (const char c : std::filesystem::weakly_canonical(p).string()) h = (h ^ uint8_t(c)) * 16777619u;
    return h;
}

// Next mip: 2x2 box filter (odd edges repeat the last texel).
scene::TextureMip half(const scene::TextureMip& m) {
    scene::TextureMip o;
    o.width = std::max(1u, m.width / 2), o.height = std::max(1u, m.height / 2);
    o.data.resize(size_t(o.width) * o.height * 4);
    for (uint32_t y = 0; y < o.height; ++y)
        for (uint32_t x = 0; x < o.width; ++x)
            for (int c = 0; c < 4; ++c) {
                uint32_t s = 0;
                for (uint32_t dy = 0; dy < 2; ++dy)
                    for (uint32_t dx = 0; dx < 2; ++dx) {
                        const uint32_t sx = std::min(m.width - 1, 2 * x + dx), sy = std::min(m.height - 1, 2 * y + dy);
                        s += m.data[(size_t(sy) * m.width + sx) * 4 + size_t(c)];
                    }
                o.data[(size_t(y) * o.width + x) * 4 + size_t(c)] = uint8_t((s + 2) / 4);
            }
    return o;
}
} // namespace

void writeProjectMesh(const std::filesystem::path& path, const ProjectMesh& m) {
    std::string out(kMagic, sizeof(kMagic));
    put(out, kProjectMeshVersion);
    put(out, uint32_t(m.mesh.vertices.size()));
    out.append(reinterpret_cast<const char*>(m.mesh.vertices.data()), m.mesh.vertices.size() * sizeof(scene::Vertex));
    put(out, uint32_t(m.mesh.indices.size()));
    out.append(reinterpret_cast<const char*>(m.mesh.indices.data()), m.mesh.indices.size() * 4);
    std::map<uint32_t, int32_t> index;
    for (size_t i = 0; i < m.textures.size(); ++i) {
        const auto& t = m.textures[i];
        if (t.format != scene::PixelFormat::RGBA8 || t.mips.empty() || t.cube ||
            t.mips[0].data.size() != size_t(t.mips[0].width) * t.mips[0].height * 4)
            throw FormatError(path.string() + ": texture " + std::to_string(t.id) + " is not plain RGBA8");
        index[t.id] = int32_t(i);
    }
    put(out, uint32_t(m.mesh.submeshes.size()));
    for (const auto& s : m.mesh.submeshes) {
        const auto it = index.find(s.textureId);
        if (s.textureId && it == index.end()) throw FormatError(path.string() + ": submesh names texture " + std::to_string(s.textureId) + " not in the file");
        put(out, s.firstIndex), put(out, s.indexCount), put(out, s.textureId ? it->second : int32_t(-1));
        put(out, uint8_t(s.blend)), put(out, s.alphaRef), put(out, uint8_t(s.doubleSided)), put(out, uint8_t(0));
    }
    put(out, uint32_t(m.textures.size()));
    for (const auto& t : m.textures) {
        put(out, t.mips[0].width), put(out, t.mips[0].height);
        out.append(reinterpret_cast<const char*>(t.mips[0].data.data()), t.mips[0].data.size());
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(out.data(), std::streamsize(out.size()));
    if (!f) throw FormatError(path.string() + ": cannot write");
}

ProjectMesh readProjectMesh(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw FormatError(path.string() + ": cannot read");
    const std::vector<char> d((std::istreambuf_iterator<char>(f)), {});
    Reader r{d, 0, path.string()};
    if (std::memcmp(r.take(8), kMagic, 8) != 0) throw FormatError(r.where + ": not a project mesh");
    if (const uint32_t v = r.get<uint32_t>(); v == 0 || v > kProjectMeshVersion)
        throw FormatError(r.where + ": version " + std::to_string(v) + " is not read by this build");
    ProjectMesh m;
    m.mesh.vertices.resize(r.count(sizeof(scene::Vertex)));
    std::memcpy(m.mesh.vertices.data(), r.take(m.mesh.vertices.size() * sizeof(scene::Vertex)), m.mesh.vertices.size() * sizeof(scene::Vertex));
    m.mesh.indices.resize(r.count(4));
    std::memcpy(m.mesh.indices.data(), r.take(m.mesh.indices.size() * 4), m.mesh.indices.size() * 4);
    if (m.mesh.indices.size() % 3) throw FormatError(r.where + ": index count is not a triangle list");
    for (const uint32_t i : m.mesh.indices)
        if (i >= m.mesh.vertices.size()) throw FormatError(r.where + ": index " + std::to_string(i) + " past the vertices");
    std::vector<int32_t> subTexture(r.count(16));
    m.mesh.submeshes.resize(subTexture.size());
    for (size_t i = 0; i < subTexture.size(); ++i) {
        auto& s = m.mesh.submeshes[i];
        s.firstIndex = r.get<uint32_t>(), s.indexCount = r.get<uint32_t>(), subTexture[i] = r.get<int32_t>();
        const uint8_t blend = r.get<uint8_t>();
        if (blend > uint8_t(scene::Blend::Average)) throw FormatError(r.where + ": submesh blend " + std::to_string(blend));
        s.blend = scene::Blend(blend), s.alphaRef = r.get<uint8_t>(), s.doubleSided = r.get<uint8_t>() != 0, r.get<uint8_t>();
        if (uint64_t(s.firstIndex) + s.indexCount > m.mesh.indices.size()) throw FormatError(r.where + ": submesh past the indices");
    }
    const uint32_t hash = (pathHash(path) & 0x7FFFFu) << 12;
    const uint32_t textures = r.count(8);
    if (textures > 0x1000) throw FormatError(r.where + ": more than 4096 textures");
    for (uint32_t i = 0; i < textures; ++i) {
        scene::TextureData t;
        t.id = kProjectTextureBit | hash | i, t.format = scene::PixelFormat::RGBA8, t.origin = path.string() + "#texture " + std::to_string(i);
        scene::TextureMip mip;
        mip.width = r.get<uint32_t>(), mip.height = r.get<uint32_t>();
        if (!mip.width || !mip.height || mip.width > 16384 || mip.height > 16384) throw FormatError(r.where + ": texture size");
        const size_t bytes = size_t(mip.width) * mip.height * 4;
        const char* p = r.take(bytes);
        mip.data.assign(p, p + bytes);
        t.mips.push_back(std::move(mip));
        while (t.mips.back().width > 1 || t.mips.back().height > 1) t.mips.push_back(half(t.mips.back()));
        m.textures.push_back(std::move(t));
    }
    for (size_t i = 0; i < subTexture.size(); ++i) {
        if (subTexture[i] >= int32_t(textures)) throw FormatError(r.where + ": submesh names texture " + std::to_string(subTexture[i]));
        m.mesh.submeshes[i].textureId = subTexture[i] < 0 ? 0 : m.textures[size_t(subTexture[i])].id;
    }
    m.mesh.origin = path.string();
    return m;
}

} // namespace ou::formats
