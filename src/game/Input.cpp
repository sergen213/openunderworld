// Device mapping (SDL3) and scripted input replays.
#include "game/Game.hpp"
#include "game/ObjData.hpp"
#include "locale/Locale.hpp"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <cstring>

namespace ou::game {

namespace {
float deadzone(float v) { return std::abs(v) < 0.15f ? 0.0f : (v - std::copysign(0.15f, v)) / 0.85f; }
constexpr float kPadLookRate = 2.5f; // rad/s at full deflection
int stick(const std::string& s) { return s == "left" ? 0 : s == "right" ? 1 : -1; }
// A stick (0 left, 1 right) with its dead zone, y up; zero for none / no pad.
vec2 stickAxes(const platform::DeviceState& d, int s) {
    if (s < 0 || !d.pad) return vec2(0);
    const auto x = s ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX, y = s ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY;
    return {deadzone(d.padAxes[x] / 32767.0f), -deadzone(d.padAxes[y] / 32767.0f)};
}
} // namespace

Controls::Controls(const config::InputConfig& c)
    : mouseScale(c.mouseSensitivity), invertY(c.invertY), invertX(c.invertX), moveStick(stick(c.moveStick)), lookStick(stick(c.lookStick)) {
    for (const auto& action : config::bindableActions()) {
        auto& refs = actions.emplace_back();
        if (const auto it = c.bindings.find(action); it != c.bindings.end())
            for (const auto& name : it->second) {
                const auto r = platform::parseInput(name);
                if (!r) throw std::runtime_error("control '" + action + "': unknown input '" + name + "'");
                refs.push_back(*r);
            }
    }
}

int Controls::menuNav(const platform::InputRef& r) const {
    for (int n = 0; n < 8; ++n)
        if (bound(Action(MenuUp + n), r)) return n;
    return -1;
}

Actions readDevices(const Controls& c, const platform::DeviceState& d) {
    using A = Controls::Action;
    const auto on = [&](A action) {
        return std::ranges::any_of(c.actions[action], [&](const platform::InputRef& r) { return platform::pressed(r, d); });
    };
    Actions a;
    a.move = vec2(float(on(A::Right) - on(A::Left)), float(on(A::Forward) - on(A::Back))) + stickAxes(d, c.moveStick);
    if (glm::length(a.move) > 1) a.move = glm::normalize(a.move);
    const vec2 look = stickAxes(d, c.lookStick); // right / up turn the camera right / up
    a.look = vec2(c.invertX ? look.x : -look.x, c.invertY ? -look.y : look.y) * kPadLookRate;
    a.walk = on(A::Walk), a.sprint = on(A::Sprint), a.jump = on(A::Jump), a.drop = on(A::Drop), a.interact = on(A::Interact);
    a.draw = on(A::Draw), a.fire = on(A::Fire), a.aim = on(A::Aim), a.switchTarget = on(A::Switch), a.weapon = on(A::Weapon);
    a.manualAim = on(A::ManualAim);
    a.heal = on(A::Heal), a.grapple = on(A::Grapple), a.save = on(A::Save), a.load = on(A::Load);
    a.hint = on(A::Hint), a.answer = on(A::Answer), a.pda = on(A::Pda), a.light = on(A::Light), a.grenade = on(A::Grenade);
    a.recenter = on(A::Recenter), a.fieldCamera = on(A::Camera);
    return a;
}

std::optional<float> moveStickRate(const cdc::BigfileSet& bigfile) {
    const auto o = objData(bigfile, "lara");
    if (!o) return std::nullopt;
    const auto& d = o->drm.sections[o->section].data;
    if (size_t(o->offset) + 0x658 + 4 > d.size()) return std::nullopt;
    float rate = 0;
    std::memcpy(&rate, d.data() + o->offset + 0x658, 4);
    return rate > 0 ? std::optional<float>(rate) : std::nullopt; // 0x721F80 PLAYER_Init sets it only when positive
}

namespace {
std::string utf8(char32_t cp) { // U+0800..U+FFFF
    return std::string{char(0xE0 | cp >> 12), char(0x80 | (cp >> 6 & 0x3F)), char(0x80 | (cp & 0x3F))};
}
// Xbox 360 pad names (locals.bin 5061..5076 [O]): icon per SDL button, Start / Back the text strings 5071 / 5072.
std::string padName(const platform::InputRef& r, const locale::Strings& strings) {
    if (r.kind == platform::InputRef::Kind::PadTrigger) return utf8(r.code == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 0x1805 : 0x1807);
    switch (r.code) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return utf8(0x1803);
    case SDL_GAMEPAD_BUTTON_EAST: return utf8(0x1802);
    case SDL_GAMEPAD_BUTTON_WEST: return utf8(0x1800);
    case SDL_GAMEPAD_BUTTON_NORTH: return utf8(0x1801);
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return utf8(0x1804);
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return utf8(0x1806);
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return utf8(0x180C);
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return utf8(0x180D);
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return utf8(0x1808);
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return utf8(0x1809);
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return utf8(0x180B);
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return utf8(0x180A);
    case SDL_GAMEPAD_BUTTON_START: return std::string(strings.get(5071));
    case SDL_GAMEPAD_BUTTON_BACK: return std::string(strings.get(5072));
    default: return platform::inputName(r);
    }
}
// Keys and mouse buttons as tru.exe names them ("BackSpace", "L Mouse" = locals.bin 5050..5052) [O].
std::string keyName(const platform::InputRef& r, const locale::Strings& strings) {
    if (r.kind == platform::InputRef::Kind::Mouse && r.code >= 1 && r.code <= 3) return std::string(strings.get(int16_t(5049 + r.code)));
    return r.kind == platform::InputRef::Kind::Key && r.code == SDL_SCANCODE_BACKSPACE ? "BackSpace" : platform::inputName(r);
}
} // namespace

std::array<std::string, 28> promptNames(const Controls& c, bool gamepad, const locale::Strings& strings) {
    using platform::InputRef;
    // Virtual button -> config::bindableActions() index (-1: none of ours), then the menu keys Return / Escape / BackSpace
    // (25..27: menu_accept / menu_back / menu_delete); and the placeholder naming it by default (tru.exe 0x8A9EF8 kButtonPromptVirtualButtons
    // inverted), shown on the pad when it is unbound.
    static constexpr int8_t kAction[28] = {8, 15, 7, 6, 11, 10, 5, 22, 23, 34, 25, 20, 14, 24, 21, 13, 3, 2, 1, 0, 4, 10, 7, 0, 1, 30, 31, 32};
    static constexpr char32_t kIcon[28] = {0x1801, 0x1800, 0x1802, 0x1803, 0x1805, 0x1807, 0x1804, 0x1806, 0x180E, 0x180F, 0x1810, 0x1811, 0x1808,
                                           0x1809, 0x180B, 0x180A, 0x1817, 0x1816, 0x1815, 0x1814, 0, 0x1826, 0x1827, 0x1828, 0x1829,
                                           0x1803, 0x1802, 0x1801};
    std::array<std::string, 28> names;
    for (int b = 0; b < 28; ++b) {
        const auto& refs = kAction[b] >= 0 ? c.actions[size_t(kAction[b])] : std::vector<InputRef>{};
        auto first = [&](auto pred) { return std::find_if(refs.begin(), refs.end(), pred); };
        if (gamepad) {
            const auto it = first(platform::isPad);
            names[size_t(b)] = it != refs.end() ? padName(*it, strings) : kIcon[b] ? utf8(kIcon[b]) : std::string();
        } else if (auto it = first([](const InputRef& r) { return r.kind == InputRef::Kind::Key; }); it != refs.end()) {
            names[size_t(b)] = keyName(*it, strings);
        } else if (it = first([](const InputRef& r) { return r.kind == InputRef::Kind::Mouse; }); it != refs.end()) {
            names[size_t(b)] = keyName(*it, strings);
        }
    }
    return names;
}

std::string boundNames(const config::InputConfig& c, const std::string& action, bool gamepad, const locale::Strings& strings) {
    std::string out;
    for (const auto& n : c.bindings.at(action))
        if (const auto r = platform::parseInput(n); r && platform::isPad(*r) == gamepad)
            out += (out.empty() ? "" : "/") + (gamepad ? padName(*r, strings) : keyName(*r, strings));
    return out;
}

void rebind(config::InputConfig& c, const std::string& action, const platform::InputRef& r) {
    auto& names = c.bindings.at(action);
    std::erase_if(names, [&](const std::string& n) {
        const auto o = platform::parseInput(n);
        return !o || platform::isPad(*o) == platform::isPad(r);
    });
    names.push_back(platform::inputName(r));
}

void unmap(config::InputConfig& c, const std::string& action, bool gamepad) {
    std::erase_if(c.bindings.at(action), [&](const std::string& n) {
        const auto o = platform::parseInput(n);
        return !o || platform::isPad(*o) == gamepad;
    });
}

// The chart contract's form (docs/re/PLAYER_CHART.md "Shadow mode"): a JSON array [[tick, mask], ...] or a Wine corpus
// case object (openunderworld-work/chart/wine/<family>/*.case.json) whose "input" is that array; each mask holds until
// the next. Ticks are 60 Hz game ticks (a frame's index: the trace's tick column); a case's are shifted by its
// spawn.hold_ticks + spawn.settle_ticks (the Wine trace's tick 0 is the first frame after both), so our trace tick =
// case tick + hold + settle. Mask bits: 1 Fwd, 2 Back, 4 Left, 8 Right (stick axes), 0x10 Jump,
// 0x20 Interact, 0x40 Crouch (drop), 0x80 Sprint, 0x100 Walk, 0x200 Grapple, 0x400 Fire, 0x800 Aim.
namespace {
bool parseMaskScript(std::string_view text, std::vector<std::tuple<uint64_t, std::string, float>>& out, std::optional<CameraFollow>& follow,
                     std::optional<CameraSeed>& seed, bool& stickRecord, std::map<uint64_t, float>& frameDt,
                     std::map<uint64_t, float>& cameraYaw, std::map<uint64_t, std::array<glm::vec3, 3>>& cameraRows) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos || (text[first] != '[' && text[first] != '{')) return false;
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("input script: ") + e.what());
    }
    uint64_t shift = 0;
    stickRecord = false;
    if (j.is_object()) {
        if (j.contains("spawn"))
            for (const char* k : {"hold_ticks", "settle_ticks"})
                if (j["spawn"].contains(k)) shift += j["spawn"][k].get<uint64_t>();
        // "camera_follow": "dx,dy,dist,height" (the corpus' CAMFOLLOW, Forward = (dx, dy) in the world; dist / height
        // default 1264 / 300 as the corpus records them); a string whose first two fields are not numbers is a note (no pin).
        if (j.contains("camera_follow") && j["camera_follow"].is_string()) {
            const std::string cf = j["camera_follow"].get<std::string>();
            CameraFollow f;
            char sep = 0;
            std::istringstream cs(cf);
            if ((cs >> f.dx >> sep >> f.dy) && sep == ',' && (f.dx != 0 || f.dy != 0)) {
                if (cs >> sep >> f.dist && sep == ',') cs >> sep >> f.height;
                follow = f;
            }
        }
        // "camera_at_key" (WineChartTrace's unpinned takes): tru.exe's free camera at that case tick, tru frame. A replay
        // starts its camera there (World::seedCamera), as its own camera history before the case is not reproducible.
        if (j.contains("camera_at_key") && j["camera_at_key"].is_object() && j.contains("offset_tru_minus_ours")) {
            const auto& k = j["camera_at_key"];
            const auto& o = j["offset_tru_minus_ours"];
            if (k.contains("tick") && k.contains("camera_pos_tru") && k["camera_pos_tru"].size() == 3 && o.size() == 3) {
                CameraSeed sd;
                for (int i = 0; i < 3; ++i) sd.pos[i] = k["camera_pos_tru"][i].get<float>() - o[i].get<float>();
                sd.tick = k["tick"].get<uint64_t>() + shift + 1; // that frame's end: the next update starts from it
                seed = sd;
            }
        }
        if (!j.contains("input")) throw std::runtime_error("input script: case object without \"input\"");
        // "stick": [[tick, x, y], ...], the stick record tru.exe's chart read (0xFADFB0 +0xB0 +0x00 / +0x04: x right, y
        // down; WineChartTrace var_stick), each holding until the next. When present the move axes come from it, not
        // from the mask's direction bits: under Wine the arrow keys' axis reaches the record a frame after the key in
        // some takes (t1204 j50 / j55: mask Fwd at tick 10, record (0, -1) from 11) while buttons land on their tick.
        if (j.contains("stick")) {
            const auto& st = j["stick"];
            if (!st.is_array()) throw std::runtime_error("input script: \"stick\" is not [[tick, x, y], ...]");
            for (const auto& e : st) {
                if (!e.is_array() || e.size() < 3 || !e[0].is_number_unsigned() || !e[1].is_number() || !e[2].is_number())
                    throw std::runtime_error("input script: stick entry " + e.dump() + " is not [tick, x, y]");
                const uint64_t tick = e[0].get<uint64_t>() + shift;
                out.emplace_back(tick, "forward", -e[2].get<float>());
                out.emplace_back(tick, "right", e[1].get<float>());
            }
            stickRecord = true;
        }
        // "frame_dt": [[tick, dt], ...], the dt tru.exe's input update (0x483520 StickRateFilter_Update) used for the frame that tick reads, in
        // 30 Hz frames (elapsed ms x 30 / 1000; WineChartTrace var_indt): the replay runs StickRateFilter with it.
        if (j.contains("frame_dt")) {
            const auto& fd = j["frame_dt"];
            if (!fd.is_array()) throw std::runtime_error("input script: \"frame_dt\" is not [[tick, dt], ...]");
            for (const auto& e : fd) {
                if (!e.is_array() || e.size() < 2 || !e[0].is_number_unsigned() || !e[1].is_number())
                    throw std::runtime_error("input script: frame_dt entry " + e.dump() + " is not [tick, dt]");
                frameDt[e[0].get<uint64_t>() + shift] = e[1].get<float>();
            }
        }
        // "camera_yaw": [[tick, yaw], ...], tru.exe's camera heading the stick is read against at that tick (our yaw, rad:
        // atan2 of the camera matrix's forward row, WineChartTrace var_cam38 row 2; tru's heading is ours + 90 deg, B+0x5C),
        // each holding until the next. The replay pins the stick's world yaw to it per tick (World::pinStickYaw) instead
        // of the case's fixed camera_follow, as tru's free camera turns during a take.
        if (j.contains("camera_yaw")) {
            const auto& cy = j["camera_yaw"];
            if (!cy.is_array()) throw std::runtime_error("input script: \"camera_yaw\" is not [[tick, yaw], ...]");
            for (const auto& e : cy) {
                if (!e.is_array() || e.size() < 2 || !e[0].is_number_unsigned() || !e[1].is_number())
                    throw std::runtime_error("input script: camera_yaw entry " + e.dump() + " is not [tick, yaw]");
                cameraYaw[e[0].get<uint64_t>() + shift] = e[1].get<float>();
            }
        }
        // "camera_rows": [[tick, rx, ry, rz, dx, dy, dz, lx, ly, lz], ...], tru.exe's g_camera +0x10 matrix rows right / down /
        // look at that tick (var_cam38 rows 0 / 1 / 2), each holding until the next; the replay pins the chart's camera
        // axes to them (World::pinCameraRows), which the stick class (0x6F89A0 InputController_UpdateStickDirectionClass -> 0x195) reads.
        if (j.contains("camera_rows")) {
            const auto& cr = j["camera_rows"];
            if (!cr.is_array()) throw std::runtime_error("input script: \"camera_rows\" is not [[tick, 9 floats], ...]");
            for (const auto& e : cr) {
                if (!e.is_array() || e.size() < 10 || !e[0].is_number_unsigned())
                    throw std::runtime_error("input script: camera_rows entry " + e.dump() + " is not [tick, 9 floats]");
                std::array<glm::vec3, 3> rows;
                for (int r = 0; r < 3; ++r)
                    for (int k = 0; k < 3; ++k) rows[size_t(r)][k] = e[size_t(1 + r * 3 + k)].get<float>();
                cameraRows[e[0].get<uint64_t>() + shift] = rows;
            }
        }
        j = j["input"];
    }
    if (!j.is_array()) throw std::runtime_error("input script: expected [[tick, mask], ...]");
    static constexpr std::pair<unsigned, const char*> kBits[] = {{0x10, "jump"}, {0x20, "interact"}, {0x40, "drop"},
                                                                 {0x80, "sprint"}, {0x100, "walk"}, {0x200, "grapple"},
                                                                 {0x400, "fire"}, {0x800, "aim"}};
    for (const auto& e : j) {
        if (!e.is_array() || e.size() < 2 || !e[0].is_number_unsigned() || !e[1].is_number_unsigned())
            throw std::runtime_error("input script: entry " + e.dump() + " is not [tick, mask]");
        const uint64_t tick = e[0].get<uint64_t>() + shift;
        const unsigned m = e[1].get<unsigned>();
        if (!stickRecord) {
            out.emplace_back(tick, "forward", float((m & 1) != 0) - float((m & 2) != 0));
            out.emplace_back(tick, "right", float((m & 8) != 0) - float((m & 4) != 0));
        }
        for (const auto& [bit, name] : kBits) out.emplace_back(tick, name, float((m & bit) != 0));
    }
    return true;
}
} // namespace

InputScript InputScript::parse(std::string_view text) {
    static constexpr std::string_view kActions[] = {"forward", "right", "walk", "jump", "drop", "lookx", "looky", "interact", "save",
                                                    "load", "draw", "fire", "aim", "switch", "weapon", "heal", "pause", "grapple", "sprint", "hint", "answer", "pda",
                                                    "light", "grenade", "recenter", "camera", "manual"};
    InputScript s;
    if (std::vector<std::tuple<uint64_t, std::string, float>> mask;
        parseMaskScript(text, mask, s.cameraFollow_, s.cameraSeed_, s.stickRecord_, s.frameDt_, s.cameraYaw_, s.cameraRows_)) {
        for (auto& [tick, action, value] : mask) s.events_.push_back({tick, std::move(action), value});
        std::stable_sort(s.events_.begin(), s.events_.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
        return s;
    }
    std::istringstream in{std::string(text)};
    std::string line;
    for (int no = 1; std::getline(in, line); ++no) {
        if (const auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        std::istringstream ls(line);
        double seconds;
        std::string action;
        if (!(ls >> seconds)) {
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            throw std::runtime_error("input script line " + std::to_string(no) + ": expected '<seconds> <action> [value]'");
        }
        if (!(ls >> action) || std::find(std::begin(kActions), std::end(kActions), action) == std::end(kActions) || seconds < 0)
            throw std::runtime_error("input script line " + std::to_string(no) + ": unknown action or negative time");
        float value = 1;
        ls >> value;
        s.events_.push_back({uint64_t(std::llround(seconds / kTickSeconds)), action, value});
    }
    std::stable_sort(s.events_.begin(), s.events_.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
    return s;
}

InputScript InputScript::load(const std::filesystem::path& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot read input script " + path.string());
    std::stringstream ss;
    ss << f.rdbuf();
    return parse(ss.str());
}

Actions InputScript::at(uint64_t tick) const {
    Actions a;
    for (const auto& e : events_) {
        if (e.tick > tick) break;
        if (e.action == "forward") a.move.y = e.value;
        else if (e.action == "right") a.move.x = e.value;
        else if (e.action == "walk") a.walk = e.value != 0;
        else if (e.action == "jump") a.jump = e.value != 0;
        else if (e.action == "drop") a.drop = e.value != 0;
        else if (e.action == "interact") a.interact = e.value != 0;
        else if (e.action == "save") a.save = e.value != 0;
        else if (e.action == "load") a.load = e.value != 0;
        else if (e.action == "draw") a.draw = e.value != 0;
        else if (e.action == "fire") a.fire = e.value != 0;
        else if (e.action == "aim") a.aim = e.value != 0;
        else if (e.action == "switch") a.switchTarget = e.value != 0;
        else if (e.action == "manual") a.manualAim = e.value != 0;
        else if (e.action == "weapon") a.weapon = e.value != 0;
        else if (e.action == "heal") a.heal = e.value != 0;
        else if (e.action == "pause") a.pause = e.value != 0;
        else if (e.action == "grapple") a.grapple = e.value != 0;
        else if (e.action == "sprint") a.sprint = e.value != 0;
        else if (e.action == "hint") a.hint = e.value != 0;
        else if (e.action == "answer") a.answer = e.value != 0;
        else if (e.action == "pda") a.pda = e.value != 0;
        else if (e.action == "light") a.light = e.value != 0;
        else if (e.action == "grenade") a.grenade = e.value != 0;
        else if (e.action == "recenter") a.recenter = e.value != 0;
        else if (e.action == "camera") a.fieldCamera = e.value != 0;
        else if (e.action == "lookx") a.look.x = e.value;
        else a.look.y = e.value;
    }
    return a;
}

} // namespace ou::game
