#include "firewall_win.hpp"

#include <netfw.h>
#include <oleauto.h>
#include <shellapi.h>

#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

#include "i18n.hpp"
#include "protocol.hpp"

namespace sb::gui::firewall {
namespace {

// Identifiants COM (écrits ici : toutes les bibliothèques uuid ne les ont pas).
const CLSID kPolicyClsid = {0xe2b3c97f, 0x6ae1, 0x41ac, {0x81, 0x7a, 0xf6, 0xf9, 0x21, 0x66, 0xd7, 0xdd}};
const CLSID kRuleClsid = {0x2c5bc43e, 0x3369, 0x4c33, {0xab, 0x0c, 0xbe, 0x94, 0x69, 0x67, 0x7a, 0xf4}};
constexpr long kLocalProfiles = NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_DOMAIN;
constexpr long kAnyProtocol = 256;  // NET_FW_IP_PROTOCOL_ANY (absent de certains netfw.h)
constexpr const wchar_t* kRuleName = L"MistyFile (local network)";

template <class T>
class Com {
public:
    Com() = default;
    ~Com() { reset(); }
    Com(Com&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    Com& operator=(Com&& o) noexcept {
        if (this != &o) {
            reset();
            p_ = o.p_;
            o.p_ = nullptr;
        }
        return *this;
    }
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    T** put() {
        reset();
        return &p_;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void reset() {
        if (p_) p_->Release();
        p_ = nullptr;
    }

private:
    T* p_ = nullptr;
};

class Bstr {
public:
    Bstr() = default;
    explicit Bstr(const wchar_t* text) : s_(SysAllocString(text)) {}
    ~Bstr() { SysFreeString(s_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR* put() {
        SysFreeString(s_);
        s_ = nullptr;
        return &s_;
    }
    BSTR get() const { return s_; }
    std::wstring str() const { return s_ ? std::wstring(s_, SysStringLen(s_)) : std::wstring(); }

private:
    BSTR s_ = nullptr;
};

// COM pour le thread appelant (déjà ouvert dans un autre mode : utilisable tel quel).
class ComScope {
public:
    ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr_)) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool ok() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT hr_;
};

std::wstring exePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (int i = 0; i < 6; ++i) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) return L"";
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
    return L"";
}

bool samePath(const std::wstring& rulePath, const std::wstring& exe) {
    if (rulePath.empty()) return false;
    wchar_t expanded[MAX_PATH * 2];
    const DWORD n = ExpandEnvironmentStringsW(rulePath.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
    const std::wstring path = n > 0 && n <= std::size(expanded) ? std::wstring(expanded) : rulePath;
    return CompareStringOrdinal(path.c_str(), -1, exe.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// "*", "47822", "47820-47822,80"... contient ce port ?
bool hasPort(const std::wstring& list, unsigned port) {
    if (list.empty()) return true;
    size_t start = 0;
    while (start < list.size()) {
        size_t end = list.find(L',', start);
        if (end == std::wstring::npos) end = list.size();
        std::wstring item = list.substr(start, end - start);
        start = end + 1;
        while (!item.empty() && item.front() == L' ') item.erase(item.begin());
        while (!item.empty() && item.back() == L' ') item.pop_back();
        if (item == L"*") return true;
        wchar_t* stop = nullptr;
        const unsigned long low = std::wcstoul(item.c_str(), &stop, 10);
        if (stop == item.c_str()) continue;  // mot-clé (RPC, IPHTTPS...)
        unsigned long high = low;
        if (*stop == L'-') high = std::wcstoul(stop + 1, nullptr, 10);
        if (low <= port && port <= high) return true;
    }
    return false;
}

bool isTrue(VARIANT_BOOL b) { return b != VARIANT_FALSE; }

// Règle entrante active, avec ce qui sert ici.
struct Match {
    Com<INetFwRule> rule;
    std::wstring app;  // programme ("" : tous)
    long protocol = 0;
    bool allow = false;
    long profiles = 0;
};

// Règles entrantes actives (hors règles de services Windows), sans rien changer.
bool inboundRules(INetFwPolicy2* policy, std::vector<Match>& out) {
    Com<INetFwRules> rules;
    Com<IUnknown> unknown;
    Com<IEnumVARIANT> it;
    if (FAILED(policy->get_Rules(rules.put())) || FAILED(rules->get__NewEnum(unknown.put())) ||
        FAILED(unknown->QueryInterface(IID_PPV_ARGS(it.put())))) {
        return false;
    }
    for (;;) {
        VARIANT v;
        VariantInit(&v);
        ULONG got = 0;
        if (it->Next(1, &v, &got) != S_OK || got != 1) break;
        Com<INetFwRule> rule;
        if (v.vt == VT_DISPATCH && v.pdispVal) v.pdispVal->QueryInterface(IID_PPV_ARGS(rule.put()));
        VariantClear(&v);
        if (!rule) continue;

        VARIANT_BOOL enabled = VARIANT_FALSE;
        NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_OUT;
        if (FAILED(rule->get_Enabled(&enabled)) || !isTrue(enabled)) continue;
        if (FAILED(rule->get_Direction(&direction)) || direction != NET_FW_RULE_DIR_IN) continue;
        Bstr service;
        if (SUCCEEDED(rule->get_ServiceName(service.put())) && !service.str().empty() && service.str() != L"*") continue;
        // Règle d'une app du Microsoft Store (Teams, Game Bar...) : liée à son paquet (et à son
        // propriétaire) seulement, même sans programme.
        Com<INetFwRule3> packaged;
        if (SUCCEEDED(rule->QueryInterface(IID_PPV_ARGS(packaged.put())))) {
            Bstr package;
            Bstr owner;
            packaged->get_LocalAppPackageId(package.put());
            packaged->get_LocalUserOwner(owner.put());
            if (!package.str().empty() || !owner.str().empty()) continue;
        }
        Match m;
        Bstr app;
        Bstr ports;
        NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
        if (FAILED(rule->get_Protocol(&m.protocol)) || FAILED(rule->get_Action(&action)) ||
            FAILED(rule->get_Profiles(&m.profiles))) {
            continue;
        }
        rule->get_ApplicationName(app.put());
        rule->get_LocalPorts(ports.put());
        m.app = app.str();
        // Règle sans programme : seulement si elle couvre le port où la Switch se connecte.
        if (m.app.empty() && !hasPort(ports.str(), proto::kControlPort)) continue;
        m.allow = action == NET_FW_ACTION_ALLOW;
        m.rule = std::move(rule);
        out.push_back(std::move(m));
    }
    return true;
}

bool openPolicy(Com<INetFwPolicy2>& policy) {
    return SUCCEEDED(CoCreateInstance(kPolicyClsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(policy.put())));
}

}  // namespace

State check() { return checkProgram(exePath()); }

State checkProgram(const std::wstring& exe) {
    ComScope com;
    if (!com.ok()) return State::Unknown;
    Com<INetFwPolicy2> policy;
    long current = 0;
    if (exe.empty() || !openPolicy(policy) || FAILED(policy->get_CurrentProfileTypes(&current)) || current == 0) {
        return State::Unknown;
    }
    std::vector<Match> rules;
    bool rulesRead = false;
    bool anyAllowed = false;
    bool blockedLocal = false;
    for (long p : {long(NET_FW_PROFILE2_DOMAIN), long(NET_FW_PROFILE2_PRIVATE), long(NET_FW_PROFILE2_PUBLIC)}) {
        if (!(current & p)) continue;
        const auto profile = static_cast<NET_FW_PROFILE_TYPE2>(p);
        VARIANT_BOOL on = VARIANT_TRUE;
        VARIANT_BOOL blockAll = VARIANT_FALSE;
        if (FAILED(policy->get_FirewallEnabled(profile, &on))) return State::Unknown;
        bool allowed = !isTrue(on);
        if (!allowed && SUCCEEDED(policy->get_BlockAllInboundTraffic(profile, &blockAll)) && !isTrue(blockAll)) {
            if (!rulesRead && !inboundRules(policy.get(), rules)) return State::Unknown;
            rulesRead = true;
            bool allowRule = false;
            bool blockRule = false;
            for (const auto& r : rules) {  // en TCP, pour ce programme (ou pour tous)
                const bool tcp = r.protocol == NET_FW_IP_PROTOCOL_TCP || r.protocol == kAnyProtocol;
                if (tcp && (r.profiles & p) && (r.app.empty() || samePath(r.app, exe))) (r.allow ? allowRule : blockRule) = true;
            }
            NET_FW_ACTION byDefault = NET_FW_ACTION_BLOCK;
            if (blockRule) allowed = false;  // un blocage l'emporte toujours
            else if (allowRule) allowed = true;
            else allowed = SUCCEEDED(policy->get_DefaultInboundAction(profile, &byDefault)) && byDefault == NET_FW_ACTION_ALLOW;
        }
        // Plusieurs réseaux actifs (Wi-Fi, VPN...) : on ne sait pas lequel mène à la Switch.
        // Autorisé sur l'un d'eux : rien à signaler.
        if (allowed) anyAllowed = true;
        else if (p != NET_FW_PROFILE2_PUBLIC) blockedLocal = true;
    }
    if (anyAllowed) return State::Allowed;
    return blockedLocal ? State::Blocked : State::PublicNetwork;
}

bool requestAllow(HWND owner, std::string& err) {
    const std::wstring exe = exePath();
    const std::wstring arg(kAllowArg, kAllowArg + std::strlen(kAllowArg));
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = arg.c_str();
    info.nShow = SW_HIDE;
    const bool started = !exe.empty() && ShellExecuteExW(&info);
    const DWORD why = started ? 0 : GetLastError();
    if (SUCCEEDED(com)) CoUninitialize();
    if (!started) {
        err = why == ERROR_CANCELLED ? tr("Administrator permission refused: nothing was changed.")
                                     : tr("Unable to change the firewall settings.");
        return false;
    }
    if (!info.hProcess) {
        err = tr("Unable to change the firewall settings.");
        return false;
    }
    const DWORD wait = WaitForSingleObject(info.hProcess, 60000);
    DWORD code = 1;
    if (wait != WAIT_OBJECT_0 || !GetExitCodeProcess(info.hProcess, &code)) code = 1;
    CloseHandle(info.hProcess);
    if (code != 0) {
        err = tr("Unable to change the firewall settings.");
        return false;
    }
    return true;
}

int applyAllow() {
    ComScope com;
    Com<INetFwPolicy2> policy;
    Com<INetFwRules> rules;
    const std::wstring exe = exePath();
    if (!com.ok() || exe.empty() || !openPolicy(policy) || FAILED(policy->get_Rules(rules.put()))) return 1;

    // Blocages de ce programme sur les réseaux privés et de domaine (souvent laissés par la
    // fenêtre du pare-feu, « Annuler ») : ils ne gardent que les réseaux publics.
    std::vector<Match> found;
    if (!inboundRules(policy.get(), found)) return 1;
    for (auto& m : found) {  // TCP et UDP (recherche du PC par la Switch)
        if (m.allow || !(m.profiles & kLocalProfiles) || !samePath(m.app, exe)) continue;
        const long rest = m.profiles & NET_FW_PROFILE2_PUBLIC;
        const HRESULT hr = rest ? m.rule->put_Profiles(rest) : m.rule->put_Enabled(VARIANT_FALSE);
        if (FAILED(hr)) return 1;
    }

    // Notre règle, remplacée si elle existe déjà.
    Bstr name(kRuleName);
    for (int i = 0; i < 8; ++i) {
        Com<INetFwRule> old;
        if (FAILED(rules->Item(name.get(), old.put())) || !old) break;
        if (FAILED(rules->Remove(name.get()))) break;
    }
    Com<INetFwRule> rule;
    if (FAILED(CoCreateInstance(kRuleClsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(rule.put())))) return 1;
    Bstr description(L"MistyFile: the Switch connects to this PC on the local network (private networks only).");
    Bstr program(exe.c_str());
    Bstr remote(L"LocalSubnet");
    const bool ok = SUCCEEDED(rule->put_Name(name.get())) && SUCCEEDED(rule->put_Description(description.get())) &&
                    SUCCEEDED(rule->put_ApplicationName(program.get())) &&
                    SUCCEEDED(rule->put_Protocol(kAnyProtocol)) &&
                    SUCCEEDED(rule->put_Direction(NET_FW_RULE_DIR_IN)) && SUCCEEDED(rule->put_Action(NET_FW_ACTION_ALLOW)) &&
                    SUCCEEDED(rule->put_Profiles(kLocalProfiles)) && SUCCEEDED(rule->put_RemoteAddresses(remote.get())) &&
                    SUCCEEDED(rule->put_Enabled(VARIANT_TRUE)) && SUCCEEDED(rules->Add(rule.get()));
    return ok ? 0 : 1;
}

}  // namespace sb::gui::firewall
