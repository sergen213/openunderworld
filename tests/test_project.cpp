// Project packages: round trip, the refusals of a hostile package, installed copies (src/project/Package.hpp).
#include "project/Package.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <zlib.h>

#include <cstdlib>
#include <fstream>

namespace fs = std::filesystem;
using namespace ou::project;

namespace {

struct Raw {
    std::string name, data;
    bool deflate = false;
    long usize = -1; // header's claimed size (-1 = the real one)
    unsigned madeBy = 0, mode = 0;
    std::string tamper; // the manifest hashes this instead of data
};

void le(std::string& s, uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) s += char(v >> 8 * i & 255); }

// A ZIP built by hand so the tests can lie in the headers like a hostile package would.
void zipFile(const fs::path& path, const std::vector<Raw>& entries) {
    std::string out, cd;
    for (const auto& e : entries) {
        std::string body = e.data;
        if (e.deflate) {
            z_stream z{};
            deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
            body.assign(deflateBound(&z, uLong(e.data.size())), '\0');
            z.next_in = (Bytef*)e.data.data(), z.avail_in = uInt(e.data.size()), z.next_out = (Bytef*)body.data(), z.avail_out = uInt(body.size());
            deflate(&z, Z_FINISH);
            body.resize(z.total_out);
            deflateEnd(&z);
        }
        const uint32_t crc = uint32_t(crc32(0, (const Bytef*)e.data.data(), uInt(e.data.size())));
        const uint32_t us = e.usize < 0 ? uint32_t(e.data.size()) : uint32_t(e.usize), off = uint32_t(out.size());
        std::string h;
        le(h, 0x04034b50, 4), le(h, 20, 2), le(h, 0, 2), le(h, e.deflate ? 8 : 0, 2), le(h, 0, 4), le(h, crc, 4), le(h, uint32_t(body.size()), 4);
        le(h, us, 4), le(h, uint32_t(e.name.size()), 2), le(h, 0, 2);
        out += h + e.name + body;
        le(cd, 0x02014b50, 4), le(cd, 20 | e.madeBy << 8, 2), le(cd, 20, 2), le(cd, 0, 2), le(cd, e.deflate ? 8 : 0, 2), le(cd, 0, 4);
        le(cd, crc, 4), le(cd, uint32_t(body.size()), 4), le(cd, us, 4), le(cd, uint32_t(e.name.size()), 2), le(cd, 0, 6);
        le(cd, 0, 2), le(cd, e.mode << 16, 4), le(cd, off, 4);
        cd += e.name;
    }
    std::string end;
    le(end, 0x06054b50, 4), le(end, 0, 4), le(end, uint32_t(entries.size()), 2), le(end, uint32_t(entries.size()), 2);
    le(end, uint32_t(cd.size()), 4), le(end, uint32_t(out.size()), 4), le(end, 0, 2);
    std::ofstream(path, std::ios::binary) << out << cd << end;
}

std::string sha(const std::string& d) {
    unsigned char h[32];
    unsigned n = 32;
    EVP_Digest(d.data(), d.size(), h, &n, EVP_sha256(), nullptr);
    std::string o;
    for (unsigned char c : h) o += "0123456789abcdef"[c >> 4], o += "0123456789abcdef"[c & 15];
    return o;
}

std::string manifestFor(const std::vector<Raw>& files, int format = 1) {
    nlohmann::json f = nlohmann::json::array();
    for (const auto& e : files) {
        f.push_back({{"path", e.name}, {"size", e.usize < 0 ? e.data.size() : size_t(e.usize)}, {"sha256", sha(e.tamper.empty() ? e.data : e.tamper)}});
    }
    return nlohmann::json{{"schema", kPackageSchema}, {"format", format}, {"name", "X"}, {"files", f}}.dump();
}

const std::string kProjectJson = R"({"schema":"ou-editor-project","name":"Demo","author":"Me","description":"d"})";

class ProjectTest : public ::testing::Test {
protected:
    void SetUp() override {
        root = fs::temp_directory_path() / ("ou-project-test-" + std::to_string(::getpid()) + "-" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root);
        fs::create_directories(root / "game");
        setenv("XDG_DATA_HOME", (root / "data").c_str(), 1);
        std::ofstream(root / "game" / "tru.exe") << "exe-A";
        auto p = root / "proj";
        fs::create_directories(p / "levels"), fs::create_directories(p / ".cache"), fs::create_directories(p / "screenshots");
        std::ofstream(p / "project.json") << kProjectJson;
        std::ofstream(p / "levels" / "u.json") << "{\"a\":1}";
        std::ofstream(p / "levels" / "u.json.bak") << "old";
        std::ofstream(p / ".cache" / "junk") << "junk";
        std::ofstream(p / "screenshots" / "a.png") << "png";
    }
    void TearDown() override { fs::remove_all(root); }
    fs::path root, game() const { return root / "game"; }
};

} // namespace

TEST_F(ProjectTest, ExportImportRoundTripSkipsCachesAndKeepsBytes) {
    const auto m = exportPackage(root / "proj", root / "a.ouproject", game(), "e", "ed");
    std::vector<std::string> names;
    for (const auto& f : m.files) names.push_back(f.path);
    EXPECT_EQ(names, (std::vector<std::string>{"levels/u.json", "project.json", "screenshots/a.png"}));
    EXPECT_EQ(inspectPackage(root / "a.ouproject").name, "Demo");
    const auto r = importPackage(root / "a.ouproject", root / "out" / "p", game());
    EXPECT_TRUE(r.warnings.empty());
    std::string got;
    std::getline(std::ifstream(root / "out" / "p" / "levels" / "u.json"), got);
    EXPECT_EQ(got, "{\"a\":1}");
    EXPECT_FALSE(fs::exists(root / "out" / "p" / ".cache"));
    EXPECT_FALSE(fs::exists(root / "out" / ".p.partial"));
}

TEST_F(ProjectTest, OtherGameDataWarnsButImports) {
    exportPackage(root / "proj", root / "a.ouproject", game(), "e", "ed");
    fs::create_directories(root / "game2");
    std::ofstream(root / "game2" / "tru.exe") << "exe-B";
    const auto r = importPackage(root / "a.ouproject", root / "out", root / "game2");
    ASSERT_EQ(r.warnings.size(), 1u);
    EXPECT_NE(r.warnings[0].find("different copy of the game data"), std::string::npos);
}

TEST_F(ProjectTest, RefusesDestinationInsideTheGameFolder) {
    exportPackage(root / "proj", root / "a.ouproject", game(), "e", "ed");
    EXPECT_THROW(importPackage(root / "a.ouproject", game() / "mods" / "p", game()), std::runtime_error);
    EXPECT_FALSE(fs::exists(game() / "mods"));
    EXPECT_THROW(importPackage(root / "a.ouproject", root / "proj", game()), std::runtime_error); // exists
}

TEST_F(ProjectTest, HostilePackagesAreRefusedAndLeaveNothing) {
    const Raw pj{"project.json", kProjectJson};
    const auto refuse = [&](std::vector<Raw> files, const std::string& why, std::vector<Raw> extra = {}) {
        std::vector<Raw> all{{"ou-package.json", manifestFor(files)}};
        all.insert(all.end(), files.begin(), files.end()), all.insert(all.end(), extra.begin(), extra.end());
        zipFile(root / "bad.ouproject", all);
        try {
            importPackage(root / "bad.ouproject", root / "out", game());
            ADD_FAILURE() << "accepted: " << why;
        } catch (const std::runtime_error&) {
        }
        EXPECT_FALSE(fs::exists(root / "out")) << why;
        EXPECT_FALSE(fs::exists(root / ".out.partial")) << why;
        EXPECT_FALSE(fs::exists(root / "evil.txt")) << why;
    };
    refuse({pj, {"../evil.txt", "x"}}, "zip-slip");
    refuse({pj, {"/etc/evil.txt", "x"}}, "absolute");
    refuse({pj, {"levels\\..\\x", "x"}}, "backslash");
    refuse({pj, {".cache/x", "x"}}, "hidden");
    Raw link{"levels/l", "../../etc/passwd"};
    link.madeBy = 3, link.mode = 0120777;
    refuse({pj, link}, "symlink");
    refuse({pj}, "unlisted file", {{"extra.json", "x"}});
    refuse({pj, {"levels/a", "x"}}, "duplicate", {{"levels/a", "y"}});
    Raw bomb{"levels/bomb", std::string(4 << 20, '\0'), true, 10};
    refuse({pj, bomb}, "inflates past its declared size");
    Raw tampered{"levels/t", "yy"};
    tampered.tamper = "xx";
    refuse({pj, tampered}, "content differs from its hash");
}

TEST_F(ProjectTest, NewerFormatAndForeignZipAreRefused) {
    zipFile(root / "n.ouproject", {{"ou-package.json", manifestFor({{"project.json", kProjectJson}}, 2)}, {"project.json", kProjectJson}});
    EXPECT_THROW(inspectPackage(root / "n.ouproject"), std::runtime_error);
    zipFile(root / "f.zip", {{"readme.txt", "hi"}});
    EXPECT_THROW(inspectPackage(root / "f.zip"), std::runtime_error);
    std::ofstream(root / "t.ouproject") << "not a zip at all, really not";
    EXPECT_THROW(inspectPackage(root / "t.ouproject"), std::runtime_error);
}

TEST_F(ProjectTest, InstallUpdatesTheSameCopyAndRemoveDeletesIt) {
    bool updated = true;
    const auto a = installProject(root / "proj", game(), &updated);
    EXPECT_FALSE(updated);
    EXPECT_EQ(a.name, "Demo");
    EXPECT_TRUE(a.dir.string().starts_with((root / "data").string()));
    std::ofstream(root / "proj" / "levels" / "u.json") << "{\"a\":2}";
    const auto b = installProject(root / "proj", game(), &updated);
    EXPECT_TRUE(updated);
    EXPECT_EQ(b.id, a.id);
    EXPECT_EQ(installed().size(), 1u);
    EXPECT_EQ(installedFrom(root / "proj")->id, a.id);
    EXPECT_FALSE(b.thumbnail.empty());
    ASSERT_TRUE(activeDir(a.id));
    removeInstalled(a.id);
    EXPECT_TRUE(installed().empty());
    EXPECT_FALSE(activeDir(a.id));
    EXPECT_FALSE(activeDir("../data")); // never leaves the installed list
}

TEST_F(ProjectTest, InstallPackageGivesEachImportItsOwnFolder) {
    exportPackage(root / "proj", root / "a.ouproject", game(), "e", "ed");
    const auto a = installPackage(root / "a.ouproject", game()), b = installPackage(root / "a.ouproject", game());
    EXPECT_NE(a.dir, b.dir);
    EXPECT_EQ(installed().size(), 2u);
}
