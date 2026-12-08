#include "google.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <random>
#include <thread>

#include "crypto.hpp"
#include "i18n.hpp"

// Identifiant du projet Google Cloud : généré par CMake depuis google_client.txt (jamais publié).
#if defined(__has_include)
#if __has_include("google_client.h")
#include "google_client.h"
#endif
#endif
#ifndef MISTYFILE_GOOGLE_CLIENT_ID
#define MISTYFILE_GOOGLE_CLIENT_ID ""
#endif
#ifndef MISTYFILE_GOOGLE_CLIENT_SECRET
#define MISTYFILE_GOOGLE_CLIENT_SECRET ""
#endif

namespace sb::google {
namespace {

constexpr const char* kDeviceUrl = "https://oauth2.googleapis.com/device/code";
constexpr const char* kTokenUrl = "https://oauth2.googleapis.com/token";
constexpr const char* kRevokeUrl = "https://oauth2.googleapis.com/revoke";
constexpr const char* kApi = "https://www.googleapis.com/drive/v3";
constexpr const char* kUploadApi = "https://www.googleapis.com/upload/drive/v3";
constexpr const char* kFolderMime = "application/vnd.google-apps.folder";
constexpr const char* kFileFields = "id,name,parents,mimeType,size,createdTime,modifiedTime,description,appProperties";
constexpr const char* kFormType = "application/x-www-form-urlencoded";
constexpr const char* kJsonType = "application/json; charset=UTF-8";

constexpr uint64_t kSimpleUploadMax = 5ull * 1024 * 1024;  // au-delà : envoi par morceaux
constexpr uint64_t kChunk = 16ull * 1024 * 1024;           // multiple de 256 Kio (exigé par Google)
constexpr int kServerAttempts = 5;   // Google surchargé (429, 5xx)
constexpr int kNetworkAttempts = 3;  // pas de réponse
constexpr int kChunkFailures = 8;
constexpr size_t kMaxToken = 4096;

using Clock = std::chrono::steady_clock;

// Texte venu de Google, montré tel quel : sans caractères de contrôle, coupé proprement (UTF-8).
std::string clean(const std::string& text, size_t max = 300) {
    size_t cut = text.size();
    if (cut > max) {
        cut = max;
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    }
    std::string out;
    out.reserve(cut + 3);
    for (size_t i = 0; i < cut; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        out += (c < 0x20 || c == 0x7F) ? ' ' : static_cast<char>(c);
    }
    if (cut < text.size()) out += "...";
    return out;
}

// Identifiant de fichier du Drive : lettres, chiffres, - et _ (sûr dans une adresse).
bool validId(const std::string& id) {
    if (id.empty() || id.size() > 200) return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

bool validToken(const std::string& token) {
    if (token.empty() || token.size() > kMaxToken) return false;
    for (unsigned char c : token) {
        if (c <= 0x20 || c >= 0x7F) return false;
    }
    return true;
}

// Code à taper sur google.com/device (ex. « GQVQ-JKEC »).
bool plainCode(const std::string& code) {
    if (code.empty() || code.size() > 32) return false;
    for (char c : code) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
    }
    return true;
}

// Seule une page de Google est montrée à l'utilisateur.
bool googlePage(const std::string& url) {
    if (url.size() > 100) return false;
    if (url.rfind("https://www.google.com/", 0) != 0 && url.rfind("https://google.com/", 0) != 0) return false;
    for (unsigned char c : url) {
        if (c <= 0x20 || c >= 0x7F) return false;
    }
    return true;
}

bool hasScope(const std::string& list, const char* scope) {
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(' ', start);
        if (end == std::string::npos) end = list.size();
        if (list.compare(start, end - start, scope) == 0) return true;
        start = end + 1;
    }
    return false;
}

bool parseBody(const http::Response& resp, json::Value& v, std::string& err) {
    std::string perr;
    if (json::parse(resp.body, v, perr) && v.isObject()) return true;
    err = tr("Unexpected answer from Google");
    return false;
}

// Raison d'une erreur : "invalid_grant" (connexion) ou "storageQuotaExceeded" (Drive).
std::string reasonOf(const http::Response& resp, json::Value* message = nullptr) {
    json::Value v;
    std::string perr;
    if (resp.body.empty() || !json::parse(resp.body, v, perr) || !v.isObject()) return "";
    const json::Value& e = v["error"];
    if (e.isString()) {
        if (message) *message = v["error_description"];
        return e.str();
    }
    if (message) *message = e["message"];
    const std::string reason = e["errors"][size_t{0}]["reason"].str();
    return reason.empty() ? e["status"].str() : reason;
}

bool transientReply(const http::Response& resp) {
    const int s = resp.status;
    if (s == 408 || s == 429 || s == 500 || s == 502 || s == 503 || s == 504) return true;
    if (s == 403) {
        const std::string reason = reasonOf(resp);
        return reason == "rateLimitExceeded" || reason == "userRateLimitExceeded";
    }
    return false;
}

json::Value metadata(const std::string& name, const std::string& parent, const std::string& mime,
                     const std::map<std::string, std::string>& props) {
    json::Value meta = json::Value::object();
    if (!name.empty()) meta.set("name", name);
    if (!mime.empty()) meta.set("mimeType", mime);
    if (!parent.empty()) {
        json::Value parents = json::Value::array();
        parents.push(parent);
        meta.set("parents", std::move(parents));
    }
    if (!props.empty()) {
        json::Value app = json::Value::object();
        for (const auto& [key, value] : props) app.set(key, value);
        meta.set("appProperties", std::move(app));
    }
    return meta;
}

std::string fieldsParam() { return "fields=" + http::urlEncode(kFileFields); }

// Réponse décrivant un fichier -> File (identifiant vérifié).
bool fileReply(const http::Response& resp, File& out, std::string& err) {
    json::Value v;
    if (!parseBody(resp, v, err)) return false;
    File file = fileFromJson(v);
    if (!validId(file.id)) {
        err = tr("Unexpected answer from Google");
        return false;
    }
    out = std::move(file);
    return true;
}

// En-tête Range d'une réponse 308 (« bytes=0-1234 ») : octets déjà reçus par Google.
bool receivedBytes(const http::Response& resp, uint64_t size, uint64_t& out) {
    const std::string range = resp.header("range");
    if (range.empty()) {
        out = 0;
        return true;
    }
    const size_t dash = range.find('-');
    if (range.rfind("bytes=0-", 0) != 0 || dash == std::string::npos) return false;
    uint64_t last = 0;
    const std::string digits = range.substr(dash + 1);
    if (digits.empty() || digits.size() > 19) return false;
    for (char c : digits) {
        if (c < '0' || c > '9') return false;
        last = last * 10 + static_cast<uint64_t>(c - '0');
    }
    if (last >= size) return false;
    out = last + 1;
    return true;
}

http::Request formRequest(const char* url, const std::vector<std::pair<std::string, std::string>>& fields) {
    http::Request req;
    req.method = "POST";
    req.url = url;
    req.headers = {{"Content-Type", kFormType}};
    req.body = http::form(fields);
    return req;
}

}  // namespace

const ClientId& builtinClient() {
    static const ClientId client{MISTYFILE_GOOGLE_CLIENT_ID, MISTYFILE_GOOGLE_CLIENT_SECRET};
    return client;
}

std::string errorText(const http::Response& resp) {
    json::Value message;
    const std::string reason = reasonOf(resp, &message);
    if (reason == "storageQuotaExceeded") return tr("Your Google Drive is full: free up space, then try again");
    if (reason == "rateLimitExceeded" || reason == "userRateLimitExceeded" || resp.status == 429)
        return tr("Google is limiting requests: try again in a few minutes");
    if (reason == "dailyLimitExceeded" || reason == "quotaExceeded")
        return tr("Daily Google Drive limit reached: try again tomorrow");
    if (reason == "invalid_client" || reason == "unauthorized_client")
        return tr("Invalid Google Cloud identifier: check google_client.txt, then rebuild MistyFile");
    if (reason == "accessNotConfigured" || reason == "SERVICE_DISABLED")
        return tr("The Google Drive API is not enabled in the Google Cloud project");
    if (reason == "insufficientPermissions" || reason == "ACCESS_TOKEN_SCOPE_INSUFFICIENT")
        return tr("MistyFile is not allowed to use your Google Drive: sign in again and tick the Google Drive box");
    if (reason == "invalid_grant" || resp.status == 401) return tr("Google access expired or withdrawn: sign in again");
    if (reason == "notFound" || resp.status == 404) return tr("File not found on Google Drive (deleted?)");
    if (resp.status >= 500) return trf("Google is temporarily unavailable (error {0})", resp.status);
    const std::string text = clean(message.str());
    if (!text.empty()) return trf("Google refused the request (error {0}): {1}", resp.status, text);
    return trf("Google refused the request (error {0})", resp.status);
}

// ---------------------------------------------------------------- Connexion

bool requestDeviceCode(http::Client& http, const ClientId& client, DeviceCode& out, std::string& err) {
    if (!client.valid()) {
        err = tr("This copy of MistyFile has no Google Cloud identifier (see docs/GOOGLE_CLOUD.md)");
        return false;
    }
    const http::Request req = formRequest(kDeviceUrl, {{"client_id", client.id}, {"scope", kScope}});
    http::Response resp;
    if (!http.send(req, resp, err)) return false;
    if (!resp.ok()) {
        err = errorText(resp);
        return false;
    }
    json::Value v;
    if (!parseBody(resp, v, err)) return false;
    DeviceCode code;
    code.deviceCode = v["device_code"].str();
    code.userCode = v["user_code"].str();
    code.url = v["verification_url"].str(v["verification_uri"].str());
    code.interval = static_cast<int>(std::clamp<long long>(v["interval"].integer(5), 1, 60));
    code.expiresIn = static_cast<int>(std::clamp<long long>(v["expires_in"].integer(1800), 60, 3600));
    if (!validToken(code.deviceCode) || !plainCode(code.userCode)) {
        err = tr("Unexpected answer from Google");
        return false;
    }
    if (!googlePage(code.url)) code.url = "https://www.google.com/device";
    out = std::move(code);
    return true;
}

Poll pollDeviceCode(http::Client& http, const ClientId& client, const std::string& deviceCode, Tokens& out,
                    std::string& err) {
    const http::Request req = formRequest(kTokenUrl, {{"client_id", client.id},
                                                      {"client_secret", client.secret},
                                                      {"device_code", deviceCode},
                                                      {"grant_type", "urn:ietf:params:oauth:grant-type:device_code"}});
    http::Response resp;
    if (!http.send(req, resp, err)) return Poll::Offline;
    if (resp.ok()) {
        json::Value v;
        if (!parseBody(resp, v, err)) return Poll::Error;
        Tokens tokens;
        tokens.access = v["access_token"].str();
        tokens.refresh = v["refresh_token"].str();
        const long long life = std::clamp<long long>(v["expires_in"].integer(3600), 120, 86400);
        tokens.expires = Clock::now() + std::chrono::seconds(life - 60);
        if (!validToken(tokens.access) || !validToken(tokens.refresh)) {
            err = tr("Unexpected answer from Google");
            return Poll::Error;
        }
        // Accès au Drive décoché sur la page de Google : inutile de garder l'autorisation.
        if (v.has("scope") && !hasScope(v["scope"].str(), kScope)) {
            revoke(http, tokens.refresh);
            err = tr("Access to Google Drive was not allowed: sign in again and tick the Google Drive box");
            return Poll::Denied;
        }
        out = std::move(tokens);
        return Poll::Granted;
    }
    if (resp.status >= 500) {
        err = errorText(resp);
        return Poll::Offline;
    }
    const std::string reason = reasonOf(resp);
    if (reason == "authorization_pending") return Poll::Pending;
    if (reason == "slow_down") return Poll::SlowDown;
    if (reason == "access_denied") {
        err = tr("Sign-in refused on Google's page");
        return Poll::Denied;
    }
    if (reason == "expired_token") {
        err = tr("The code has expired: start again");
        return Poll::Expired;
    }
    err = errorText(resp);
    return Poll::Error;
}

void revoke(http::Client& http, const std::string& token) {
    if (token.empty()) return;
    http::Response resp;
    std::string err;
    http.send(formRequest(kRevokeUrl, {{"token", token}}), resp, err);
}

// ---------------------------------------------------------------- Drive

std::string queryText(const std::string& text) {
    std::string out = "'";
    for (char c : text) {
        if (c == '\\' || c == '\'') out += '\\';
        out += c;
    }
    out += '\'';
    return out;
}

File fileFromJson(const json::Value& v) {
    File f;
    f.id = v["id"].str();
    f.name = v["name"].str();
    f.parent = v["parents"][size_t{0}].str();
    f.folder = v["mimeType"].str() == kFolderMime;
    const long long size = v["size"].integer(0);
    f.size = size > 0 ? static_cast<uint64_t>(size) : 0;
    f.created = v["createdTime"].str();
    f.modified = v["modifiedTime"].str();
    f.description = v["description"].str();
    for (const auto& [key, value] : v["appProperties"].members()) f.props[key] = value.str();
    return f;
}

bool Drive::sleepFor(int ms) {
    for (int waited = 0; waited < ms; waited += 100) {
        if (cancel_) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(100, ms - waited)));
    }
    return !cancel_;
}

namespace {
// Attente avant la tentative n (1, 2...) : 1 s, 2 s, 4 s... (16 s au plus), plus un peu de hasard
// pour ne pas revenir tous en même temps.
int backoffMs(int n) {
    static thread_local std::minstd_rand rng(static_cast<unsigned>(Clock::now().time_since_epoch().count()));
    const int base = 1000 << std::clamp(n - 1, 0, 4);
    return base + static_cast<int>(rng() % 1000);
}
}  // namespace

bool Drive::ensureAccess(bool force, bool& transient, std::string& err) {
    transient = false;
    const auto now = Clock::now();
    if (!force && !access_.empty() && now < expires_) return true;
    access_.clear();
    if (refresh_.empty() || !client_.valid()) {
        revoked_ = true;
        err = tr("Not signed in to Google");
        return false;
    }
    const http::Request req = formRequest(kTokenUrl, {{"client_id", client_.id},
                                                      {"client_secret", client_.secret},
                                                      {"refresh_token", refresh_},
                                                      {"grant_type", "refresh_token"}});
    http::Response resp;
    if (!http_.send(req, resp, err)) {
        transient = true;
        return false;
    }
    if (!resp.ok()) {
        err = errorText(resp);
        if (resp.status >= 500 || resp.status == 429) {
            transient = true;
        } else if (reasonOf(resp) == "invalid_grant") {
            revoked_ = true;  // autorisation retirée sur le compte Google, ou expirée
        }
        return false;
    }
    json::Value v;
    if (!parseBody(resp, v, err)) return false;
    const std::string access = v["access_token"].str();
    if (!validToken(access)) {
        err = tr("Unexpected answer from Google");
        return false;
    }
    if (v.has("scope") && !hasScope(v["scope"].str(), kScope)) {
        revoked_ = true;
        err = tr("Access to Google Drive was not allowed: sign in again and tick the Google Drive box");
        return false;
    }
    const std::string rotated = v["refresh_token"].str();
    if (validToken(rotated)) refresh_ = rotated;
    const long long life = std::clamp<long long>(v["expires_in"].integer(3600), 120, 86400);
    access_ = access;
    expires_ = now + std::chrono::seconds(life - 60);
    return true;
}

bool Drive::call(const http::Request& req, http::Response& resp, std::string& err, bool retry,
                 const http::Sink& sink, const Progress& upload, const std::function<bool()>& restart) {
    int serverFails = 0;
    int networkFails = 0;
    bool refreshed = false;
    bool dirty = false;  // sink a déjà reçu une partie du contenu
    http::Sink tracked;
    if (sink) {
        tracked = [&](const void* data, size_t len) {
            if (cancel_) return false;
            dirty = true;
            return sink(data, len);
        };
    }
    for (;;) {
        resp = http::Response();
        if (cancel_) {
            err = tr("Transfer cancelled");
            return false;
        }
        bool transient = false;
        bool answered = false;
        if (ensureAccess(false, transient, err)) {
            http::Request authed = req;
            authed.headers.emplace_back("Authorization", "Bearer " + access_);
            if (http_.send(authed, resp, err, tracked, upload)) {
                answered = true;
                if (resp.ok()) return true;
                // Jeton d'accès refusé (expiré plus tôt que prévu) : un nouveau, une fois.
                if (resp.status == 401 && !refreshed) {
                    refreshed = true;
                    access_.clear();
                    continue;
                }
                err = errorText(resp);
                transient = transientReply(resp);
            } else {
                resp.status = 0;
                transient = true;
            }
        }
        if (cancel_) {
            err = tr("Transfer cancelled");
            return false;
        }
        if (!retry || !transient) return false;
        if (answered ? ++serverFails >= kServerAttempts : ++networkFails >= kNetworkAttempts) return false;
        if (dirty) {
            if (!restart || !restart()) return false;
            dirty = false;
        }
        if (!sleepFor(backoffMs(serverFails + networkFails))) {
            err = tr("Transfer cancelled");
            return false;
        }
    }
}

bool Drive::accountEmail(std::string& email, std::string& err) {
    http::Request req;
    req.url = std::string(kApi) + "/about?fields=" + http::urlEncode("user(emailAddress)");
    http::Response resp;
    if (!call(req, resp, err)) return false;
    json::Value v;
    if (!parseBody(resp, v, err)) return false;
    email = clean(v["user"]["emailAddress"].str(), 200);
    return true;
}

bool Drive::list(const std::string& query, std::vector<File>& out, std::string& err) {
    out.clear();
    const std::string q = query.empty() ? "trashed = false" : "(" + query + ") and trashed = false";
    const std::string base = std::string(kApi) + "/files?spaces=drive&pageSize=1000&q=" + http::urlEncode(q) +
                             "&fields=" + http::urlEncode(std::string("nextPageToken,files(") + kFileFields + ")");
    std::string pageToken;
    for (int page = 0; page < 100; ++page) {
        http::Request req;
        req.url = pageToken.empty() ? base : base + "&pageToken=" + http::urlEncode(pageToken);
        http::Response resp;
        if (!call(req, resp, err)) return false;
        json::Value v;
        if (!parseBody(resp, v, err)) return false;
        for (const auto& item : v["files"].items()) {
            File file = fileFromJson(item);
            if (validId(file.id)) out.push_back(std::move(file));
        }
        pageToken = v["nextPageToken"].str();
        if (pageToken.empty()) return true;
        if (pageToken.size() > kMaxToken) break;
    }
    err = tr("Too many files on Google Drive");
    return false;
}

bool Drive::get(const std::string& id, File& out, std::string& err) {
    if (!validId(id)) {
        err = tr("File not found on Google Drive (deleted?)");
        return false;
    }
    http::Request req;
    req.url = std::string(kApi) + "/files/" + id + "?" + fieldsParam();
    http::Response resp;
    return call(req, resp, err) && fileReply(resp, out, err);
}

bool Drive::createFolder(const std::string& name, const std::string& parent, const std::string& description,
                         const std::map<std::string, std::string>& props, File& out, std::string& err) {
    json::Value meta = metadata(name, parent, kFolderMime, props);
    if (!description.empty()) meta.set("description", description);
    http::Request req;
    req.method = "POST";
    req.url = std::string(kApi) + "/files?" + fieldsParam();
    req.headers = {{"Content-Type", kJsonType}};
    req.body = meta.dump();
    http::Response resp;
    return call(req, resp, err) && fileReply(resp, out, err);
}

bool Drive::update(const std::string& id, const std::string& name, const std::string* description,
                   const std::map<std::string, std::string>& props, File& out, std::string& err,
                   const std::string& moveTo, const std::string& moveFrom) {
    if (!validId(id) || (!moveTo.empty() && (!validId(moveTo) || !validId(moveFrom)))) {
        err = tr("File not found on Google Drive (deleted?)");
        return false;
    }
    json::Value meta = metadata(name, "", "", props);
    if (description) meta.set("description", *description);
    http::Request req;
    req.method = "PATCH";
    req.url = std::string(kApi) + "/files/" + id + "?" + fieldsParam();
    if (!moveTo.empty()) req.url += "&addParents=" + moveTo + "&removeParents=" + moveFrom;
    req.headers = {{"Content-Type", kJsonType}};
    req.body = meta.dump();
    http::Response resp;
    return call(req, resp, err) && fileReply(resp, out, err);
}

bool Drive::trash(const std::string& id, std::string& err) {
    if (!validId(id)) return true;
    json::Value meta = json::Value::object();
    meta.set("trashed", true);
    http::Request req;
    req.method = "PATCH";
    req.url = std::string(kApi) + "/files/" + id + "?fields=id";
    req.headers = {{"Content-Type", kJsonType}};
    req.body = meta.dump();
    http::Response resp;
    if (call(req, resp, err)) return true;
    return resp.status == 404;  // déjà parti
}

bool Drive::upload(const std::string& id, const std::string& name, const std::string& parent,
                   const std::string& mime, const std::map<std::string, std::string>& props, const ReadAt& read,
                   uint64_t size, File& out, std::string& err, const Progress& progress) {
    if (!id.empty() && !validId(id)) {
        err = tr("File not found on Google Drive (deleted?)");
        return false;
    }
    // Nouveau contenu d'un fichier existant : son dossier et son type ne changent pas.
    const json::Value meta = metadata(name, id.empty() ? parent : "", id.empty() ? mime : "", props);
    if (size <= kSimpleUploadMax) return uploadSimple(id, meta, mime, read, size, out, err, progress);
    return uploadResumable(id, meta, mime, read, size, out, err, progress);
}

bool Drive::uploadSimple(const std::string& id, const json::Value& meta, const std::string& mime,
                         const ReadAt& read, uint64_t size, File& out, std::string& err, const Progress& progress) {
    // Une requête « multipart » : description JSON, puis contenu.
    uint8_t random[16];
    if (!crypto::randomBytes(random, sizeof(random))) {
        err = tr("Unable to send the file");
        return false;
    }
    const std::string boundary = "mistyfile-" + crypto::toHex(random, sizeof(random));
    const std::string head = "--" + boundary + "\r\nContent-Type: " + kJsonType + "\r\n\r\n" + meta.dump() +
                             "\r\n--" + boundary + "\r\nContent-Type: " + mime + "\r\n\r\n";
    const std::string tail = "\r\n--" + boundary + "--\r\n";
    const uint64_t total = head.size() + size + tail.size();

    http::Request req;
    req.method = id.empty() ? "POST" : "PATCH";
    req.url = std::string(kUploadApi) + "/files" + (id.empty() ? "" : "/" + id) + "?uploadType=multipart&" +
              fieldsParam();
    req.headers = {{"Content-Type", "multipart/related; boundary=" + boundary}};
    req.bodySize = total;
    // Copié à chaque tentative : repart du début.
    req.bodyReader = [this, head, tail, read, size, total, pos = uint64_t(0)](void* buf, size_t len) mutable -> long long {
        if (cancel_) return -1;
        auto* dst = static_cast<char*>(buf);
        size_t done = 0;
        while (done < len && pos < total) {
            size_t n = 0;
            if (pos < head.size()) {
                n = static_cast<size_t>(std::min<uint64_t>(len - done, head.size() - pos));
                std::memcpy(dst + done, head.data() + pos, n);
            } else if (pos < head.size() + size) {
                const uint64_t offset = pos - head.size();
                n = read(offset, dst + done, static_cast<size_t>(std::min<uint64_t>(len - done, size - offset)));
                if (n == 0) return -1;
            } else {
                const uint64_t offset = pos - head.size() - size;
                n = static_cast<size_t>(std::min<uint64_t>(len - done, tail.size() - offset));
                std::memcpy(dst + done, tail.data() + offset, n);
            }
            pos += n;
            done += n;
        }
        return done > 0 ? static_cast<long long>(done) : -1;
    };
    Progress sent;
    if (progress) {
        const uint64_t skip = head.size();
        sent = [&progress, skip, size](uint64_t done, uint64_t) {
            progress(std::min<uint64_t>(done > skip ? done - skip : 0, size), size);
        };
    }
    http::Response resp;
    return call(req, resp, err, true, nullptr, sent) && fileReply(resp, out, err);
}

bool Drive::uploadResumable(const std::string& id, const json::Value& meta, const std::string& mime,
                            const ReadAt& read, uint64_t size, File& out, std::string& err,
                            const Progress& progress) {
    // Envoi en plusieurs fois : Google donne une adresse de session, puis reçoit des morceaux.
    // Après une coupure, on lui demande où il en est et on reprend de là.
    http::Request open;
    open.method = id.empty() ? "POST" : "PATCH";
    open.url = std::string(kUploadApi) + "/files" + (id.empty() ? "" : "/" + id) + "?uploadType=resumable&" +
               fieldsParam();
    open.headers = {{"Content-Type", kJsonType},
                    {"X-Upload-Content-Type", mime},
                    {"X-Upload-Content-Length", std::to_string(size)}};
    open.body = meta.dump();

    for (int session = 0; session < 2; ++session) {
        http::Response opened;
        if (!call(open, opened, err)) return false;
        const std::string location = opened.header("location");
        if (location.rfind("https://www.googleapis.com/upload/", 0) != 0 || location.size() > 4096) {
            err = tr("Unexpected answer from Google");
            return false;
        }
        uint64_t offset = 0;
        int failures = 0;
        bool expired = false;
        while (!expired) {
            const uint64_t len = std::min<uint64_t>(kChunk, size - offset);
            http::Request put;
            put.method = "PUT";
            put.url = location;
            put.headers = {{"Content-Range", "bytes " + std::to_string(offset) + "-" + std::to_string(offset + len - 1) +
                                                 "/" + std::to_string(size)}};
            put.bodySize = len;
            put.bodyReader = [this, read, offset, len, pos = uint64_t(0)](void* buf, size_t n) mutable -> long long {
                if (cancel_ || pos >= len) return -1;
                const size_t got = read(offset + pos, buf, static_cast<size_t>(std::min<uint64_t>(n, len - pos)));
                if (got == 0) return -1;
                pos += got;
                return static_cast<long long>(got);
            };
            Progress sent;
            if (progress) sent = [&progress, offset, size](uint64_t done, uint64_t) { progress(offset + done, size); };

            http::Response resp;
            if (call(put, resp, err, false, nullptr, sent)) return fileReply(resp, out, err);
            if (cancel_) {
                err = tr("Transfer cancelled");
                return false;
            }
            if (resp.status == 308) {  // morceau reçu, la suite
                uint64_t next = 0;
                if (!receivedBytes(resp, size, next) || next <= offset) {
                    err = tr("Unexpected answer from Google");
                    return false;
                }
                offset = next;
                failures = 0;
                continue;
            }
            if (resp.status == 404 || resp.status == 410) {  // session expirée : tout recommencer
                expired = true;
                break;
            }
            if (resp.status != 0 && !transientReply(resp)) return false;

            // Coupure ou Google surchargé : attendre, puis demander ce qu'il a reçu.
            if (++failures > kChunkFailures) return false;
            if (!sleepFor(backoffMs(failures))) {
                err = tr("Transfer cancelled");
                return false;
            }
            http::Request status;
            status.method = "PUT";
            status.url = location;
            status.headers = {{"Content-Range", "bytes */" + std::to_string(size)}};
            http::Response state;
            if (call(status, state, err)) return fileReply(state, out, err);  // tout était arrivé
            if (state.status == 308) {
                if (!receivedBytes(state, size, offset)) {
                    err = tr("Unexpected answer from Google");
                    return false;
                }
            } else if (state.status == 404 || state.status == 410) {
                expired = true;
            } else {
                return false;
            }
        }
    }
    err = tr("Google interrupted the upload: try again");
    return false;
}

bool Drive::download(const std::string& id, const http::Sink& sink, const std::function<bool()>& restart,
                     std::string& err) {
    if (!validId(id)) {
        err = tr("File not found on Google Drive (deleted?)");
        return false;
    }
    http::Request req;
    req.url = std::string(kApi) + "/files/" + id + "?alt=media";
    http::Response resp;
    return call(req, resp, err, true, sink, nullptr, restart);
}

bool Drive::remove(const std::string& id, std::string& err) {
    if (!validId(id)) return true;
    http::Request req;
    req.method = "DELETE";
    req.url = std::string(kApi) + "/files/" + id;
    http::Response resp;
    if (call(req, resp, err)) return true;
    return resp.status == 404;  // déjà supprimé
}

}  // namespace sb::google
