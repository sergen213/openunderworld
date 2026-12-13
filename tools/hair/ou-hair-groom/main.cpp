// ou-hair-groom: generate, validate, inspect and convert strand grooms (docs/hair/ASSET_PIPELINE.md).
//
//   ou-hair-groom generate <gameDir> <outDir> [--outfit NAME|all] [--params FILE] [--json]
//   ou-hair-groom validate <groom> [--bones N]
//   ou-hair-groom stats <groom>
//   ou-hair-groom convert <in> <out> [--lod-shuffle SEED]      (.json <-> binary; shuffle = LOD order for authored grooms)
//   ou-hair-groom export <groom> <out.obj|out.ply> [--preset NAME] [--follow]
//   ou-hair-groom preview <gameDir> <outfit> <groom> <outDir> [--preset NAME] [--size N]
//   ou-hair-groom tfx-import <in.tfx> [in.tfxbone] <out> [--scale S] [--y-up] [--bone-names a,b,...] [--group NAME]
//   ou-hair-groom tfx-export <groom> <groupIndex> <out.tfx> [out.tfxbone]
//
// <groom> files: .json = JSON description, anything else = binary cache (.ouhair). Game data stays out of the repository:
// generated grooms and previews go wherever <outDir> points.
#include "cdc/Cdc.hpp"
#include "hair/Binding.hpp"
#include "hair/Groom.hpp"
#include "hair/LaraGroom.hpp"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>

namespace fs = std::filesystem;
using namespace ou;
using namespace ou::hair;

namespace {

std::vector<uint8_t> readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
void writeFile(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream f(p, std::ios::binary);
    if (!f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()))) throw std::runtime_error("cannot write " + p.string());
}

const char* arg(int argc, char** argv, const char* name) {
    for (int i = 0; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return nullptr;
}
bool flag(int argc, char** argv, const char* name) {
    for (int i = 0; i < argc; ++i)
        if (!std::strcmp(argv[i], name)) return true;
    return false;
}

const Preset* findPreset(const Groom& g, const char* name) {
    if (!name) return nullptr;
    for (const auto& p : g.presets)
        if (p.name == name) return &p;
    throw std::runtime_error(std::string("unknown preset ") + name);
}

void printStats(const Groom& g) {
    std::printf("%s: %zu groups, %zu colliders, skeleton %u bones, hash %016llx\n", g.name.c_str(), g.groups.size(), g.colliders.size(),
                g.skeletonBones, static_cast<unsigned long long>(g.contentHash()));
    for (const auto& gr : g.groups) {
        float lmin = 1e9f, lmax = 0, lsum = 0;
        std::vector<glm::vec3> pts;
        for (uint32_t s = 0; s < gr.guideCount(); ++s) {
            pts.clear();
            for (const auto& p : gr.strand(s)) pts.emplace_back(p);
            const float l = polylineLength(pts);
            lmin = std::min(lmin, l), lmax = std::max(lmax, l), lsum += l;
        }
        std::printf("  %-12s guides %5u x %2u pts, follow %2u, min quality %u, length %.1f / %.1f / %.1f (min/mean/max units)\n", gr.name.c_str(),
                    gr.guideCount(), gr.pointsPerStrand, gr.followPerGuide, gr.minQuality, lmin, lsum / float(std::max(1u, gr.guideCount())), lmax);
    }
    const Stats m = stats(g);
    std::printf("  master: %u guides, %u strands, %u vertices\n", m.guides, m.strands, m.vertices);
    for (const auto& p : g.presets) {
        const Stats s = stats(g, &p);
        std::printf("  %-10s %5u guides, %6u strands, %7u vertices\n", p.name.c_str(), s.guides, s.strands, s.vertices);
    }
}

// Strands (guides + follow) of a preset as polylines, with their group index.
struct Line { uint32_t group; std::vector<glm::vec3> p; };
std::vector<Line> polylines(const Groom& g, const Preset* p, bool follow) {
    std::vector<Line> out;
    for (uint32_t gi = 0; gi < g.groups.size(); ++gi) {
        const auto& gr = g.groups[gi];
        if (p && gr.minQuality > p->quality) continue;
        const uint32_t guides = p ? lodGuides(gr, *p) : gr.guideCount();
        const uint32_t nf = !follow ? 0 : p ? std::min(p->followCount, gr.followPerGuide) : gr.followPerGuide;
        for (uint32_t s = 0; s < guides; ++s) {
            Line l{gi, {}};
            for (const auto& q : gr.strand(s)) l.p.emplace_back(q);
            out.push_back(std::move(l));
            for (uint32_t f = 0; f < nf; ++f) {
                Line fl{gi, {}};
                followStrand(gr, s, f, fl.p);
                out.push_back(std::move(fl));
            }
        }
    }
    return out;
}

void exportLines(const std::vector<Line>& lines, const fs::path& out) {
    std::ofstream f(out);
    size_t nv = 0;
    for (const auto& l : lines) nv += l.p.size();
    if (out.extension() == ".ply") {
        f << "ply\nformat ascii 1.0\ncomment ou-hair-groom polylines, game units\nelement vertex " << nv << "\nproperty float x\nproperty float y\nproperty float z\n"
          << "property uchar group\nelement edge " << nv - lines.size() << "\nproperty int vertex1\nproperty int vertex2\nend_header\n";
        for (const auto& l : lines)
            for (const auto& q : l.p) f << q.x << ' ' << q.y << ' ' << q.z << ' ' << l.group << '\n';
        size_t base = 0;
        for (const auto& l : lines) {
            for (size_t k = 1; k < l.p.size(); ++k) f << base + k - 1 << ' ' << base + k << '\n';
            base += l.p.size();
        }
    } else {
        f << "# ou-hair-groom polylines, game units (+Z up, faces -Y)\n";
        for (const auto& l : lines)
            for (const auto& q : l.p) f << "v " << q.x << ' ' << q.y << ' ' << q.z << '\n';
        size_t base = 1;
        for (const auto& l : lines) {
            f << 'l';
            for (size_t k = 0; k < l.p.size(); ++k) f << ' ' << base + k;
            f << '\n';
            base += l.p.size();
        }
    }
    if (!f) throw std::runtime_error("cannot write " + out.string());
}

// ---- preview: CPU rasteriser (head mesh flat-shaded, strands as depth-tested lines) -----------------------------------
struct Image {
    int w, h;
    std::vector<uint8_t> rgb;
    std::vector<float> depth;
    Image(int W, int H) : w(W), h(H), rgb(size_t(W) * H * 3), depth(size_t(W) * H, std::numeric_limits<float>::max()) {
        for (size_t i = 0; i < rgb.size(); i += 3) rgb[i] = 40, rgb[i + 1] = 44, rgb[i + 2] = 52; // same background as lara_hair_report.py
    }
    void put(int x, int y, float z, glm::vec3 c) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        float& d = depth[size_t(y) * w + x];
        if (z >= d) return;
        d = z;
        uint8_t* p = &rgb[(size_t(y) * w + x) * 3];
        for (int i = 0; i < 3; ++i) p[i] = uint8_t(std::clamp(c[i], 0.0f, 1.0f) * 255 + 0.5f);
    }
};

void savePng(const fs::path& path, const Image& img) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(img.w * 3 + 1) * img.h);
    for (int y = 0; y < img.h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), img.rgb.begin() + std::ptrdiff_t(y) * img.w * 3, img.rgb.begin() + std::ptrdiff_t(y + 1) * img.w * 3);
    }
    std::vector<uint8_t> z(compressBound(uLong(raw.size())));
    uLongf zl = uLongf(z.size());
    if (compress2(z.data(), &zl, raw.data(), uLong(raw.size()), 6) != Z_OK) throw std::runtime_error("zlib");
    z.resize(zl);
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    auto chunk = [&](const char* type, const std::vector<uint8_t>& body) {
        for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(body.size() >> s));
        const size_t at = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), body.begin(), body.end());
        const uint32_t crc = uint32_t(crc32(0, &out[at], uInt(4 + body.size())));
        for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(crc >> s));
    };
    std::vector<uint8_t> ihdr(13, 0);
    for (int i = 0; i < 4; ++i) ihdr[i] = uint8_t(uint32_t(img.w) >> (24 - 8 * i)), ihdr[4 + i] = uint8_t(uint32_t(img.h) >> (24 - 8 * i));
    ihdr[8] = 8, ihdr[9] = 2;
    chunk("IHDR", ihdr), chunk("IDAT", z), chunk("IEND", {});
    writeFile(path, out);
}

struct View { const char* name; glm::vec3 sx, sy, sz; }; // screen x, screen y (up), towards the viewer (lara_hair_report.py VIEWS)
const View kViews[] = {{"front", {1, 0, 0}, {0, 0, 1}, {0, -1, 0}}, {"side", {0, 1, 0}, {0, 0, 1}, {1, 0, 0}},
                       {"back", {-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {"top", {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

void preview(const LaraHairSource& src, const Groom& g, const Preset* preset, const fs::path& outDir, int size) {
    const auto lines = polylines(g, preset, true);
    // Framing as lara_hair_report.py: every head / hair vertex with |x| < 40 and z > 430, +-5 units.
    std::vector<glm::vec3> frame;
    for (const LaraHairMesh* m : {&src.head, &src.cap, &src.cards, &src.tie})
        for (const auto& p : m->pos)
            if (std::abs(p.x) < 40 && p.z > 430) frame.push_back(p);
    for (const View& v : kViews) {
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (const auto& p : frame) {
            const glm::vec2 q(glm::dot(p, v.sx), glm::dot(p, v.sy));
            lo = glm::min(lo, q), hi = glm::max(hi, q);
        }
        lo -= 5.0f, hi += 5.0f;
        const float scale = float(size - 20) / std::max(hi.x - lo.x, hi.y - lo.y);
        auto proj = [&](const glm::vec3& p) { return glm::vec3(10 + (glm::dot(p, v.sx) - lo.x) * scale, float(size) - 10 - (glm::dot(p, v.sy) - lo.y) * scale, -glm::dot(p, v.sz)); };
        Image img(size, size), orig(size, size);
        Image* target = &img;
        auto tri = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, glm::vec3 col) {
            const glm::vec3 A = proj(a), B = proj(b), C = proj(c);
            const float area = (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x);
            if (std::abs(area) < 1e-6f) return;
            const int x0 = std::max(0, int(std::floor(std::min({A.x, B.x, C.x})))), x1 = std::min(size - 1, int(std::ceil(std::max({A.x, B.x, C.x}))));
            const int y0 = std::max(0, int(std::floor(std::min({A.y, B.y, C.y})))), y1 = std::min(size - 1, int(std::ceil(std::max({A.y, B.y, C.y}))));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                    const float w0 = ((B.x - px) * (C.y - py) - (B.y - py) * (C.x - px)) / area;
                    const float w1 = ((C.x - px) * (A.y - py) - (C.y - py) * (A.x - px)) / area;
                    const float w2 = 1 - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    target->put(x, y, w0 * A.z + w1 * B.z + w2 * C.z, col);
                }
        };
        // textured: colour from the card texture at the triangle's mean UV (lara_hair_report.py), cards alpha-tested at 50 %.
        auto mesh = [&](const LaraHairMesh& m, glm::vec3 base, bool textured, bool alphaTest) {
            for (const auto& t : m.tris) {
                const glm::vec3 a = m.pos[t.x], b = m.pos[t.y], c = m.pos[t.z];
                if (std::abs(a.x) > 60 || a.z < 425) continue;
                glm::vec3 col = base;
                if (textured && !src.cardTexture.empty()) {
                    const glm::vec2 uv = (m.uv[t.x] + m.uv[t.y] + m.uv[t.z]) / 3.0f;
                    const float fu = uv.x - std::floor(uv.x), fv = uv.y - std::floor(uv.y);
                    const size_t i = (size_t(fv * float(src.cardTexHeight - 1)) * src.cardTexWidth + size_t(fu * float(src.cardTexWidth - 1))) * 4;
                    if (alphaTest && src.cardTexture[i + 3] < 128) continue;
                    col = glm::vec3(src.cardTexture[i], src.cardTexture[i + 1], src.cardTexture[i + 2]) / 255.0f;
                }
                const glm::vec3 n = glm::cross(b - a, c - a);
                const float ln = glm::length(n);
                tri(a, b, c, col * (ln > 1e-9f ? 0.35f + 0.65f * std::abs(glm::dot(n / ln, v.sz)) : 0.6f));
            }
        };
        const glm::vec3 tieCol(0.38f, 0.353f, 0.314f), hairCol(49.f / 255, 34.f / 255, 23.f / 255);
        target = &orig; // the original hair mesh, same renderer and framing
        mesh(src.head, glm::vec3(150.f / 255), false, false);
        mesh(src.tie, tieCol, false, false);
        mesh(src.cap, hairCol, true, false);
        mesh(src.cards, hairCol, true, true);
        target = &img; // the game keeps the scalp cap and the tie under the strands (only the cards are hidden)
        mesh(src.head, glm::vec3(150.f / 255), false, false);
        mesh(src.tie, tieCol, false, false);
        mesh(src.cap, hairCol, true, false);
        // Strands: material colour, root darkening / tip lightening, a Kajiya-like sheen from the tangent vs. the view.
        const glm::vec3 L = glm::normalize(v.sz + v.sy * 0.6f + v.sx * 0.3f);
        for (const auto& l : lines) {
            const Material& m = g.groups[l.group].material;
            for (size_t k = 1; k < l.p.size(); ++k) {
                const float s = float(k) / float(l.p.size() - 1);
                const glm::vec3 t = glm::normalize(l.p[k] - l.p[k - 1] + glm::vec3(1e-7f));
                const float sinTL = std::sqrt(std::max(0.0f, 1 - glm::dot(t, L) * glm::dot(t, L)));
                glm::vec3 col = m.baseColorSrgb * (1 - m.rootDarken * (1 - s) * (1 - s)) * (1 + m.tipLighten * s) * (0.45f + 0.5f * sinTL);
                col += glm::vec3(0.10f, 0.08f, 0.06f) * std::pow(sinTL, 24.0f);
                const glm::vec3 A = proj(l.p[k - 1]), B = proj(l.p[k]);
                const int n = std::max(1, int(std::ceil(std::max(std::abs(B.x - A.x), std::abs(B.y - A.y)))));
                for (int i = 0; i <= n; ++i) {
                    const glm::vec3 q = glm::mix(A, B, float(i) / float(n));
                    img.put(int(q.x), int(q.y), q.z - 0.02f, col);
                }
            }
        }
        savePng(outDir / (std::string("groom_") + v.name + ".png"), img);
        savePng(outDir / (std::string("original_") + v.name + ".png"), orig);
        Image both(size * 2, size);
        for (int y = 0; y < size; ++y) {
            std::copy_n(&orig.rgb[size_t(y) * size * 3], size * 3, &both.rgb[size_t(y) * size * 6]);
            std::copy_n(&img.rgb[size_t(y) * size * 3], size * 3, &both.rgb[size_t(y) * size * 6 + size_t(size) * 3]);
        }
        savePng(outDir / (std::string("compare_") + v.name + ".png"), both);
    }
}

int usage() {
    std::fprintf(stderr, "usage:\n"
                         "  ou-hair-groom generate <gameDir> <outDir> [--outfit NAME|all] [--params FILE] [--json]\n"
                         "  ou-hair-groom validate <groom> [--bones N]\n"
                         "  ou-hair-groom stats <groom>\n"
                         "  ou-hair-groom convert <in> <out> [--lod-shuffle SEED]\n"
                         "  ou-hair-groom export <groom> <out.obj|out.ply> [--preset NAME] [--follow]\n"
                         "  ou-hair-groom preview <gameDir> <outfit> <groom> <outDir> [--preset NAME] [--size N]\n"
                         "  ou-hair-groom tfx-import <in.tfx> [in.tfxbone] <out> [--scale S] [--y-up] [--bone-names a,b,..] [--group NAME]\n"
                         "  ou-hair-groom tfx-export <groom> <groupIndex> <out.tfx> [out.tfxbone]\n");
    return 2;
}

std::string paramsText(int argc, char** argv) {
    if (const char* p = arg(argc, argv, "--params")) { const auto b = readFile(p); return {b.begin(), b.end()}; }
    return std::string(defaultLaraGroomParams());
}

} // namespace

int main(int argc, char** argv) try {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];
    if (cmd == "generate" && argc >= 4) {
        const cdc::BigfileSet bf(argv[2]);
        const fs::path out = argv[3];
        fs::create_directories(out);
        const char* which = arg(argc, argv, "--outfit");
        std::vector<std::string> outfits = which && std::strcmp(which, "all") ? std::vector<std::string>{which} : laraOutfits();
        const std::string params = paramsText(argc, argv);
        int bad = 0;
        for (const auto& o : outfits) {
            const auto t0 = std::chrono::steady_clock::now();
            const LaraHairSource src = loadLaraHairSource(bf, o);
            const Groom g = generateLaraGroom(src, params);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const auto bin = saveBinary(g);
            const Groom back = loadBinary(bin); // round-trip check
            const bool same = saveBinary(back) == bin;
            saveFile(g, (out / (o + ".ouhair")).string());
            if (flag(argc, argv, "--json")) saveFile(g, (out / (o + ".json")).string());
            std::printf("[%s] %.0f ms, %zu bytes, round-trip %s\n", o.c_str(), ms, bin.size(), same ? "ok" : "MISMATCH");
            printStats(g);
            bad += !same;
        }
        return bad ? 1 : 0;
    }
    if (cmd == "validate") {
        const Groom g = loadFile(argv[2]); // loadFile validates too; re-run with an explicit bone count
        const char* b = arg(argc, argv, "--bones");
        const auto e = validate(g, b ? uint32_t(std::stoul(b)) : 0);
        for (const auto& s : e) std::printf("error: %s\n", s.c_str());
        std::printf("%s: %s\n", argv[2], e.empty() ? "valid" : "INVALID");
        return e.empty() ? 0 : 1;
    }
    if (cmd == "stats") { printStats(loadFile(argv[2])); return 0; }
    if (cmd == "convert" && argc >= 4) {
        Groom g = loadFile(argv[2]);
        if (const char* seed = arg(argc, argv, "--lod-shuffle"))
            for (size_t i = 0; i < g.groups.size(); ++i) shuffleForLod(g.groups[i], std::stoull(seed) + i * 0x1000193ull);
        saveFile(g, argv[3]);
        printStats(g);
        return 0;
    }
    if (cmd == "export" && argc >= 4) {
        const Groom g = loadFile(argv[2]);
        exportLines(polylines(g, findPreset(g, arg(argc, argv, "--preset")), flag(argc, argv, "--follow")), argv[3]);
        return 0;
    }
    if (cmd == "preview" && argc >= 6) {
        const cdc::BigfileSet bf(argv[2]);
        const LaraHairSource src = loadLaraHairSource(bf, argv[3]);
        const Groom g = std::strcmp(argv[4], "-") ? loadFile(argv[4]) : generateLaraGroom(src, paramsText(argc, argv));
        fs::create_directories(argv[5]);
        const char* sz = arg(argc, argv, "--size");
        preview(src, g, findPreset(g, arg(argc, argv, "--preset") ? arg(argc, argv, "--preset") : g.presets.empty() ? nullptr : "high"), argv[5],
                sz ? std::stoi(sz) : 900);
        return 0;
    }
    if (cmd == "tfx-import" && argc >= 4) {
        std::vector<std::string> pos;
        for (int i = 2; i < argc; ++i) {
            if (argv[i][0] == '-' && argv[i][1] == '-') { if (std::strcmp(argv[i], "--y-up")) ++i; continue; }
            pos.push_back(argv[i]);
        }
        if (pos.size() < 2) return usage();
        const auto tfx = readFile(pos[0]);
        const auto bone = pos.size() >= 3 ? readFile(pos[1]) : std::vector<uint8_t>{};
        std::vector<std::string> names;
        if (const char* n = arg(argc, argv, "--bone-names")) {
            std::stringstream ss(n);
            for (std::string s; std::getline(ss, s, ',');) names.push_back(s);
        } else if (!bone.empty()) { // no skeleton given: number the .tfxbone's own bones in file order
            int32_t nb = 0;
            std::memcpy(&nb, bone.data(), 4);
            size_t at = 4;
            for (int32_t i = 0; i < nb && at + 8 <= bone.size(); ++i) {
                int32_t len = 0;
                std::memcpy(&len, bone.data() + at + 4, 4);
                at += 8;
                if (len <= 0 || at + size_t(len) > bone.size()) break;
                names.emplace_back(reinterpret_cast<const char*>(bone.data() + at));
                at += size_t(len);
            }
        }
        TfxImport opt;
        if (const char* s = arg(argc, argv, "--scale")) opt.scale = std::stof(s);
        opt.yUp = flag(argc, argv, "--y-up");
        Groom g;
        g.name = fs::path(pos[0]).stem().string();
        g.groups.push_back(importTfx(tfx, bone, names, opt));
        if (const char* n = arg(argc, argv, "--group")) g.groups.back().name = n;
        g.skeletonBones = uint32_t(names.size());
        saveFile(g, pos.back());
        printStats(g);
        return 0;
    }
    if (cmd == "tfx-export" && argc >= 5) {
        const Groom g = loadFile(argv[2]);
        const size_t gi = std::stoul(argv[3]);
        if (gi >= g.groups.size()) throw std::runtime_error("group index out of range");
        writeFile(argv[4], exportTfx(g.groups[gi]));
        if (argc >= 6 && argv[5][0] != '-') {
            std::vector<std::string> names;
            for (uint32_t b = 0; b < g.skeletonBones; ++b) names.push_back("bone" + std::to_string(b));
            writeFile(argv[5], exportTfxBone(g.groups[gi], names));
        }
        return 0;
    }
    return usage();
} catch (const std::exception& e) {
    std::fprintf(stderr, "ou-hair-groom: %s\n", e.what());
    return 1;
}
