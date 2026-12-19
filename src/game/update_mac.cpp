// macOS: the update feed the Windows launcher uses (sdk/launcher/core/feed.h), checked by the app itself at start.
// The Mac app builds its own game code, so of the launcher it needs only this part. FightNight2-updates.txt beside the
// app names the feed (url and key lines, as the launcher's); the Mac's feed folder is its own (http://host:41960/
// updates/mac/), in the same signed format, its "package" a zip of FightNight2.app. A version other than this app's
// (CFBundleShortVersionString, set when the zip is made) is offered; on yes the saves and settings are backed up
// (backups/ beside the app, as the launcher's), the zip is downloaded and checked by the signed SHA-256, the new app
// put in place of this one, and started. FN2_NO_UPDATE_CHECK=1 skips the check; FN2_UPDATE_YES=1 (tests) takes it
// without asking.
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <SDL3/SDL.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "core/speech.h"
#include "monocypher/monocypher.h"

extern char** environ;

namespace fn2 {
namespace {

namespace fs = std::filesystem;
constexpr const char* kTitle = "Fight Night Round 2";

std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    return s.substr(a);
}

bool Unhex(const std::string& hex, uint8_t* out, size_t n) {
    if (hex.size() != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = char(std::tolower(static_cast<unsigned char>(hex[i * 2 + size_t(k)])));
            if (c >= '0' && c <= '9') v = v * 16 + unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v = v * 16 + unsigned(c - 'a' + 10);
            else return false;
        }
        out[i] = uint8_t(v);
    }
    return true;
}

// a program, waited for; its exit code (-1 when it could not start); stdout into out when given
int Run(const std::vector<std::string>& args, std::string* out = nullptr) {
    int fd[2] = {-1, -1};
    if (out && pipe(fd) != 0) return -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (out) {
        posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
        posix_spawn_file_actions_addclose(&fa, fd[0]);
    }
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (out) {
        close(fd[1]);
        if (rc == 0) {
            char buf[4096];
            for (ssize_t n; (n = read(fd[0], buf, sizeof buf)) > 0;) out->append(buf, size_t(n));
        }
        close(fd[0]);
    }
    if (rc != 0) return -1;
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool Fetch(const std::string& url, std::string& out) {
    out.clear();
    return Run({"/usr/bin/curl", "-fsSL", "--max-time", "8", url}, &out) == 0;
}

std::string FileSha256(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    CC_SHA256_CTX c;
    CC_SHA256_Init(&c);
    std::vector<char> buf(1 << 20);
    while (in) {
        in.read(buf.data(), std::streamsize(buf.size()));
        if (in.gcount() > 0) CC_SHA256_Update(&c, buf.data(), CC_LONG(in.gcount()));
    }
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(d, &c);
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (unsigned char b : d) s += hex[b >> 4], s += hex[b & 15];
    return s;
}

// ---- latest.json: a few string and number fields, read without a JSON library ----
// the string after "key": at or after from, within [from, end); empty when absent
std::string JsonString(const std::string& j, const std::string& key, size_t from = 0, size_t end = std::string::npos) {
    size_t at = j.find("\"" + key + "\"", from);
    if (at == std::string::npos || at >= end) return {};
    at = j.find(':', at);
    if (at == std::string::npos) return {};
    at = j.find('"', at);
    if (at == std::string::npos || at >= end) return {};
    std::string s;
    for (size_t i = at + 1; i < j.size(); i++) {
        char c = j[i];
        if (c == '"') return s;
        if (c != '\\' || i + 1 >= j.size()) {
            s += c;
            continue;
        }
        char e = j[++i];
        if (e == 'n') s += '\n';
        else if (e == 't') s += '\t';
        else if (e == 'u' && i + 4 < j.size()) {
            unsigned v = unsigned(std::strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16));
            i += 4;
            if (v < 0x80) s += char(v);
            else if (v < 0x800) s += char(0xC0 | (v >> 6)), s += char(0x80 | (v & 0x3F));
            else s += char(0xE0 | (v >> 12)), s += char(0x80 | ((v >> 6) & 0x3F)), s += char(0x80 | (v & 0x3F));
        } else s += e;
    }
    return {};
}
uint64_t JsonNumber(const std::string& j, const std::string& key, size_t from, size_t end) {
    size_t at = j.find("\"" + key + "\"", from);
    if (at == std::string::npos || at >= end) return 0;
    at = j.find(':', at);
    return at == std::string::npos ? 0 : std::strtoull(j.c_str() + at + 1, nullptr, 10);
}

struct Package {
    std::string name, sha256;
    uint64_t size = 0;
};
bool ReadPackage(const std::string& j, Package& p) {
    size_t at = j.find("\"package\"");
    if (at == std::string::npos) return false;
    size_t open = j.find('{', at), close = open == std::string::npos ? open : j.find('}', open);
    if (close == std::string::npos) return false;
    p.name = JsonString(j, "name", open, close);
    p.sha256 = JsonString(j, "sha256", open, close);
    p.size = JsonNumber(j, "size", open, close);
    uint8_t sha[32];
    if (p.name.empty() || p.name[0] == '.' || p.name.size() > 100 || !Unhex(p.sha256, sha, 32)) return false;
    for (char c : p.name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') return false;
    for (char& c : p.sha256) c = char(std::tolower(static_cast<unsigned char>(c)));
    return true;
}

// the app's bundle (…/FightNight2.app), empty when this is not one
fs::path Bundle() {
    const char* base = SDL_GetBasePath();  // …/FightNight2.app/Contents/Resources/
    if (!base) return {};
    fs::path p = fs::path(base).parent_path().parent_path().parent_path();
    return p.extension() == ".app" ? p : fs::path();
}

std::string OwnVersion() {
    std::string v;
    if (CFBundleRef b = CFBundleGetMainBundle()) {
        CFTypeRef s = CFBundleGetValueForInfoDictionaryKey(b, CFSTR("CFBundleShortVersionString"));
        char buf[128] = {};
        if (s && CFGetTypeID(s) == CFStringGetTypeID() && CFStringGetCString(CFStringRef(s), buf, sizeof buf, kCFStringEncodingUTF8))
            v = buf;
    }
    return v;
}

bool Ask(const std::string& text) {
    if (const char* e = std::getenv("FN2_UPDATE_YES"); e && *e == '1') return true;  // tests: no box to answer
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Update"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Later"},
    };
    SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, kTitle, text.c_str(), 2, buttons, nullptr};
    int hit = 0;
    speech::Say(text);
    return SDL_ShowMessageBox(&box, &hit) && hit == 1;
}

void Tell(const std::string& text, bool error) {
    LOGR("update: %s", text.c_str());
    speech::Say(text);
    SDL_ShowSimpleMessageBox(error ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_INFORMATION, kTitle, text.c_str(), nullptr);
}

// the saves and settings, as the launcher's Builder::BackUp keeps them
bool BackUp(const fs::path& dir, const std::string& version) {
    std::error_code ec;
    char when[32] = {};
    const std::time_t now = std::time(nullptr);
    std::strftime(when, sizeof when, "%Y-%m-%d %H%M", std::localtime(&now));
    std::string v;
    for (char c : version) v += (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-') ? c : '_';
    const fs::path to = dir / "backups" / (std::string(when) + " (before " + v.substr(0, 40) + ")");
    fs::create_directories(to, ec);
    if (ec) return false;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (e.is_directory(ec) && n.rfind("hdd", 0) == 0) {
            fs::copy(e.path(), to / e.path().filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) return false;
        } else if (e.is_regular_file(ec) && ((n.size() > 5 && n.compare(n.size() - 5, 5, ".toml") == 0) || n == "servers.txt" ||
                                              n == "save_folder.txt" || n == "device_id.txt")) {
            fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        }
    }
    // saves kept elsewhere (save_folder.txt)
    const fs::path saves = app::HddFolder(dir / "hdd", nullptr);
    if (!fs::equivalent(saves, dir / "hdd", ec) && fs::exists(saves, ec)) {
        fs::copy(saves, to / "hdd (save folder)", fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) return false;
    }
    LOGR("update: saves and settings backed up in %s", to.c_str());
    return true;
}

}  // namespace

void MacUpdateCheck() {
    if (const char* e = std::getenv("FN2_NO_UPDATE_CHECK"); e && *e == '1') return;
    const fs::path dir = app::ExeDir(), bundle = Bundle();
    std::error_code ec;
    if (bundle.empty()) return;
    fs::remove_all(dir / "updates" / "old", ec);  // the app an update replaced last time
    // the feed: url and key, as the Windows launcher's FightNight2-updates.txt
    // beside the app first (a player's or a tester's own), else the one the package carries in the bundle
    std::ifstream in(dir / "FightNight2-updates.txt");
    if (!in) in.open(bundle / "Contents" / "Resources" / "FightNight2-updates.txt");
    if (!in) return;
    std::string url, line;
    uint8_t key[32];
    bool have_key = false;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t sp = line.find_first_of(" \t");
        std::string name = line.substr(0, sp), value = sp == std::string::npos ? "" : Trim(line.substr(sp));
        if (name == "url") url = value;
        else if (name == "key") have_key = Unhex(value, key, 32);
    }
    if ((url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) || !have_key) {
        LOGR("update: FightNight2-updates.txt needs a url (http://...) and a key (64 hex digits)");
        return;
    }
    if (url.back() != '/') url += '/';
    std::string text, sig_hex;
    if (!Fetch(url + "latest.json", text) || !Fetch(url + "latest.json.sig", sig_hex)) {
        LOGR("update: %s did not answer", url.c_str());
        return;
    }
    uint8_t sig[64];
    if (!Unhex(Trim(sig_hex), sig, 64) ||
        crypto_eddsa_check(sig, key, reinterpret_cast<const uint8_t*>(text.data()), text.size()) != 0) {
        LOGR("update: the feed's signature does not check: ignored");
        return;
    }
    const std::string version = JsonString(text, "version"), notes = JsonString(text, "notes"), own = OwnVersion();
    Package pkg;
    if (!ReadPackage(text, pkg)) {
        LOGR("update: the feed (version %s) has no Mac package", version.c_str());
        return;
    }
    LOGR("update: the feed has version %s, this app is %s", version.c_str(), own.empty() ? "unversioned" : own.c_str());
    if (version.empty() || version == own) return;
    std::string ask = "Version " + version + " of the game is ready (this is " + (own.empty() ? "an older one" : own) + ").";
    if (!notes.empty()) ask += "\n\n" + notes.substr(0, 1500);
    ask += "\n\nUpdate now? Your saves and settings are backed up first.";
    if (!Ask(ask)) return;
    if (!BackUp(dir, version)) return Tell("The saves could not be backed up, so nothing was updated.", true);
    // the zip, checked by the signed hash
    const fs::path work = dir / "updates", zip = work / pkg.name, unpacked = work / "new";
    fs::create_directories(work, ec);
    if (FileSha256(zip) != pkg.sha256) {
        speech::Say("Downloading the update.");
        fs::remove(zip, ec);
        if (Run({"/usr/bin/curl", "-fsSL", "--retry", "3", "-o", zip.string(), url + pkg.name}) != 0)
            return Tell("The update could not be downloaded. Try again later.", true);
        if (FileSha256(zip) != pkg.sha256) {
            fs::remove(zip, ec);
            return Tell("The downloaded update did not match its signed hash, so it was not used.", true);
        }
    }
    fs::remove_all(unpacked, ec);
    fs::create_directories(unpacked, ec);
    if (Run({"/usr/bin/ditto", "-x", "-k", zip.string(), unpacked.string()}) != 0 ||
        !fs::exists(unpacked / bundle.filename() / "Contents" / "MacOS", ec))
        return Tell("The update could not be unpacked.", true);
    Run({"/usr/bin/xattr", "-dr", "com.apple.quarantine", (unpacked / bundle.filename()).string()});
    // this app moved aside (a running app can be), the new one in its place, then started
    fs::remove_all(work / "old", ec);
    fs::create_directories(work / "old", ec);
    fs::rename(bundle, work / "old" / bundle.filename(), ec);
    if (ec) return Tell("The update could not replace the app: " + ec.message(), true);
    fs::rename(unpacked / bundle.filename(), bundle, ec);
    if (ec) {
        std::error_code back;
        fs::rename(work / "old" / bundle.filename(), bundle, back);
        return Tell("The update could not be put in place: " + ec.message(), true);
    }
    fs::remove(zip, ec);
    LOGR("update: version %s in place; starting it", version.c_str());
    speech::Say("Updated. Starting the new version.");
    Run({"/usr/bin/open", "-n", bundle.string()});
    std::_Exit(0);
}

}  // namespace fn2
#endif
