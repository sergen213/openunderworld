#include "project/Package.hpp"

#include "config/Config.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace ou::project {
namespace {

using nlohmann::json;

// The project's top-level entries a package and an installed copy carry: a new project section adds its folder here.
// Dot folders (.autosave, .cache), screenshots/ (except one thumbnail) and *.tmp / *.bak never travel.
constexpr const char* kProjectEntries[] = {"project.json", "levels", "animations", "assets", "generated", "variants"};

// Hard limits of an import: a package claiming more is refused before anything is written.
constexpr size_t kMaxEntries = 20000;
constexpr uint64_t kMaxFile = 512ull << 20, kMaxTotal = 4ull << 30, kMaxManifest = 16ull << 20;

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::string hex(const unsigned char* d, size_t n) {
    static const char* h = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) s += h[d[i] >> 4], s += h[d[i] & 15];
    return s;
}

class Sha256 {
public:
    Sha256() : ctx_(EVP_MD_CTX_new()) { EVP_DigestInit_ex(ctx_, EVP_sha256(), nullptr); }
    ~Sha256() { EVP_MD_CTX_free(ctx_); }
    Sha256(const Sha256&) = delete;
    void update(const void* p, size_t n) { EVP_DigestUpdate(ctx_, p, n); }
    std::string finish() {
        unsigned char d[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        EVP_DigestFinal_ex(ctx_, d, &n);
        return hex(d, n);
    }
private:
    EVP_MD_CTX* ctx_;
};

std::string fileSha256(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    Sha256 h;
    std::array<char, 1 << 16> buf;
    while (f.read(buf.data(), buf.size()) || f.gcount()) h.update(buf.data(), size_t(f.gcount()));
    return h.finish();
}

std::string slash(const fs::path& p) { return p.generic_string(); }

// A name safe to unpack under a root: relative, '/' separated, no empty / "." / ".." / hidden component, no control
// characters, drive letters or backslashes.
bool safeName(const std::string& n) {
    if (n.empty() || n.size() > 240 || n.front() == '/' || n.back() == '/') return false;
    size_t at = 0;
    while (at <= n.size()) {
        const size_t end = std::min(n.find('/', at), n.size());
        const std::string c = n.substr(at, end - at);
        if (c.empty() || c == "." || c == ".." || c.front() == '.' || c.find_first_of("\\:") != std::string::npos) return false;
        at = end + 1;
    }
    return std::none_of(n.begin(), n.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
}

std::string readText(const fs::path& p, uint64_t cap = kMaxManifest) {
    std::error_code ec;
    if (fs::file_size(p, ec) > cap) fail(p.string() + ": too large");
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    if (!f) fail(p.string() + ": cannot read");
    return s.str();
}

bool excluded(const fs::path& rel) {
    for (const auto& c : rel)
        if (c.string().starts_with('.')) return true;
    const std::string n = rel.filename().string();
    return n.ends_with(".tmp") || n.ends_with(".bak");
}

// The project's files for a package / an installed copy, project-relative, sorted: kProjectEntries plus one thumbnail.
std::vector<std::string> projectFiles(const fs::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const char* entry : kProjectEntries) {
        const fs::path p = dir / entry;
        if (fs::is_symlink(p, ec)) continue;
        if (fs::is_regular_file(p, ec)) out.push_back(entry);
        else if (fs::is_directory(p, ec))
            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
                const fs::path rel = fs::relative(it->path(), dir);
                if (it->is_symlink(ec)) { it.disable_recursion_pending(); continue; }
                if (excluded(rel)) { if (it->is_directory(ec)) it.disable_recursion_pending(); continue; }
                if (it->is_regular_file(ec)) out.push_back(slash(rel));
            }
    }
    // the newest screenshot travels as the thumbnail
    fs::path newest;
    fs::file_time_type when{};
    for (const auto& e : fs::directory_iterator(dir / "screenshots", ec)) {
        const std::string x = e.path().extension().string();
        if (!e.is_regular_file(ec) || (x != ".png" && x != ".jpg" && x != ".jpeg" && x != ".ppm")) continue;
        if (const auto t = e.last_write_time(ec); newest.empty() || t > when) newest = e.path(), when = t;
    }
    if (!newest.empty()) out.push_back(slash(fs::relative(newest, dir)));
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

json manifestJson(const Manifest& m) {
    json files = json::array();
    for (const auto& f : m.files) files.push_back({{"path", f.path}, {"size", f.size}, {"sha256", f.sha256}});
    return {{"schema", kPackageSchema}, {"format", m.format}, {"name", m.name}, {"author", m.author}, {"description", m.description},
            {"version", m.version}, {"engineVersion", m.engineVersion}, {"editorVersion", m.editorVersion},
            {"gameFingerprint", m.gameFingerprint}, {"files", files}};
}

Manifest parseManifest(const std::string& text) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || j.value("schema", "") != kPackageSchema) fail("not an OpenUnderworld project package (no " + std::string(kPackageSchema) + " manifest)");
    Manifest m;
    m.format = j.value("format", 0);
    if (m.format > kPackageFormat) fail("this package is format " + std::to_string(m.format) + ", made by a newer version (this one reads up to " + std::to_string(kPackageFormat) + ")");
    if (m.format < 1) fail("the package manifest has no valid format version");
    const auto str = [&](const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); };
    m.name = str("name"), m.author = str("author"), m.description = str("description"), m.version = str("version");
    m.engineVersion = str("engineVersion"), m.editorVersion = str("editorVersion"), m.gameFingerprint = str("gameFingerprint");
    if (!j.contains("files") || !j["files"].is_array()) fail("the package manifest lists no files");
    std::set<std::string> seen;
    uint64_t total = 0;
    for (const auto& f : j["files"]) {
        FileEntry e;
        if (!f.is_object() || !f.value("path", json()).is_string() || !f.value("size", json()).is_number_unsigned() || !f.value("sha256", json()).is_string())
            fail("a file entry of the manifest is malformed");
        e.path = f["path"], e.size = f["size"], e.sha256 = f["sha256"];
        if (!safeName(e.path)) fail("unsafe file name in the package: " + e.path);
        if (e.sha256.size() != 64 || e.sha256.find_first_not_of("0123456789abcdef") != std::string::npos) fail(e.path + ": malformed sha256");
        if (!seen.insert(e.path).second) fail("duplicate file in the package: " + e.path);
        if (e.size > kMaxFile) fail(e.path + ": larger than " + std::to_string(kMaxFile >> 20) + " MiB");
        if ((total += e.size) > kMaxTotal) fail("the package unpacks to more than " + std::to_string(kMaxTotal >> 30) + " GiB");
        m.files.push_back(std::move(e));
    }
    if (m.files.size() > kMaxEntries) fail("too many files in the package");
    if (!seen.contains("project.json")) fail("the package has no project.json");
    return m;
}

// ---- ZIP (stored / deflate; no ZIP64, encryption or multi-disk) ----

void put16(std::string& s, uint32_t v) { s += char(v & 255), s += char(v >> 8 & 255); }
void put32(std::string& s, uint32_t v) { put16(s, v & 0xFFFF), put16(s, v >> 16); }
uint32_t get16(const unsigned char* p) { return p[0] | p[1] << 8; }
uint32_t get32(const unsigned char* p) { return get16(p) | get16(p + 2) << 16; }

struct ZipEntry {
    std::string name;
    uint32_t method = 0, crc = 0, csize = 0, usize = 0, offset = 0, attr = 0, madeBy = 0, flags = 0;
};

class ZipWriter {
public:
    explicit ZipWriter(const fs::path& file) : out_(file, std::ios::binary | std::ios::trunc) {
        if (!out_) fail(file.string() + ": cannot write");
    }
    void add(const std::string& name, const std::string& bytes) {
        if (bytes.size() >= 0xFFFFFFFFull || pos_ >= 0xF0000000ull) fail("the package is too large for the ZIP format used (4 GiB)");
        ZipEntry e;
        e.name = name, e.usize = uint32_t(bytes.size()), e.crc = uint32_t(::crc32(0, reinterpret_cast<const Bytef*>(bytes.data()), uInt(bytes.size())));
        std::string packed;
        if (!bytes.empty()) {
            z_stream z{};
            if (deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) fail("zlib: deflateInit2");
            packed.resize(deflateBound(&z, uLong(bytes.size())));
            z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data())), z.avail_in = uInt(bytes.size());
            z.next_out = reinterpret_cast<Bytef*>(packed.data()), z.avail_out = uInt(packed.size());
            const int rc = deflate(&z, Z_FINISH);
            packed.resize(z.total_out);
            deflateEnd(&z);
            if (rc != Z_STREAM_END) fail("zlib: deflate");
        }
        const bool stored = packed.size() >= bytes.size();
        const std::string& data = stored ? bytes : packed;
        e.method = stored ? 0 : 8, e.csize = uint32_t(data.size()), e.offset = uint32_t(pos_);
        std::string h;
        put32(h, 0x04034b50), put16(h, 20), put16(h, 0x0800), put16(h, e.method), put16(h, 0), put16(h, 0x21); // 1980-01-01 00:00: reproducible
        put32(h, e.crc), put32(h, e.csize), put32(h, e.usize), put16(h, uint32_t(name.size())), put16(h, 0);
        write(h), write(name), write(data);
        entries_.push_back(std::move(e));
    }
    void finish() {
        const uint64_t cd = pos_;
        for (const auto& e : entries_) {
            std::string h;
            put32(h, 0x02014b50), put16(h, 20), put16(h, 20), put16(h, 0x0800), put16(h, e.method), put16(h, 0), put16(h, 0x21);
            put32(h, e.crc), put32(h, e.csize), put32(h, e.usize), put16(h, uint32_t(e.name.size())), put16(h, 0), put16(h, 0);
            put16(h, 0), put16(h, 0), put32(h, 0), put32(h, e.offset);
            write(h), write(e.name);
        }
        std::string end;
        put32(end, 0x06054b50), put16(end, 0), put16(end, 0), put16(end, uint32_t(entries_.size())), put16(end, uint32_t(entries_.size()));
        put32(end, uint32_t(pos_ - cd)), put32(end, uint32_t(cd)), put16(end, 0);
        write(end);
        out_.flush();
        if (!out_) fail("cannot write the package (disk full?)");
    }
private:
    void write(const std::string& s) { out_.write(s.data(), std::streamsize(s.size())), pos_ += s.size(); }
    std::ofstream out_;
    uint64_t pos_ = 0;
    std::vector<ZipEntry> entries_;
};

class ZipReader {
public:
    explicit ZipReader(const fs::path& file) : path_(file), in_(file, std::ios::binary) {
        if (!in_) fail(file.string() + ": cannot read");
        in_.seekg(0, std::ios::end);
        size_ = uint64_t(in_.tellg());
        if (size_ < 22) fail("not a ZIP file (too short)");
        const uint64_t tail = std::min<uint64_t>(size_, 22 + 65535);
        std::string buf(tail, '\0');
        in_.seekg(std::streamoff(size_ - tail)), in_.read(buf.data(), std::streamsize(tail));
        size_t at = std::string::npos;
        for (size_t i = buf.size() - 22 + 1; i-- > 0;)
            if (get32(reinterpret_cast<const unsigned char*>(buf.data()) + i) == 0x06054b50) { at = i; break; }
        if (at == std::string::npos) fail("not a ZIP file (no end record)");
        const auto* e = reinterpret_cast<const unsigned char*>(buf.data()) + at;
        const uint32_t n = get16(e + 10), cdSize = get32(e + 12), cdAt = get32(e + 16);
        if (get16(e + 4) || get16(e + 6) || n != get16(e + 8)) fail("multi-disk ZIP files are not supported");
        if (n == 0xFFFF || cdSize == 0xFFFFFFFFu || cdAt == 0xFFFFFFFFu) fail("ZIP64 packages are not supported");
        if (n > kMaxEntries + 1) fail("too many entries in the package");
        if (uint64_t(cdAt) + cdSize > size_) fail("the package's directory is outside the file (truncated?)");
        std::string cd(cdSize, '\0');
        in_.seekg(cdAt), in_.read(cd.data(), std::streamsize(cdSize));
        if (!in_) fail("cannot read the package's directory");
        const auto* p = reinterpret_cast<const unsigned char*>(cd.data());
        size_t pos = 0;
        for (uint32_t i = 0; i < n; ++i) {
            if (pos + 46 > cd.size() || get32(p + pos) != 0x02014b50) fail("the package's directory is malformed");
            ZipEntry z;
            z.madeBy = get16(p + pos + 4), z.flags = get16(p + pos + 8), z.method = get16(p + pos + 10), z.crc = get32(p + pos + 16);
            z.csize = get32(p + pos + 20), z.usize = get32(p + pos + 24), z.attr = get32(p + pos + 38), z.offset = get32(p + pos + 42);
            const size_t nl = get16(p + pos + 28), xl = get16(p + pos + 30), cl = get16(p + pos + 32);
            if (pos + 46 + nl + xl + cl > cd.size()) fail("the package's directory is malformed");
            z.name.assign(cd, pos + 46, nl);
            pos += 46 + nl + xl + cl;
            entries_.push_back(std::move(z));
        }
    }
    const std::vector<ZipEntry>& entries() const { return entries_; }
    // Streams the entry's inflated bytes to `sink`; throws when more than `usize` come out, when the CRC or size differ.
    void stream(const ZipEntry& e, const std::function<void(const char*, size_t)>& sink) {
        unsigned char lh[30];
        in_.clear(), in_.seekg(e.offset);
        if (uint64_t(e.offset) + 30 > size_ || !in_.read(reinterpret_cast<char*>(lh), 30) || get32(lh) != 0x04034b50) fail(e.name + ": bad local header");
        const uint64_t data = uint64_t(e.offset) + 30 + get16(lh + 26) + get16(lh + 28);
        if (data + e.csize > size_) fail(e.name + ": data outside the file (truncated?)");
        in_.seekg(std::streamoff(data));
        uint32_t crc = uint32_t(::crc32(0, nullptr, 0));
        uint64_t made = 0, left = e.csize;
        std::array<char, 1 << 16> in, out;
        z_stream z{};
        const bool inflating = e.method == 8;
        if (inflating && inflateInit2(&z, -15) != Z_OK) fail("zlib: inflateInit2");
        const auto emit = [&](const char* p, size_t n) {
            made += n;
            if (made > e.usize) fail(e.name + ": inflates to more than its declared size");
            crc = uint32_t(::crc32(crc, reinterpret_cast<const Bytef*>(p), uInt(n)));
            sink(p, n);
        };
        try {
            bool ended = !inflating;
            while (left || (inflating && !ended)) {
                const size_t got = left ? size_t(std::min<uint64_t>(left, in.size())) : 0;
                if (got && !in_.read(in.data(), std::streamsize(got))) fail(e.name + ": read error");
                left -= got;
                if (!inflating) { emit(in.data(), got); continue; }
                z.next_in = reinterpret_cast<Bytef*>(in.data()), z.avail_in = uInt(got);
                do {
                    z.next_out = reinterpret_cast<Bytef*>(out.data()), z.avail_out = uInt(out.size());
                    const int rc = inflate(&z, Z_NO_FLUSH);
                    if (rc != Z_OK && rc != Z_STREAM_END) fail(e.name + ": corrupt compressed data");
                    emit(out.data(), out.size() - z.avail_out);
                    if (rc == Z_STREAM_END) { ended = true; break; }
                    if (rc == Z_OK && z.avail_in == 0 && z.avail_out != 0) break;
                } while (true);
                if (!got && !ended) fail(e.name + ": compressed data ends early");
            }
        } catch (...) {
            if (inflating) inflateEnd(&z);
            throw;
        }
        if (inflating) inflateEnd(&z);
        if (made != e.usize) fail(e.name + ": size differs from its header");
        if (crc != e.crc) fail(e.name + ": CRC mismatch");
    }
private:
    fs::path path_;
    std::ifstream in_;
    uint64_t size_ = 0;
    std::vector<ZipEntry> entries_;
};

constexpr const char* kManifestName = "ou-package.json";

// The package's regular entries by name after every structural check; the manifest read and compared with them.
struct Opened {
    Manifest manifest;
    std::map<std::string, ZipEntry> files;
};

Opened open(ZipReader& zip) {
    Opened o;
    std::set<std::string> names;
    const ZipEntry* manifest = nullptr;
    for (const auto& e : zip.entries()) {
        if (e.name.ends_with('/')) { // a directory: only its name is checked
            if (!safeName(e.name.substr(0, e.name.size() - 1))) fail("unsafe entry name in the package: " + e.name);
            continue;
        }
        const uint32_t mode = e.attr >> 16;
        if (e.madeBy >> 8 == 3 && mode && (mode & 0170000) != 0100000) fail(e.name + ": not a regular file (link or device entries are refused)");
        if (e.flags & 1) fail(e.name + ": encrypted entries are not supported");
        if (e.method != 0 && e.method != 8) fail(e.name + ": unsupported compression method " + std::to_string(e.method));
        if (e.method == 0 && e.csize != e.usize) fail(e.name + ": stored entry with differing sizes");
        if (e.name != kManifestName && !safeName(e.name)) fail("unsafe entry name in the package: " + e.name);
        if (!names.insert(e.name).second) fail("duplicate entry in the package: " + e.name);
        if (e.name == kManifestName) manifest = &e;
        else o.files[e.name] = e;
    }
    if (!manifest) fail("not an OpenUnderworld project package (no " + std::string(kManifestName) + ")");
    if (manifest->usize > kMaxManifest) fail("the package manifest is too large");
    std::string text;
    zip.stream(*manifest, [&](const char* p, size_t n) { text.append(p, n); });
    o.manifest = parseManifest(text);
    std::set<std::string> listed;
    for (const auto& f : o.manifest.files) {
        const auto it = o.files.find(f.path);
        if (it == o.files.end()) fail("the package lacks " + f.path);
        if (it->second.usize != f.size) fail(f.path + ": size differs from the manifest");
        listed.insert(f.path);
    }
    for (const auto& [name, e] : o.files)
        if (!listed.contains(name)) fail("the package holds a file its manifest does not list: " + name);
    return o;
}

bool inside(fs::path p, fs::path root) {
    std::error_code ec;
    p = fs::weakly_canonical(p, ec), root = fs::weakly_canonical(root, ec);
    auto r = p.lexically_relative(root);
    return !r.empty() && *r.begin() != "..";
}

std::string safeFolder(std::string name) {
    for (char& c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == ' ')) c = '_';
    while (!name.empty() && (name.front() == '.' || name.front() == ' ')) name.erase(0, 1);
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
    return name.empty() ? "project" : name.substr(0, 60);
}

fs::path freeFolder(const std::string& name) {
    const fs::path base = projectsDir();
    const std::string s = safeFolder(name);
    fs::path p = base / s;
    for (int n = 2; fs::exists(p); ++n) p = base / (s + "-" + std::to_string(n));
    return p;
}

std::string now() {
    const std::time_t t = std::time(nullptr);
    char s[32];
    std::strftime(s, sizeof s, "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&t));
    return s;
}

void writeFileAtomic(const fs::path& p, const std::string& text) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << text;
        if (!f.flush()) fail(tmp.string() + ": cannot write");
    }
    fs::rename(tmp, p);
}

void writeInstallJson(const fs::path& dir, const std::string& source, const std::string& fingerprint) {
    writeFileAtomic(dir / "install.json", json{{"schema", "ou-installed-project"}, {"source", source}, {"installedAt", now()},
                                                {"gameFingerprint", fingerprint}}.dump(2) + "\n");
}

} // namespace

fs::path projectsDir() { return config::dataHome() / "openunderworld" / "projects"; }

std::string gameFingerprint(const fs::path& gameDir) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(gameDir, ec)) {
        std::string n = e.path().filename().string();
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (n == "tru.exe") return fileSha256(e.path());
    }
    return "";
}

Info readInfo(const fs::path& dir) {
    Info i;
    i.dir = dir, i.id = dir.filename().string();
    json pj = json::parse(fs::exists(dir / "project.json") ? readText(dir / "project.json") : std::string("null"), nullptr, false);
    if (!pj.is_object() || pj.value("schema", "") != "ou-editor-project") {
        i.problem = "no valid project.json";
        return i;
    }
    const auto str = [&](const json& j, const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); };
    i.name = str(pj, "name"), i.author = str(pj, "author"), i.description = str(pj, "description");
    if (pj.contains("settings") && pj["settings"].is_object()) i.version = str(pj["settings"], "version");
    if (i.name.empty()) i.name = i.id;
    std::error_code ec;
    for (const auto& f : projectFiles(dir)) {
        i.bytes += fs::file_size(dir / f, ec);
        if (f.starts_with("screenshots/")) i.thumbnail = dir / f;
    }
    if (fs::exists(dir / "install.json")) {
        const json ij = json::parse(readText(dir / "install.json"), nullptr, false);
        if (ij.is_object()) i.gameFingerprint = str(ij, "gameFingerprint"), i.source = str(ij, "source");
    }
    return i;
}

std::vector<Info> installed() {
    std::vector<Info> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(projectsDir(), ec))
        if (e.is_directory(ec) && !e.path().filename().string().starts_with('.')) out.push_back(readInfo(e.path()));
    std::ranges::sort(out, [](const Info& a, const Info& b) { return a.name != b.name ? a.name < b.name : a.id < b.id; });
    return out;
}

std::optional<Info> installedById(const std::string& id) {
    if (!safeName(id) || id.find('/') != std::string::npos) return std::nullopt;
    const fs::path d = projectsDir() / id;
    std::error_code ec;
    if (!fs::is_directory(d, ec)) return std::nullopt;
    return readInfo(d);
}

std::optional<fs::path> activeDir(const std::string& id) {
    const auto i = installedById(id);
    if (!i || !i->problem.empty()) return std::nullopt;
    return i->dir;
}

std::string destinationProblem(const fs::path& dir, const fs::path& gameDir) {
    if (dir.empty() || !dir.is_absolute()) return "the folder must be an absolute path";
    std::error_code ec;
    if (fs::exists(dir, ec) || fs::is_symlink(dir, ec)) return "the folder already exists";
    if (!gameDir.empty() && (inside(dir, gameDir) || inside(gameDir, dir) || fs::weakly_canonical(dir, ec) == fs::weakly_canonical(gameDir, ec)))
        return "the folder is the game directory or lies inside it (the game's files are never written)";
    return "";
}

Manifest exportPackage(const fs::path& projectDir, const fs::path& file, const fs::path& gameDir, const std::string& engineVersion,
                       const std::string& editorVersion) {
    const Info info = readInfo(projectDir);
    if (!info.problem.empty()) fail(projectDir.string() + ": " + info.problem);
    Manifest m;
    m.name = info.name, m.author = info.author, m.description = info.description, m.version = info.version;
    m.engineVersion = engineVersion, m.editorVersion = editorVersion, m.gameFingerprint = gameDir.empty() ? "" : gameFingerprint(gameDir);
    std::vector<std::pair<std::string, std::string>> bytes;
    uint64_t total = 0;
    for (const auto& f : projectFiles(projectDir)) {
        std::string data = readText(projectDir / f, kMaxFile);
        Sha256 h;
        h.update(data.data(), data.size());
        m.files.push_back({f, data.size(), h.finish()});
        if ((total += data.size()) > kMaxTotal) fail("the project is larger than a package may be");
        bytes.emplace_back(f, std::move(data));
    }
    fs::path tmp = file;
    tmp += ".tmp";
    try {
        ZipWriter zip(tmp);
        zip.add(kManifestName, manifestJson(m).dump(2) + "\n");
        for (const auto& [name, data] : bytes) zip.add(name, data);
        zip.finish();
        // read it back: structure, every size and every hash, before it replaces anything
        ZipReader back(tmp);
        const Opened o = open(back);
        for (const auto& f : o.manifest.files) {
            Sha256 h;
            back.stream(o.files.at(f.path), [&](const char* p, size_t n) { h.update(p, n); });
            if (h.finish() != f.sha256) fail(f.path + ": read back differently");
        }
    } catch (...) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw;
    }
    std::error_code ec;
    if (fs::exists(file, ec)) fs::copy_file(file, fs::path(file.string() + ".bak"), fs::copy_options::overwrite_existing, ec);
    fs::rename(tmp, file);
    return m;
}

Manifest inspectPackage(const fs::path& file) {
    ZipReader zip(file);
    return open(zip).manifest;
}

Imported importPackage(const fs::path& file, const fs::path& dest, const fs::path& gameDir) {
    if (const auto why = destinationProblem(dest, gameDir); !why.empty()) fail(dest.string() + ": " + why);
    ZipReader zip(file);
    Opened o = open(zip);
    Imported r;
    r.dir = dest, r.manifest = o.manifest;
    // project.json must be an editor project of a version this build understands
    {
        std::string pj;
        zip.stream(o.files.at("project.json"), [&](const char* p, size_t n) { pj.append(p, n); });
        const json j = json::parse(pj, nullptr, false);
        if (!j.is_object() || j.value("schema", "") != "ou-editor-project") fail("project.json is not an OpenUnderworld Editor project");
    }
    if (!o.manifest.gameFingerprint.empty()) {
        const std::string mine = gameDir.empty() ? "" : gameFingerprint(gameDir);
        if (!mine.empty() && mine != o.manifest.gameFingerprint)
            r.warnings.push_back("this package was made for a different copy of the game data (tru.exe " + o.manifest.gameFingerprint.substr(0, 12) +
                                 "..., yours " + mine.substr(0, 12) + "...): levels may not match");
    }
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    const fs::path part = dest.parent_path() / ("." + dest.filename().string() + ".partial");
    fs::remove_all(part, ec);
    try {
        fs::create_directories(part);
        for (const auto& f : o.manifest.files) {
            const fs::path to = part / f.path;
            if (!inside(to, part)) fail(f.path + ": would be written outside the project folder");
            fs::create_directories(to.parent_path());
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            if (!out) fail(to.string() + ": cannot write");
            Sha256 h;
            uint64_t n = 0;
            zip.stream(o.files.at(f.path), [&](const char* p, size_t len) { h.update(p, len), out.write(p, std::streamsize(len)), n += len; });
            out.flush();
            if (!out) fail(to.string() + ": cannot write (disk full?)");
            if (n != f.size || h.finish() != f.sha256) fail(f.path + ": does not match the manifest's hash");
        }
        fs::rename(part, dest);
    } catch (...) {
        fs::remove_all(part, ec);
        throw;
    }
    return r;
}

Imported installPackage(const fs::path& file, const fs::path& gameDir) {
    const Manifest m = inspectPackage(file);
    fs::create_directories(projectsDir());
    Imported r = importPackage(file, freeFolder(m.name), gameDir);
    writeInstallJson(r.dir, fs::absolute(file).string(), m.gameFingerprint);
    return r;
}

std::optional<Info> installedFrom(const fs::path& projectDir) {
    const std::string src = fs::absolute(projectDir).lexically_normal().string();
    for (auto& i : installed())
        if (i.problem.empty() && i.source == src) return i;
    return std::nullopt;
}

Info installProject(const fs::path& projectDir, const fs::path& gameDir, bool* updated) {
    const Info src = readInfo(projectDir);
    if (!src.problem.empty()) fail(projectDir.string() + ": " + src.problem);
    const auto existing = installedFrom(projectDir);
    if (updated) *updated = existing.has_value();
    const fs::path dest = existing ? existing->dir : freeFolder(src.name);
    if (!gameDir.empty() && inside(dest, gameDir)) fail("the installed list lies inside the game directory");
    fs::create_directories(dest.parent_path());
    const fs::path part = dest.parent_path() / ("." + dest.filename().string() + ".partial"), old = dest.parent_path() / ("." + dest.filename().string() + ".old");
    std::error_code ec;
    fs::remove_all(part, ec), fs::remove_all(old, ec);
    try {
        for (const auto& f : projectFiles(projectDir)) {
            fs::create_directories((part / f).parent_path());
            fs::copy_file(projectDir / f, part / f);
        }
        writeInstallJson(part, fs::absolute(projectDir).lexically_normal().string(), gameDir.empty() ? "" : gameFingerprint(gameDir));
        if (existing) fs::rename(dest, old);
        fs::rename(part, dest);
    } catch (...) {
        fs::remove_all(part, ec);
        if (existing && fs::exists(old) && !fs::exists(dest)) fs::rename(old, dest);
        throw;
    }
    fs::remove_all(old, ec);
    return readInfo(dest);
}

void removeInstalled(const std::string& id) {
    if (!installedById(id)) fail("no installed project " + id);
    fs::remove_all(projectsDir() / id);
}

} // namespace ou::project
