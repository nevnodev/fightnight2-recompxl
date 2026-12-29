// Save import: a PS2 or original Xbox Fight Night Round 2 profile put into one of this PC's profiles.
//
//   FightNight2.exe --import-save [file]   or a save dropped on FightNight2.exe
//
// No window of the game's: Windows' own file picker and message boxes, which screen readers read. The save becomes a
// new profile under its own name, or replaces the profile of that name (or another the player picks), which is copied
// to import_backup first. A profile's folder is named from its name, as the console's XAPI does it (0x249A28): over
// the name's UTF-16 characters h = (h * 0x10000 + c) mod 0xFFFFFFFFFFC5, written as 12 upper-case hex digits; the
// game opens the folder that rule gives, so a profile in any other folder is never found.
//
// Profiles (UDATA/45410055/<folder>/profile.sav, 14484 bytes): a 20-byte HMAC-SHA1 of the rest, keyed with the
// kernel's XboxSignatureKey (16 zero bytes in this runtime: a console's save is re-signed here), then the profile.
// Its name: 16 bytes from 14456; then the controller setup (CONFIG 1 to 4 at 14476, Options > Controls). The PS2 profile (US PS2, SLUS-21161, BASLUS-21161p<NAME>, 15748 bytes)
// holds the same records, some of them laid out wider (aligned against Xbox and PS2 profiles):
//     Xbox            PS2             contents
//     53..124         115..186        the profile's values: a run of FF, counts and u16 stats (laid out alike)
//     148..196        208..256        more of them (124..148 against PS2's 22 bytes: not matched, the slot's kept)
//     196..840        256..900        a block of settings, then the three weight classes' rankings (50 boxers each,
//                                     points and boxer)
//     843 + 44 * k    912 + 52 * k    151 boxers' records: Xbox bytes 0..17 = PS2 0..17, 21..29 = 20..28,
//                                     37..39 = 36..38, 43 = 48; the rest zero
//     10802..14484    12070..15748    the created boxers, the profile's name (set: the new or replaced one's),
//                                     the controller setup
// The rest stays as the profile replaced had it, or zero in a new one (as a new profile is): its first bytes (20..53,
// flags that PS2 keeps as wider values in 4..115, not matched yet) and 124..148.
// The PS2 card: a PCSX2 or raw memory card image (8 MB, with or without the 16-byte spare area a page), its format as
// documented publicly (superblock, indirect FAT, 512-byte directory entries); or an EMS .psu export; or the save file.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"

namespace fn2 {
namespace fs = std::filesystem;
namespace {

using Bytes = std::vector<uint8_t>;
std::string U8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}
constexpr size_t kXboxSize = 14484, kPs2Size = 15748, kNameAt = 14456, kNameSize = 16;
constexpr const char* kTitleId = "45410055";

// ---- SHA-1 and HMAC (FIPS 180-4, RFC 2104) ----
struct Sha1 {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    uint8_t buf[64];
    size_t n = 0;
    uint64_t total = 0;
    static uint32_t Rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }
    void Block(const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
            else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
            else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
            else f = b ^ c ^ d, k = 0xCA62C1D6;
            const uint32_t t = Rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = Rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    void Update(const uint8_t* p, size_t len) {
        total += len;
        while (len--) {
            buf[n++] = *p++;
            if (n == 64) Block(buf), n = 0;
        }
    }
    void Final(uint8_t out[20]) {
        const uint64_t bits = total * 8;
        const uint8_t one = 0x80, zero = 0;
        Update(&one, 1);
        while (n != 56) Update(&zero, 1);
        for (int i = 7; i >= 0; i--) {
            const uint8_t b = uint8_t(bits >> (i * 8));
            Update(&b, 1);
        }
        for (int i = 0; i < 5; i++)
            for (int j = 0; j < 4; j++) out[i * 4 + j] = uint8_t(h[i] >> (24 - j * 8));
    }
};

// the profile's signature: HMAC-SHA1 over everything after it, the key 16 zero bytes (this runtime's)
void Sign(Bytes& p) {
    uint8_t ipad[64], opad[64], inner[20];
    std::memset(ipad, 0x36, 64);
    std::memset(opad, 0x5C, 64);
    Sha1 a;
    a.Update(ipad, 64);
    a.Update(p.data() + 20, p.size() - 20);
    a.Final(inner);
    Sha1 b;
    b.Update(opad, 64);
    b.Update(inner, 20);
    b.Final(p.data());
}

uint32_t U32(const Bytes& b, size_t at) {
    return at + 4 <= b.size() ? uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24 : 0;
}
uint16_t U16(const Bytes& b, size_t at) { return at + 2 <= b.size() ? uint16_t(b[at] | b[at + 1] << 8) : 0; }

Bytes ReadFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
bool WriteFile(const fs::path& p, const Bytes& b) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    return bool(out);
}

// a profile found in the file picked: its name, its kind, and its bytes (the PS2 one converted to the Xbox layout later)
struct Found {
    std::string name;
    bool ps2 = false;
    Bytes data;
};

std::string NameAt(const Bytes& b, size_t at, size_t max) {
    std::string s;
    for (size_t i = at; i < at + max && i < b.size() && b[i]; i++) s += char(b[i]);
    return s;
}

// ---- the PS2 memory card ----
struct Card {
    Bytes raw;
    uint32_t page = 512, ppc = 2, stride = 512, alloc_off = 0, root = 0;
    std::vector<uint32_t> fat;
    bool ok = false;

    Bytes Page(uint32_t n) const {
        const size_t at = size_t(n) * stride;
        if (at + page > raw.size()) return Bytes(page, 0);
        return Bytes(raw.begin() + at, raw.begin() + at + page);
    }
    Bytes Cluster(uint32_t n) const {
        Bytes out;
        for (uint32_t i = 0; i < ppc; i++) {
            const Bytes p = Page(n * ppc + i);
            out.insert(out.end(), p.begin(), p.end());
        }
        return out;
    }
    explicit Card(Bytes r) : raw(std::move(r)) {
        static const char kMagic[] = "Sony PS2 Memory Card Format ";
        if (raw.size() < 0x200 || std::memcmp(raw.data(), kMagic, 28) != 0) return;
        page = U16(raw, 0x28);
        ppc = U16(raw, 0x2A);
        if (page != 512 || ppc == 0 || ppc > 16) return;
        stride = (raw.size() % (page + 16) == 0 && raw.size() != 8u * 1024 * 1024) ? page + 16 : page;
        const Bytes sb = Page(0);
        alloc_off = U32(sb, 0x34);
        root = U32(sb, 0x3C);
        const uint32_t per = page * ppc / 4;
        for (int i = 0; i < 32; i++) {
            const uint32_t ind = U32(sb, 0x50 + i * 4);
            if (ind == 0 || ind == 0xFFFFFFFF) continue;
            const Bytes ic = Cluster(ind);
            for (uint32_t j = 0; j < per; j++) {
                const uint32_t d = U32(ic, j * 4);
                if (d == 0xFFFFFFFF) continue;
                const Bytes fc = Cluster(d);
                for (uint32_t k = 0; k < per; k++) fat.push_back(U32(fc, k * 4));
            }
        }
        ok = !fat.empty();
    }
    Bytes Read(uint32_t start, uint32_t size) const {
        Bytes out;
        uint32_t c = start;
        for (int guard = 0; guard < 20000 && out.size() < size; guard++) {
            const Bytes cl = Cluster(c + alloc_off);
            out.insert(out.end(), cl.begin(), cl.end());
            if (c >= fat.size()) break;
            const uint32_t e = fat[c];
            if (e == 0xFFFFFFFF || !(e & 0x80000000u)) break;
            c = e & 0x7FFFFFFF;
        }
        out.resize(std::min<size_t>(out.size(), size));
        return out;
    }
    struct Entry { uint16_t mode; uint32_t length, cluster; std::string name; };
    std::vector<Entry> List(uint32_t start, uint32_t count) const {
        std::vector<Entry> v;
        const Bytes d = Read(start, count * 512);
        for (uint32_t i = 0; i < count && (i + 1) * 512 <= d.size(); i++) {
            Entry e;
            e.mode = U16(d, i * 512);
            e.length = U32(d, i * 512 + 4);
            e.cluster = U32(d, i * 512 + 0x10);
            e.name = NameAt(d, i * 512 + 0x40, 32);
            if ((e.mode & 0x8000) && e.name != "." && e.name != "..") v.push_back(e);
        }
        return v;
    }
};

bool IsPs2Profile(const std::string& folder, const Bytes& b) {
    return b.size() == kPs2Size && folder.rfind("BASLUS-21161p", 0) == 0;
}

void FromCard(const Bytes& raw, std::vector<Found>& out) {
    Card card(raw);
    if (!card.ok) return;
    const Bytes first = card.Read(card.root, 512);
    const uint32_t count = U32(first, 4);
    for (const Card::Entry& dir : card.List(card.root, std::min<uint32_t>(count, 4096))) {
        if (!(dir.mode & 0x20) || dir.name.rfind("BASLUS-21161p", 0) != 0) continue;
        for (const Card::Entry& f : card.List(dir.cluster, std::min<uint32_t>(dir.length, 64))) {
            if (f.name != dir.name) continue;
            Bytes b = card.Read(f.cluster, f.length);
            if (IsPs2Profile(dir.name, b)) out.push_back({dir.name.substr(13), true, std::move(b)});
        }
    }
}

// an EMS / uLaunchELF export: 512-byte entries, each file's data after its entry, padded to 1024
void FromPsu(const Bytes& b, std::vector<Found>& out) {
    if (b.size() < 512 || !(U16(b, 0) & 0x20)) return;
    const std::string folder = NameAt(b, 0x40, 32);
    const uint32_t count = U32(b, 4);
    size_t at = 512;
    for (uint32_t i = 0; i < count && at + 512 <= b.size(); i++) {
        const uint16_t mode = U16(b, at);
        const uint32_t len = U32(b, at + 4);
        const std::string name = NameAt(b, at + 0x40, 32);
        at += 512;
        if ((mode & 0x10) && at + len <= b.size()) {
            Bytes data(b.begin() + at, b.begin() + at + len);
            if (name == folder && IsPs2Profile(folder, data)) out.push_back({folder.substr(13), true, std::move(data)});
            at += (len + 1023) / 1024 * 1024;
        }
    }
}

bool IsXboxProfile(const Bytes& b) {
    if (b.size() != kXboxSize) return false;
    // the block every profile has before its rankings (196: FC 00 7C 00 3E 00), and a name
    return b[196] == 0xFC && b[197] == 0 && b[198] == 0x7C && b[200] == 0x3E && b[kNameAt] >= 0x20;
}

void FromFile(const fs::path& p, std::vector<Found>& out) {
    std::error_code ec;
    if (fs::is_directory(p, ec)) {  // an Xbox UDATA, title or save folder: every profile.sav in it
        for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (it->is_regular_file(ec) && it->path().filename() == "profile.sav") FromFile(it->path(), out);
            else if (it->is_regular_file(ec) && it->path().filename().string().rfind("BASLUS-21161p", 0) == 0)
                FromFile(it->path(), out);
        }
        return;
    }
    const uint64_t size = fs::file_size(p, ec);
    if (ec || size > 64u * 1024 * 1024) return;
    Bytes b = ReadFile(p);
    const std::string fname = p.filename().string();
    if (IsPs2Profile(fname, b)) out.push_back({fname.substr(13), true, std::move(b)});
    else if (IsXboxProfile(b)) out.push_back({NameAt(b, kNameAt, 16), false, std::move(b)});
    else if (b.size() >= 28 && std::memcmp(b.data(), "Sony PS2 Memory Card Format ", 28) == 0) FromCard(b, out);
    else FromPsu(b, out);
}

// the PS2 profile in the Xbox layout, over the slot's own profile (which keeps what is not carried over, and its name)
Bytes Convert(const Bytes& ps2, const Bytes& slot) {
    Bytes out = slot;
    auto copy = [&](size_t xo, size_t po, size_t n) { std::memcpy(out.data() + xo, ps2.data() + po, n); };
    copy(53, 115, 124 - 53);   // the profile's own values: a run of ff, then counts and stats (u16), the same layout
    copy(148, 208, 196 - 148);  // and the block before the rankings
    copy(196, 256, 644);        // the settings block, then the three rankings
    std::memset(out.data() + 840, 0, 3);
    for (size_t k = 0; k < 151; k++) {
        const size_t p = 912 + 52 * k, x = 843 + 44 * k;
        uint8_t* r = out.data() + x;
        std::memset(r, 0, 44);
        std::memcpy(r, ps2.data() + p, 18);
        std::memcpy(r + 21, ps2.data() + p + 20, 9);
        std::memcpy(r + 37, ps2.data() + p + 36, 3);
        r[43] = ps2[p + 48];
    }
    std::memset(out.data() + 7487, 0, 10802 - 7487);
    copy(10802, 12070, kXboxSize - 10802);  // the created boxers, the name (set after), the controller setup
    return out;
}

struct Slot {
    fs::path folder;
    std::string name;
};

// the folder XAPI gives a save of this name (above)
std::string FolderFor(const std::string& name) {
    uint64_t h = 0;
    for (unsigned char c : name) h = ((h << 16) + c) % 0xFFFFFFFFFFC5ull;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%012llX", static_cast<unsigned long long>(h));
    return buf;
}

// a profile's name as the game takes it: printable ASCII, 15 letters at most (the profile's own copy is 16 bytes)
std::string CleanName(std::string n) {
    std::string r;
    for (char c : n)
        if (c >= 0x20 && c < 0x7F) r += c;
    while (!r.empty() && r.back() == ' ') r.pop_back();
    if (r.size() > 15) r.resize(15);
    return r.empty() ? "IMPORTED" : r;
}

Bytes Meta(const std::string& name) {
    Bytes b = {0xFF, 0xFE};
    for (char c : "Name=" + name + "\r\n") b.push_back(uint8_t(c)), b.push_back(0);
    return b;
}

std::string MetaName(const fs::path& folder) {
    const Bytes b = ReadFile(folder / "SaveMeta.xbx");
    std::string s;  // UTF-16 "Name=..." with a BOM
    for (size_t i = 2; i + 1 < b.size(); i += 2) {
        const uint16_t c = U16(b, i);
        if (c == '\r' || c == '\n' || c == 0) break;
        s += c < 0x80 ? char(c) : '?';
    }
    return s.rfind("Name=", 0) == 0 ? s.substr(5) : std::string();
}

fs::path Saves() {
    fs::path hdd = app::ExeDir() / "hdd";
    std::ifstream f(app::ExeDir() / "save_folder.txt");
    std::string line;
    if (f && std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '"')) line.pop_back();
        while (!line.empty() && (line.front() == ' ' || line.front() == '"')) line.erase(0, 1);
        std::error_code ec;
        if (!line.empty() && fs::is_directory(fs::u8path(line), ec)) hdd = fs::u8path(line);
    }
    return hdd / "E" / "UDATA" / kTitleId;
}

std::vector<Slot> Slots(const fs::path& title) {
    std::vector<Slot> v;
    std::error_code ec;
    for (auto& d : fs::directory_iterator(title, ec)) {
        if (!d.is_directory(ec)) continue;
        const Bytes p = ReadFile(d.path() / "profile.sav");
        if (p.size() != kXboxSize) continue;
        const std::string n = MetaName(d.path());
        if (!n.empty()) v.push_back({d.path(), n});
    }
    return v;
}

#ifdef _WIN32
std::wstring W(const std::string& s) { return fs::u8path(s).wstring(); }
int Box(const std::string& text, UINT flags) {
    if (std::getenv("FN2_IMPORT_YES")) {  // tests: every question answered yes, and no box shown
        LOGR("save import box: %s", text.c_str());
        return (flags & MB_YESNO) ? IDYES : IDOK;
    }
    return MessageBoxW(nullptr, W(text).c_str(), L"Fight Night Round 2: import a save", flags | MB_SETFOREGROUND);
}

fs::path Pick() {
    wchar_t file[1024] = L"";
    OPENFILENAMEW o{sizeof(o)};
    o.lpstrFilter = L"PS2 or Xbox saves (*.ps2, *.mcd, *.bin, *.psu, profile.sav)\0*.ps2;*.mcd;*.bin;*.psu;*.sav;BASLUS-21161p*\0"
                    L"All files\0*.*\0";
    o.lpstrFile = file;
    o.nMaxFile = 1024;
    o.lpstrTitle = L"Choose a PS2 memory card, a PS2 save, or an Xbox profile.sav";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&o) ? fs::path(file) : fs::path();
}

std::string Arg() {  // the file after --import-save, or a file dropped on the exe (the first argument)
    int n = 0;
    LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n);
    std::string r;
    for (int i = 1; a && i < n; i++) {
        if (!std::wcscmp(a[i], L"--import-save")) continue;
        if (a[i][0] == L'-') continue;
        r = U8(fs::path(a[i]));
        break;
    }
    if (a) LocalFree(a);
    return r;
}
#endif
}  // namespace

// --import-save on the command line, or a save (not a switch) as the first argument: a file dropped on the exe
bool SaveImportWanted() {
#ifdef _WIN32
    if (std::wcsstr(GetCommandLineW(), L"--import-save")) return true;
    const std::string a = Arg();
    if (a.empty()) return false;
    std::string ext = fs::u8path(a).extension().string();
    for (char& c : ext) c = char(std::tolower(uint8_t(c)));
    std::error_code ec;
    return ext == ".ps2" || ext == ".mcd" || ext == ".psu" || ext == ".sav" ||
           fs::u8path(a).filename().string().rfind("BASLUS-21161p", 0) == 0 ||
           (fs::is_directory(fs::u8path(a), ec) && fs::exists(fs::u8path(a) / "profile.sav", ec));
#else
    return false;
#endif
}

int SaveImportRun() {
#ifdef _WIN32
    fs::path src = fs::u8path(Arg());
    if (src.empty()) src = Pick();
    if (src.empty()) return 0;
    std::vector<Found> found;
    FromFile(src, found);
    LOGR("save import: %s: %zu profiles", U8(src).c_str(), found.size());
    if (found.empty()) {
        Box("No Fight Night Round 2 profile was found in " + U8(src.filename()) +
                ".\n\nThis reads PS2 memory cards from PCSX2 (.ps2) or a raw card image, PS2 saves exported as .psu, the US "
                "PS2 release's profile file (BASLUS-21161p and the name), and Xbox profile.sav files.",
            MB_OK | MB_ICONWARNING);
        return 1;
    }
    const fs::path title = Saves();
    std::vector<Slot> slots = Slots(title);
    int done = 0;
    // the save written into folder (a new one, or one replaced: backed up first) as the profile `name`
    auto write = [&](const Found& f, const fs::path& folder, const std::string& name, const std::string& what) {
        std::error_code ec;
        const bool had = fs::exists(folder / "profile.sav", ec);
        const Bytes old = had ? ReadFile(folder / "profile.sav") : Bytes();
        Bytes now = f.ps2 ? Convert(f.data, old.size() == kXboxSize ? old : Bytes(kXboxSize, 0)) : f.data;
        std::memset(now.data() + kNameAt, 0, kNameSize);
        std::memcpy(now.data() + kNameAt, name.data(), name.size());
        Sign(now);
        fs::path backup;
        if (had) {
            backup = app::ExeDir() / "import_backup" / (U8(folder.filename()) + "-" + name);
            for (int n = 2; fs::exists(backup, ec); n++)
                backup = app::ExeDir() / "import_backup" / (U8(folder.filename()) + "-" + name + "-" + std::to_string(n));
            fs::create_directories(backup, ec);
            fs::copy(folder, backup, fs::copy_options::recursive, ec);
        } else {
            fs::create_directories(folder, ec);
            if (!ec && !fs::exists(folder / "saveimage.xbx", ec) && fs::exists(title / "SaveImage.xbx", ec))
                fs::copy_file(title / "SaveImage.xbx", folder / "saveimage.xbx", ec);
            ec.clear();
            WriteFile(folder / "SaveMeta.xbx", Meta(name));
        }
        if (ec || !WriteFile(folder / "profile.sav", now)) {
            Box("The profile " + name + " couldn't be written. Is the game running? Close it and try again.", MB_OK | MB_ICONERROR);
            return false;
        }
        LOGR("save import: %s as %s in %s%s", what.c_str(), name.c_str(), U8(folder).c_str(),
             backup.empty() ? "" : (", the old one in " + U8(backup)).c_str());
        done++;
        Box("Done: " + what + " is now the profile " + name + ". Load " + name +
                " in the game: My Corner, Options, Profile Manager, Load Profile.",
            MB_OK | MB_ICONINFORMATION);
        return true;
    };
    for (const Found& f : found) {
        const std::string what = std::string(f.ps2 ? "the PS2 profile " : "the Xbox profile ") + f.name;
        const std::string name = CleanName(f.name);
        if (found.size() > 1 && Box("Import " + what + "?", MB_YESNO | MB_ICONQUESTION) != IDYES) continue;
        const fs::path own = title / FolderFor(name);
        auto same = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.name == name; });
        std::error_code ec;
        const bool taken = same != slots.end() || fs::exists(own / "profile.sav", ec);
        const std::string q = taken ? "A profile named " + name + " is already on this PC. Replace it with " + what +
                                          "?\n\nThe old one is kept in the import_backup folder. No lets you pick another profile to fill."
                                    : "Import " + what + " as a new profile named " + name +
                                          "?\n\nNo lets you pick one of your profiles to fill instead.";
        if (Box(q, MB_YESNO | MB_ICONQUESTION) == IDYES) {
            if (!write(f, own, name, what)) return 1;
            if (same != slots.end()) slots.erase(same);
            continue;
        }
        for (size_t i = 0; i < slots.size(); i++) {
            const Slot& s = slots[i];
            if (s.name == name) continue;
            const std::string q2 = "Put " + what + " into this PC's profile " + s.name + "?\n\n" + s.name +
                                   "'s progress is replaced, and keeps its name. The old one is kept in the import_backup folder."
                                   "\n\nNo goes on to the next profile.";
            if (Box(q2, MB_YESNO | MB_ICONQUESTION) != IDYES) continue;
            if (!write(f, s.folder, s.name, what)) return 1;
            slots.erase(slots.begin() + std::ptrdiff_t(i));
            break;
        }
    }
    return done ? 0 : 1;
#else
    return 1;
#endif
}
}  // namespace fn2
