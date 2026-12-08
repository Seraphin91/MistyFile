#pragma once

// Faux Google pour les tests (selftest, uitest) : un http::Client qui répond comme
// oauth2.googleapis.com et www.googleapis.com (Drive v3), sans Internet.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "google.hpp"
#include "http.hpp"
#include "json.hpp"

namespace sb::pc::testing {

// Identifiant Google Cloud inventé, le seul accepté par le faux Google.
inline const google::ClientId kTestClient{"123456-abcdef.apps.googleusercontent.com", "GOCSPX-test_secret"};
inline constexpr const char* kFolderMime = "application/vnd.google-apps.folder";

namespace detail {

inline std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size()) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

inline std::map<std::string, std::string> parsePairs(const std::string& text) {
    std::map<std::string, std::string> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('&', start);
        if (end == std::string::npos) end = text.size();
        const std::string part = text.substr(start, end - start);
        const size_t eq = part.find('=');
        if (eq != std::string::npos) out[urlDecode(part.substr(0, eq))] = urlDecode(part.substr(eq + 1));
        start = end + 1;
    }
    return out;
}

inline std::string headerOf(const http::Request& req, const std::string& name) {
    for (const auto& [k, v] : req.headers) {
        if (k.size() != name.size()) continue;
        bool same = true;
        for (size_t i = 0; i < k.size() && same; ++i) {
            same = std::tolower(static_cast<unsigned char>(k[i])) == std::tolower(static_cast<unsigned char>(name[i]));
        }
        if (same) return v;
    }
    return "";
}

}  // namespace detail

// Répond comme oauth2.googleapis.com et www.googleapis.com (Drive v3), d'après leur
// documentation : connexion par code, jetons, liste paginée, envoi simple ou par morceaux
// (308 + Range), téléchargement, corbeille. Des pannes peuvent être programmées.
class FakeGoogle : public http::Client {
public:
    struct FakeFile {
        std::string id, name, parent, mime, description, created;
        std::map<std::string, std::string> props;
        std::string content;
        bool trashed = false;
    };
    enum class Answer { Grant, Deny, Expire, NoDriveScope };

    mutable std::mutex m;  // le thread du Drive et le test
    // Connexion
    int pendingPolls = 1;
    bool slowDownOnce = false;
    Answer answer = Answer::Grant;
    std::string verificationUrl = "https://www.google.com/device";
    std::string email = "joueur@example.com";
    std::set<std::string> refreshTokens;
    std::set<std::string> accessTokens;
    std::vector<std::string> revoked;
    std::string lastRefresh;  // dernier jeton de renouvellement donné par une connexion
    int refreshes = 0;
    // Drive
    std::map<std::string, FakeFile> files;
    size_t pageSize = 1000;
    // Pannes programmées (une par unité)
    int noAnswer = 0;       // pas de réponse (réseau coupé)
    int busy = 0;           // 503
    int cutUpload = 0;      // envoi par morceaux coupé au milieu d'un morceau
    int expireSession = 0;  // session d'envoi perdue (404)
    int cutDownload = 0;    // téléchargement coupé au milieu
    bool badLocation = false;
    // Compteurs
    int uploads = 0;
    int chunks = 0;
    int requests = 0;

    // L'utilisateur donne son accord tout de suite pour les codes en attente (pendingPolls élevé :
    // le code reste affiché jusque-là).
    void approveNow() {
        std::lock_guard<std::mutex> lock(m);
        for (auto& [code, d] : devices_) d.pending = 0;
    }

    // Fichier créé « maintenant » sur le Drive (par un autre appareil, par exemple).
    std::string add(FakeFile f) {
        std::lock_guard<std::mutex> lock(m);
        return addLocked(std::move(f));
    }
    size_t count(const std::string& mf, bool withTrashed = false) const {
        std::lock_guard<std::mutex> lock(m);
        size_t n = 0;
        for (const auto& [id, f] : files) {
            auto it = f.props.find("mf");
            if (it != f.props.end() && it->second == mf && (withTrashed || !f.trashed)) n++;
        }
        return n;
    }
    std::vector<FakeFile> find(const std::string& mf, const std::string& key = "") const {
        std::lock_guard<std::mutex> lock(m);
        std::vector<FakeFile> out;
        for (const auto& [id, f] : files) {
            auto t = f.props.find("mf");
            auto k = f.props.find("key");
            if (t == f.props.end() || t->second != mf || f.trashed) continue;
            if (!key.empty() && (k == f.props.end() || k->second != key)) continue;
            out.push_back(f);
        }
        return out;
    }

    bool send(const http::Request& req, http::Response& resp, std::string& err, const http::Sink& sink,
              const Progress& upload) override {
        resp = http::Response();
        // Corps de la requête, lu par morceaux comme le fait WinHTTP.
        std::string body = req.body;
        if (req.bodyReader) {
            body.clear();
            std::vector<char> buf(256 * 1024);
            while (body.size() < req.bodySize) {
                const size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), req.bodySize - body.size()));
                const long long got = req.bodyReader(buf.data(), want);
                if (got <= 0) {
                    err = "Unable to read the file to send";
                    return false;
                }
                body.append(buf.data(), static_cast<size_t>(got));
                if (upload) upload(body.size(), req.bodySize);
            }
        }
        std::lock_guard<std::mutex> lock(m);
        requests++;
        if (req.url.rfind("https://", 0) != 0) {
            err = "Invalid address (HTTPS only)";
            return false;
        }
        const size_t slash = req.url.find('/', 8);
        const std::string host = req.url.substr(8, slash == std::string::npos ? std::string::npos : slash - 8);
        std::string path = slash == std::string::npos ? "/" : req.url.substr(slash);
        std::string query;
        const size_t q = path.find('?');
        if (q != std::string::npos) {
            query = path.substr(q + 1);
            path = path.substr(0, q);
        }
        const auto params = detail::parsePairs(query);

        if (noAnswer > 0) {
            --noAnswer;
            err = "No Internet connection";
            return false;
        }
        if (busy > 0) {
            --busy;
            driveError(resp, 503, "backendError", "Backend Error");
            return true;
        }
        if (host == "oauth2.googleapis.com") return oauth(path, detail::parsePairs(body), resp);
        if (host != "www.googleapis.com") {
            err = "unknown host";
            return false;
        }
        const std::string auth = detail::headerOf(req, "Authorization");
        if (auth.rfind("Bearer ", 0) != 0 || !accessTokens.count(auth.substr(7))) {
            driveError(resp, 401, "authError", "Invalid Credentials");
            return true;
        }
        if (path == "/upload/drive/v3/files") return uploadRoute(req, params, body, resp, err);
        if (path.rfind("/upload/drive/v3/files/", 0) == 0) return replaceContent(req, path.substr(23), params, body, resp);
        if (path == "/drive/v3/about") {
            reply(resp, 200, "{\"user\":{\"emailAddress\":" + json::quote(email) + "}}");
            return true;
        }
        if (path == "/drive/v3/files" && req.method == "GET") return listFiles(params, resp);
        if (path == "/drive/v3/files" && req.method == "POST") {
            createFrom(body, "", false, resp);
            return true;
        }
        if (path.rfind("/drive/v3/files/", 0) == 0) {
            const std::string id = path.substr(16);
            auto it = files.find(id);
            if (it == files.end()) {
                driveError(resp, 404, "notFound", "File not found: " + id);
                return true;
            }
            FakeFile& f = it->second;
            if (req.method == "GET" && params.count("alt") && params.at("alt") == "media") {
                return download(f, sink, resp, err);
            }
            if (req.method == "GET") {
                reply(resp, 200, fileJson(f).dump());
                return true;
            }
            if (req.method == "PATCH") {
                json::Value v;
                std::string perr;
                if (!json::parse(body, v, perr) || !v.isObject()) {
                    driveError(resp, 400, "parseError", "Parse Error");
                    return true;
                }
                if (v.has("name")) f.name = v["name"].str();
                if (v.has("description")) f.description = v["description"].str();
                for (const auto& [k, val] : v["appProperties"].members()) {
                    if (val.isNull()) f.props.erase(k);
                    else f.props[k] = val.str();
                }
                if (v.has("trashed")) setTrashed(f.id, v["trashed"].boolean());
                if (params.count("addParents") && params.count("removeParents") && f.parent == params.at("removeParents")) {
                    f.parent = params.at("addParents");
                }
                reply(resp, 200, fileJson(files[id]).dump());
                return true;
            }
            if (req.method == "DELETE") {
                eraseTree(id);
                reply(resp, 204);
                return true;
            }
        }
        driveError(resp, 400, "badRequest", "Unknown request");
        return true;
    }

private:
    struct Device {
        int pending = 0;
        bool slowed = false;
    };
    struct Session {
        std::string meta;
        uint64_t size = 0;
        std::string data;
        std::string fileId;
    };
    std::map<std::string, Device> devices_;
    std::map<std::string, Session> sessions_;
    int next_ = 0;
    int clock_ = 0;

    static void reply(http::Response& r, int status, const std::string& body = "") {
        r.status = status;
        r.body = body;
    }
    static void driveError(http::Response& r, int status, const std::string& reason, const std::string& message) {
        reply(r, status,
              "{\"error\":{\"code\":" + std::to_string(status) + ",\"message\":" + json::quote(message) +
                  ",\"errors\":[{\"reason\":" + json::quote(reason) + "}]}}");
    }
    static void oauthError(http::Response& r, int status, const std::string& error) {
        reply(r, status, "{\"error\":" + json::quote(error) + ",\"error_description\":\"test\"}");
    }

    std::string newId(const char* prefix) { return std::string(prefix) + std::to_string(++next_) + "_Ab-c"; }

    std::string now() {  // horloge de Google : toujours croissante
        const int t = clock_++;
        char buf[40];
        std::snprintf(buf, sizeof(buf), "2026-12-08T%02d:%02d:%02d.000Z", 10 + t / 3600, (t / 60) % 60, t % 60);
        return buf;
    }

    std::string addLocked(FakeFile f) {
        if (f.id.empty()) f.id = newId("id");
        if (f.created.empty()) f.created = now();
        const std::string id = f.id;
        files[id] = std::move(f);
        return id;
    }

    json::Value fileJson(const FakeFile& f) const {
        json::Value v = json::Value::object();
        v.set("id", f.id);
        v.set("name", f.name);
        if (!f.parent.empty()) {
            json::Value parents = json::Value::array();
            parents.push(f.parent);
            v.set("parents", std::move(parents));
        }
        v.set("mimeType", f.mime);
        if (f.mime != kFolderMime) v.set("size", std::to_string(f.content.size()));
        v.set("createdTime", f.created);
        v.set("modifiedTime", f.created);
        if (!f.description.empty()) v.set("description", f.description);
        if (!f.props.empty()) {
            json::Value p = json::Value::object();
            for (const auto& [k, val] : f.props) p.set(k, val);
            v.set("appProperties", std::move(p));
        }
        return v;
    }

    void setTrashed(const std::string& id, bool trashed) {  // le contenu d'un dossier suit
        files[id].trashed = trashed;
        for (auto& [childId, f] : files) {
            if (f.parent == id) setTrashed(childId, trashed);
        }
    }
    void eraseTree(const std::string& id) {
        std::vector<std::string> children;
        for (const auto& [childId, f] : files) {
            if (f.parent == id) children.push_back(childId);
        }
        for (const auto& c : children) eraseTree(c);
        files.erase(id);
    }

    bool oauth(const std::string& path, const std::map<std::string, std::string>& form, http::Response& resp) {
        auto get = [&form](const char* k) {
            auto it = form.find(k);
            return it == form.end() ? std::string() : it->second;
        };
        if (path == "/revoke") {
            revoked.push_back(get("token"));
            refreshTokens.erase(get("token"));
            reply(resp, 200, "{}");
            return true;
        }
        if (get("client_id") != kTestClient.id) {
            oauthError(resp, 401, "invalid_client");
            return true;
        }
        if (path == "/device/code") {
            if (get("scope") != google::kScope) {
                oauthError(resp, 400, "invalid_scope");
                return true;
            }
            const std::string code = newId("dc");
            devices_[code].pending = pendingPolls;
            reply(resp, 200,
                  "{\"device_code\":" + json::quote(code) +
                      ",\"user_code\":\"ABCD-EFGH\",\"expires_in\":1800,\"interval\":1,\"verification_url\":" +
                      json::quote(verificationUrl) + "}");
            return true;
        }
        if (path != "/token") {
            oauthError(resp, 404, "not_found");
            return true;
        }
        if (get("client_secret") != kTestClient.secret) {
            oauthError(resp, 401, "invalid_client");
            return true;
        }
        const std::string grant = get("grant_type");
        if (grant == "urn:ietf:params:oauth:grant-type:device_code") {
            auto it = devices_.find(get("device_code"));
            if (it == devices_.end()) {
                oauthError(resp, 400, "invalid_grant");
                return true;
            }
            Device& d = it->second;
            if (d.pending > 0) {
                d.pending--;
                oauthError(resp, 428, "authorization_pending");
                return true;
            }
            if (slowDownOnce && !d.slowed) {
                d.slowed = true;
                oauthError(resp, 403, "slow_down");
                return true;
            }
            if (answer == Answer::Deny) {
                oauthError(resp, 403, "access_denied");
                return true;
            }
            if (answer == Answer::Expire) {
                oauthError(resp, 400, "expired_token");
                return true;
            }
            devices_.erase(it);
            const std::string refresh = newId("1//r");
            const std::string access = newId("ya29.a");
            refreshTokens.insert(refresh);
            accessTokens.insert(access);
            lastRefresh = refresh;
            const char* scope = answer == Answer::NoDriveScope ? "openid" : google::kScope;
            reply(resp, 200,
                  "{\"access_token\":" + json::quote(access) + ",\"expires_in\":3599,\"refresh_token\":" +
                      json::quote(refresh) + ",\"scope\":" + json::quote(scope) + ",\"token_type\":\"Bearer\"}");
            return true;
        }
        if (grant == "refresh_token") {
            if (!refreshTokens.count(get("refresh_token"))) {
                oauthError(resp, 400, "invalid_grant");
                return true;
            }
            refreshes++;
            const std::string access = newId("ya29.a");
            accessTokens.insert(access);
            reply(resp, 200,
                  "{\"access_token\":" + json::quote(access) + ",\"expires_in\":3599,\"scope\":" +
                      json::quote(google::kScope) + ",\"token_type\":\"Bearer\"}");
            return true;
        }
        oauthError(resp, 400, "unsupported_grant_type");
        return true;
    }

    bool listFiles(const std::map<std::string, std::string>& params, http::Response& resp) {
        auto qi = params.find("q");
        const std::string q = qi == params.end() ? "" : qi->second;
        // Filtres « appProperties has { key='k' and value='v' } », reliés par « or ».
        std::vector<std::pair<std::string, std::string>> wanted;
        const std::string marker = "appProperties has { key='";
        for (size_t k = q.find(marker); k != std::string::npos; k = q.find(marker, k + 1)) {
            const size_t kEnd = q.find('\'', k + marker.size());
            const size_t v = q.find("value='", kEnd);
            const size_t vEnd = q.find('\'', v + 7);
            wanted.emplace_back(q.substr(k + marker.size(), kEnd - k - marker.size()), q.substr(v + 7, vEnd - v - 7));
        }
        const bool liveOnly = q.find("trashed = false") != std::string::npos;
        std::vector<const FakeFile*> match;
        for (const auto& [id, f] : files) {
            if (liveOnly && f.trashed) continue;
            const bool hit = wanted.empty() || std::any_of(wanted.begin(), wanted.end(), [&f](const auto& kv) {
                                 auto it = f.props.find(kv.first);
                                 return it != f.props.end() && it->second == kv.second;
                             });
            if (hit) match.push_back(&f);
        }
        auto pt = params.find("pageToken");
        const size_t start = pt == params.end() ? 0 : static_cast<size_t>(std::stoul(pt->second));
        const size_t end = std::min(match.size(), start + pageSize);
        json::Value list = json::Value::array();
        for (size_t i = start; i < end; ++i) list.push(fileJson(*match[i]));
        json::Value v = json::Value::object();
        v.set("files", std::move(list));
        if (end < match.size()) v.set("nextPageToken", std::to_string(end));
        reply(resp, 200, v.dump());
        return true;
    }

    // Nouveau contenu d'un fichier existant (PATCH multipart) : même identifiant, même dossier.
    bool replaceContent(const http::Request& req, const std::string& id, const std::map<std::string, std::string>& params,
                        const std::string& body, http::Response& resp) {
        auto type = params.find("uploadType");
        auto it = files.find(id);
        if (req.method != "PATCH" || type == params.end() || type->second != "multipart") {
            driveError(resp, 400, "badRequest", "Unknown upload");
            return true;
        }
        if (it == files.end() || it->second.trashed) {
            driveError(resp, 404, "notFound", "File not found: " + id);
            return true;
        }
        std::string meta, content;
        json::Value v;
        std::string perr;
        if (!parseMultipart(detail::headerOf(req, "Content-Type"), body, meta, content) || !json::parse(meta, v, perr) ||
            !v.isObject()) {
            driveError(resp, 400, "badContent", "Malformed multipart body");
            return true;
        }
        FakeFile& f = it->second;
        if (v.has("name")) f.name = v["name"].str();
        for (const auto& [k, val] : v["appProperties"].members()) {
            if (val.isNull()) f.props.erase(k);
            else f.props[k] = val.str();
        }
        f.content = std::move(content);
        uploads++;
        reply(resp, 200, fileJson(f).dump());
        return true;
    }

    // Nouveau fichier d'après sa description JSON (et son contenu).
    std::string createFrom(const std::string& metaText, std::string content, bool hasContent, http::Response& resp) {
        json::Value v;
        std::string perr;
        if (!json::parse(metaText, v, perr) || !v.isObject()) {
            driveError(resp, 400, "parseError", "Parse Error");
            return "";
        }
        FakeFile f;
        f.name = v["name"].str("Untitled");
        f.mime = v["mimeType"].str(hasContent ? "application/octet-stream" : "");
        f.parent = v["parents"][size_t{0}].str();
        if (!f.parent.empty() && !files.count(f.parent)) {
            driveError(resp, 404, "notFound", "File not found: " + f.parent);
            return "";
        }
        f.description = v["description"].str();
        for (const auto& [k, val] : v["appProperties"].members()) f.props[k] = val.str();
        f.content = std::move(content);
        const std::string id = addLocked(std::move(f));
        if (hasContent) uploads++;
        reply(resp, 200, fileJson(files[id]).dump());
        return id;
    }

    bool uploadRoute(const http::Request& req, const std::map<std::string, std::string>& params,
                     const std::string& body, http::Response& resp, std::string& err) {
        auto type = params.find("uploadType");
        if (req.method == "POST" && type != params.end() && type->second == "multipart") {
            std::string meta, content;
            if (!parseMultipart(detail::headerOf(req, "Content-Type"), body, meta, content)) {
                driveError(resp, 400, "badContent", "Malformed multipart body");
                return true;
            }
            createFrom(meta, std::move(content), true, resp);
            return true;
        }
        if (req.method == "POST" && type != params.end() && type->second == "resumable") {
            const std::string sid = newId("s");
            Session& s = sessions_[sid];
            s.meta = body;
            s.size = std::stoull(detail::headerOf(req, "X-Upload-Content-Length"));
            reply(resp, 200);
            resp.headers.emplace_back("location", badLocation
                                                      ? "https://evil.example/upload?upload_id=" + sid
                                                      : "https://www.googleapis.com/upload/drive/v3/files?uploadType="
                                                        "resumable&upload_id=" + sid);
            return true;
        }
        auto sid = params.find("upload_id");
        if (req.method != "PUT" || sid == params.end()) {
            driveError(resp, 400, "badRequest", "Unknown upload");
            return true;
        }
        if (expireSession > 0) {
            --expireSession;
            sessions_.erase(sid->second);
        }
        auto it = sessions_.find(sid->second);
        if (it == sessions_.end()) {
            driveError(resp, 404, "notFound", "Upload session not found");
            return true;
        }
        Session& s = it->second;
        const std::string range = detail::headerOf(req, "Content-Range");
        auto state = [&] {
            if (!s.fileId.empty()) {
                reply(resp, 200, fileJson(files[s.fileId]).dump());
                return;
            }
            reply(resp, 308);
            if (!s.data.empty()) resp.headers.emplace_back("range", "bytes=0-" + std::to_string(s.data.size() - 1));
        };
        if (range == "bytes */" + std::to_string(s.size)) {
            state();
            return true;
        }
        unsigned long long a = 0, b = 0, total = 0;
        if (std::sscanf(range.c_str(), "bytes %llu-%llu/%llu", &a, &b, &total) != 3 || a != s.data.size() ||
            b + 1 - a != body.size() || total != s.size) {
            driveError(resp, 400, "badRequest", "Bad Content-Range: " + range);
            return true;
        }
        if (cutUpload > 0) {  // coupure : Google garde ce qu'il a reçu, par blocs de 256 Kio
            --cutUpload;
            s.data.append(body.substr(0, (body.size() / 2) / (256 * 1024) * (256 * 1024)));
            err = "Connection lost";
            return false;
        }
        s.data += body;
        chunks++;
        if (s.data.size() == s.size) {
            s.fileId = createFrom(s.meta, s.data, true, resp);
            return true;
        }
        state();
        return true;
    }

    static bool parseMultipart(const std::string& type, const std::string& body, std::string& meta,
                               std::string& content) {
        const std::string key = "boundary=";
        const size_t b = type.find(key);
        if (type.rfind("multipart/related;", 0) != 0 || b == std::string::npos) return false;
        const std::string boundary = type.substr(b + key.size());
        const std::string first = "--" + boundary + "\r\n";
        if (body.rfind(first, 0) != 0) return false;
        const size_t h1 = body.find("\r\n\r\n", first.size());
        if (h1 == std::string::npos || body.substr(first.size(), h1 - first.size()).find("application/json") ==
                                           std::string::npos) {
            return false;
        }
        const std::string sep = "\r\n--" + boundary + "\r\n";
        const size_t metaEnd = body.find(sep, h1 + 4);
        if (metaEnd == std::string::npos) return false;
        meta = body.substr(h1 + 4, metaEnd - h1 - 4);
        const size_t h2 = body.find("\r\n\r\n", metaEnd + sep.size());
        const std::string tail = "\r\n--" + boundary + "--\r\n";
        if (h2 == std::string::npos || body.size() < h2 + 4 + tail.size() ||
            body.compare(body.size() - tail.size(), tail.size(), tail) != 0) {
            return false;
        }
        content = body.substr(h2 + 4, body.size() - tail.size() - h2 - 4);
        return true;
    }

    bool download(const FakeFile& f, const http::Sink& sink, http::Response& resp, std::string& err) {
        reply(resp, 200);
        if (!sink) {
            resp.body = f.content;
            return true;
        }
        size_t end = f.content.size();
        const bool cut = cutDownload > 0;
        if (cut) {
            --cutDownload;
            end /= 2;
        }
        for (size_t pos = 0; pos < end; pos += 64 * 1024) {
            const size_t n = std::min<size_t>(64 * 1024, end - pos);
            if (!sink(f.content.data() + pos, n)) {
                err = "Transfer cancelled";
                return false;
            }
        }
        if (cut) {
            err = "Connection lost";
            return false;
        }
        return true;
    }
};

}  // namespace sb::pc::testing
