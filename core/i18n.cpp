#include "i18n.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace sb::i18n {
namespace {

struct Pair {
    const char* en;
    const char* text;
};

const Pair kFrench[] = {
#include "lang/fr.inc"
};

// Vrai si n prend le singulier.
bool singularEn(long long n) { return n == 1 || n == -1; }
bool singularFr(long long n) { return n >= -1 && n <= 1; }  // « 0 jeu », « 1 jeu », « 2 jeux »

struct Entry {
    Language info;
    const Pair* table;  // nullptr : anglais (textes du code)
    size_t count;
    bool (*singular)(long long);
    char decimal;  // séparateur décimal
};

const Entry kLanguages[] = {
    {{"en", "English"}, nullptr, 0, singularEn, '.'},
    {{"fr", "Français"}, kFrench, sizeof(kFrench) / sizeof(kFrench[0]), singularFr, ','},
};
constexpr size_t kCount = sizeof(kLanguages) / sizeof(kLanguages[0]);

using Map = std::unordered_map<std::string_view, const char*>;

// Tables indexées, construites une fois (au premier besoin).
const std::vector<Map>& maps() {
    static const std::vector<Map> all = [] {
        std::vector<Map> out(kCount);
        for (size_t i = 0; i < kCount; ++i) {
            const Entry& e = kLanguages[i];
            out[i].reserve(e.count);
            for (size_t k = 0; k < e.count; ++k) out[i].emplace(e.table[k].en, e.table[k].text);
        }
        return out;
    }();
    return all;
}

std::atomic<size_t> g_current{0};  // anglais au départ

constexpr const char* kSwitch = "Switch";  // le nom écrit dans les textes
std::atomic<const char*> g_console{kSwitch};
thread_local const char* t_console = nullptr;

// Texte avec le nom d'une autre console. Gardé : translate() renvoie un pointeur toujours valable
// (il y a au plus un texte gardé par texte du code, par langue et par console).
const char* named(const char* text, const char* console) {
    if (!std::strstr(text, kSwitch)) return text;
    static std::mutex mutex;
    static std::map<std::string, std::string, std::less<>> cache;
    const std::string key = std::string(console) + '\n' + text;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second.c_str();
    std::string out;
    const char* p = text;
    while (const char* hit = std::strstr(p, kSwitch)) {
        out.append(p, hit);
        out += console;
        p = hit + std::strlen(kSwitch);
    }
    out += p;
    return cache.emplace(key, std::move(out)).first->second.c_str();
}

}  // namespace

void setConsoleName(const char* name) { g_console.store(name && *name ? name : kSwitch, std::memory_order_release); }

const char* consoleName() { return t_console ? t_console : g_console.load(std::memory_order_acquire); }

ConsoleScope::ConsoleScope(const char* name) : previous_(t_console) { t_console = name; }
ConsoleScope::~ConsoleScope() { t_console = previous_; }

size_t languageCount() { return kCount; }

const Language& languageAt(size_t index) { return kLanguages[index < kCount ? index : 0].info; }

int languageIndex(std::string_view code) {
    for (size_t i = 0; i < kCount; ++i) {
        if (code == kLanguages[i].info.code) return static_cast<int>(i);
    }
    return -1;
}

void setLanguage(std::string_view code) {
    const int index = languageIndex(code);
    if (index > 0) maps();  // tables prêtes avant de changer de langue (autres threads)
    g_current.store(index < 0 ? 0 : static_cast<size_t>(index), std::memory_order_release);
}

char decimalSeparator() { return kLanguages[g_current.load(std::memory_order_acquire)].decimal; }

const char* language() { return kLanguages[g_current.load(std::memory_order_acquire)].info.code; }

std::string normalize(std::string_view code) {
    const int index = languageIndex(code);
    return kLanguages[index < 0 ? 0 : index].info.code;
}

const char* translate(const char* text) {
    if (!text) return "";
    const size_t index = g_current.load(std::memory_order_acquire);
    if (kLanguages[index].table) {
        const Map& map = maps()[index];
        const auto it = map.find(text);
        if (it != map.end()) text = it->second;
    }
    const char* console = t_console ? t_console : g_console.load(std::memory_order_acquire);
    return console == kSwitch || std::strcmp(console, kSwitch) == 0 ? text : named(text, console);
}

std::string format(const char* pattern, const std::string* args, size_t count) {
    std::string out;
    for (const char* p = pattern; *p; ++p) {
        if (p[0] == '{' && p[1] >= '0' && p[1] <= '9' && p[2] == '}') {
            const size_t i = static_cast<size_t>(p[1] - '0');
            if (i < count) out += args[i];
            p += 2;
            continue;
        }
        out += *p;
    }
    return out;
}

const char* pluralForm(const char* one, const char* other, long long n) {
    const Entry& e = kLanguages[g_current.load(std::memory_order_acquire)];
    return translate(e.singular(n) ? one : other);
}

std::string date(const std::string& stored) {
    int d = 0, m = 0, y = 0, h = 0, min = 0;
    if (std::sscanf(stored.c_str(), "%d/%d/%d %d:%d", &d, &m, &y, &h, &min) != 5) return stored;
    char day[4], month[4], year[8], time[8];
    std::snprintf(day, sizeof(day), "%02d", d % 100);
    std::snprintf(month, sizeof(month), "%02d", m % 100);
    std::snprintf(year, sizeof(year), "%04d", y % 10000);
    std::snprintf(time, sizeof(time), "%02d:%02d", h % 100, min % 100);
    // {0} jour, {1} mois, {2} année, {3} heure.
    return trf("{2}-{1}-{0} {3}", std::string(day), std::string(month), std::string(year), std::string(time));
}

bool hasTranslation(std::string_view code, std::string_view text) {
    const int index = languageIndex(code);
    if (index < 0) return false;
    if (!kLanguages[index].table) return true;
    return maps()[static_cast<size_t>(index)].count(text) > 0;
}

std::vector<std::string_view> keys(std::string_view code) {
    std::vector<std::string_view> out;
    const int index = languageIndex(code);
    if (index < 0) return out;
    const Entry& e = kLanguages[index];
    for (size_t k = 0; k < e.count; ++k) out.emplace_back(e.table[k].en);
    return out;
}

}  // namespace sb::i18n
