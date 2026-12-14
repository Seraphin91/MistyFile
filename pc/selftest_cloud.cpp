#include "selftest_cloud.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

#include "cloud.hpp"
#include "cloud_model.hpp"
#include "controller.hpp"
#include "fake_google.hpp"
#include "fake_wire.hpp"
#include "fs_tree.hpp"
#include "google.hpp"
#include "http.hpp"
#include "http1.hpp"
#include "i18n.hpp"
#include "json.hpp"
#include "miniz.h"
#include "pc_util.hpp"
#include "png.hpp"
#include "protocol.hpp"
#include "zip.hpp"

// La condition est évaluée avant le message, qui cite souvent l'erreur qu'elle vient de produire.
// CHECK(cond, "quoi") ou CHECK(cond, "quoi", err) : err n'est affiché qu'en cas d'échec
// (après une réussite, il peut rester celui d'un test précédent).
#define CHECK(cond, ...)                                  \
    do {                                                  \
        const bool checkOk_ = (cond);                     \
        check(checkOk_, checkWhat(checkOk_, __VA_ARGS__)); \
    } while (0)

namespace sb::selftest {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using model::SyncMode;
using model::Verdict;
using AccountState = pc::GoogleAccount::State;

using pc::testing::FakeGoogle;
using pc::testing::kFolderMime;
const google::ClientId& kClient = pc::testing::kTestClient;
constexpr const char* kOtherRefresh = "1//autre-appareil";

// ---------------------------------------------------------------- Petits outils

std::string checkWhat(bool, std::string what) { return what; }
std::string checkWhat(bool ok, std::string what, const std::string& err) {
    if (!ok) what += " (" + (err.empty() ? std::string("aucune erreur") : err) + ")";
    return what;
}

std::string randomBytes(size_t n, unsigned seed) {
    std::mt19937 rng(seed);
    std::string s(n, '\0');
    for (auto& c : s) c = static_cast<char>(rng() & 0xFF);
    return s;
}

void writeFile(const fs::path& p, const std::string& data) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string treeHash(const fs::path& dir) {
    Sha256::Digest d{};
    std::vector<Entry> entries;
    std::string err;
    if (!pc::hashDir(dir, d, entries, err)) return "erreur : " + err;
    return Sha256::toHex(d);
}

bool sameTree(const fs::path& a, const fs::path& b) { return treeHash(a) == treeHash(b); }

bool emptyDir(const fs::path& dir) {
    std::error_code ec;
    return !fs::exists(dir, ec) || fs::is_empty(dir, ec);
}

// Dossier -> zip en mémoire (comme un envoi de MistyFile), avec l'empreinte de son contenu.
bool zipDir(const fs::path& dir, std::string& zip, std::string& hash, uint64_t& files, uint64_t& bytes,
            std::string& err) {
    pc::DirReader reader(dir);
    std::vector<Entry> entries;
    if (!reader.list(entries, err)) return false;
    files = bytes = 0;
    for (const auto& e : entries) {
        if (!e.isDir) {
            files++;
            bytes += e.size;
        }
    }
    zip.clear();
    const zip::WriteAt write = [&zip](uint64_t offset, const void* data, size_t len) {
        if (zip.size() < offset + len) zip.resize(static_cast<size_t>(offset + len));
        std::memcpy(&zip[static_cast<size_t>(offset)], data, len);
        return true;
    };
    uint64_t size = 0;
    Sha256::Digest d{};
    if (!zip::zipTree(reader, std::move(entries), write, size, d, err)) return false;
    zip.resize(static_cast<size_t>(size));
    hash = Sha256::toHex(d);
    return true;
}

zip::ReadAt readString(const std::string& data) {
    return [&data](uint64_t offset, void* out, size_t len) -> size_t {
        if (offset >= data.size()) return 0;
        const size_t n = std::min<size_t>(len, data.size() - static_cast<size_t>(offset));
        std::memcpy(out, data.data() + offset, n);
        return n;
    };
}

bool unzipTo(const std::string& zip, const fs::path& dir, std::string& hash, std::string& err,
             const zip::Limits& limits = zip::Limits()) {
    pc::DirWriter writer(dir, true);
    Sha256::Digest d{};
    const bool ok = zip::unzipTree(readString(zip), zip.size(), writer, d, err, nullptr, limits);
    hash = Sha256::toHex(d);
    return ok;
}

// Zip fabriqué à la main (noms piégés, doublons...).
std::string handZip(const std::vector<std::pair<std::string, std::string>>& items) {
    mz_zip_archive z{};
    if (!mz_zip_writer_init_heap(&z, 0, 0)) return "";
    for (const auto& [name, data] : items) {
        mz_zip_writer_add_mem(&z, name.c_str(), data.data(), data.size(), MZ_NO_COMPRESSION);
    }
    void* buf = nullptr;
    size_t size = 0;
    std::string out;
    if (mz_zip_writer_finalize_heap_archive(&z, &buf, &size)) out.assign(static_cast<const char*>(buf), size);
    mz_zip_writer_end(&z);
    if (buf) mz_free(buf);
    return out;
}


// ---------------------------------------------------------------- JSON

void testJson(const Check& check) {
    std::cout << "Google Drive : lecteur JSON" << std::endl;
    json::Value v;
    std::string err;
    const bool ok = json::parse(
        "{\"a\":1,\"b\":[true,false,null],\"c\":\"x\\u00e9\\n\\\"\",\"d\":{\"e\":-1.5e2},\"size\":\"1234\"}", v, err);
    CHECK(ok && v["a"].integer() == 1 && v["b"].items().size() == 3 && v["b"][size_t{0}].boolean() &&
              v["c"].str() == "x\xC3\xA9\n\"" && v["d"]["e"].number() == -150.0 && v["size"].integer() == 1234,
          "objets, tableaux, nombres, textes et \\u lus", err);
    CHECK(json::parse("\"\\ud83d\\ude00\"", v, err) && v.str() == "\xF0\x9F\x98\x80", "caractere hors BMP (paire \\u)");
    CHECK(!json::parse("\"\\ud83d\"", v, err) && !json::parse("\"\\ude00x\"", v, err), "paire \\u incomplete refusee");
    CHECK(!json::parse("{} x", v, err) && !json::parse("{\"a\":}", v, err) && !json::parse("[1,]", v, err) &&
              !json::parse("", v, err),
          "texte invalide refuse");
    CHECK(!json::parse(std::string(100, '[') + std::string(100, ']'), v, err), "imbrication trop profonde refusee");
    CHECK(v["absent"]["encore"][size_t{3}].str("repli") == "repli", "valeur absente : repli, sans plantage");
    json::Value o = json::Value::object();
    o.set("nom", "Jeu \"special\"\n\x01");
    o.set("n", 42);
    o.set("nom", "remplace");
    json::Value back;
    CHECK(json::parse(o.dump(), back, err) && back["nom"].str() == "remplace" && back["n"].integer() == 42 &&
              o.members().size() == 2,
          "ecriture puis relecture identiques (cle remplacee)");
    CHECK(json::quote("a\"b\\c\x01") == "\"a\\\"b\\\\c\\u0001\"", "caracteres speciaux echappes");
}

// ---------------------------------------------------------------- Zip

void testZip(const fs::path& work, const Check& check) {
    std::cout << "Google Drive : zip" << std::endl;
    const fs::path src = work / "zip-src";
    writeFile(src / "slot0.sav", randomBytes(200000, 1));
    writeFile(src / "data" / "options.ini", "volume=7\n");
    writeFile(src / "data" / "sub" / "vide.bin", "");
    writeFile(src / pc::pathFromUtf8("\xC3\xA9t\xC3\xA9.sav"), "accents");
    fs::create_directories(src / "dossier vide");
    std::string zip, hash, err;
    uint64_t files = 0, bytes = 0;
    CHECK(zipDir(src, zip, hash, files, bytes, err) && files == 4 && bytes == 200000 + 9 + 0 + 7,
          "save mise en zip", err);
    CHECK(hash == treeHash(src), "empreinte du zip = empreinte du dossier (meme calcul partout)");
    CHECK(zip.size() < 200000 + 2000, "zip compact (" + std::to_string(zip.size()) + " octets)");

    const fs::path dst = work / "zip-dst";
    std::string got;
    CHECK(unzipTo(zip, dst, got, err) && got == hash && sameTree(src, dst), "zip relu : contenu identique", err);
    CHECK(fs::is_directory(dst / "dossier vide"), "dossier vide garde");

    // Zips piégés : rien ne doit sortir du dossier, rien ne doit être écrit.
    struct Trap {
        const char* what;
        std::vector<std::pair<std::string, std::string>> items;
        zip::Limits limits;
    };
    zip::Limits few;
    few.maxEntries = 2;
    zip::Limits small;
    small.maxBytes = 100;
    const std::vector<Trap> traps = {
        {"chemin qui remonte (../)", {{"../evil.txt", "x"}}, {}},
        {"chemin qui remonte au milieu", {{"a/../../evil.txt", "x"}}, {}},
        {"fichier en double", {{"a.sav", "1"}, {"a.sav", "2"}}, {}},
        {"fichier et dossier du meme nom", {{"a", "1"}, {"a/b", "2"}}, {}},
        {"trop de fichiers", {{"1", "a"}, {"2", "b"}, {"3", "c"}}, few},
        {"contenu trop gros", {{"gros.bin", std::string(1000, 'x')}}, small},
        {"programme (.exe)", {{"save.dat", "ok"}, {"run.exe", "MZ"}}, {}},
        {"script cache dans un dossier", {{"data/x.ps1", "Remove-Item"}}, {}},
    };
    int n = 0;
    for (const auto& t : traps) {
        const fs::path out = work / ("zip-trap-" + std::to_string(n++));
        std::string h, why;
        const std::string z = handZip(t.items);
        const bool refused = !z.empty() && !unzipTo(z, out, h, why, t.limits);
        CHECK(refused && !fs::exists(work / "evil.txt") && !fs::exists(out / "run.exe") &&
                  !fs::exists(out / "data" / "x.ps1"),
              std::string("zip piege refuse : ") + t.what + " (" + why + ")");
    }
    // Contenu abîmé (un octet changé) : la vérification CRC le voit.
    std::string damaged = handZip({{"save.dat", randomBytes(5000, 2)}});
    damaged[30 + 8 + 100] = static_cast<char>(damaged[30 + 8 + 100] ^ 0x55);
    std::string h, why;
    CHECK(!unzipTo(damaged, work / "zip-damaged", h, why), "contenu abime refuse (" + why + ")");
    CHECK(!unzipTo(randomBytes(3000, 3), work / "zip-noise", h, why), "fichier qui n'est pas un zip refuse (" + why + ")");
    CHECK(!unzipTo(zip.substr(0, zip.size() / 2), work / "zip-half", h, why), "zip coupe refuse (" + why + ")");
}

// ---------------------------------------------------------------- Client HTTP/1.1 de la Switch

std::string rawAnswer(const std::string& status, const std::string& headers, const std::string& body) {
    return "HTTP/1.1 " + status + "\r\n" + headers + "\r\n" + body;
}

void testHttp1(const Check& check) {
    std::cout << "Client HTTPS de la Switch (HTTP/1.1)" << std::endl;
    using pc::testing::Scripted;
    http::Url url;
    CHECK(http::parseHttpsUrl("https://WWW.GoogleApis.com:8443/a?b=1#frag", url) && url.host == "www.googleapis.com" &&
              url.port == 8443 && url.target == "/a?b=1" && http::parseHttpsUrl("https://example.com?x=1", url) &&
              url.target == "/?x=1" && url.port == 443,
          "adresse decoupee (hote en minuscules, port, chemin)");
    CHECK(!http::parseHttpsUrl("http://example.com/", url) && !http::parseHttpsUrl("https://user@example.com/", url) &&
              !http::parseHttpsUrl("https://example.com:99999/", url) && !http::parseHttpsUrl("https://exa mple.com/", url) &&
              !http::parseHttpsUrl("https://exa_mple.com/", url) && !http::parseHttpsUrl("https:///x", url),
          "adresses refusees : non chiffree, identifiants, port faux, caracteres interdits");

    std::string err;
    http::Response resp;
    auto get = [](const std::string& u) {
        http::Request r;
        r.url = u;
        return r;
    };
    {
        Scripted s({rawAnswer("200 OK", "Content-Length: 5\r\nX-Name:  valeur \r\n", "hello")});
        http::Http1Client c("Agent/1", s.connector());
        http::Request req = get("https://example.com/a?b=1");
        req.headers = {{"Authorization", "Bearer t"}};
        CHECK(c.send(req, resp, err) && resp.status == 200 && resp.body == "hello" && resp.header("x-name") == "valeur" &&
                  s.targets.size() == 1 && s.targets[0] == "example.com:443" &&
                  s.requests[0] ==
                      "GET /a?b=1 HTTP/1.1\r\nHost: example.com\r\nUser-Agent: Agent/1\r\nAccept-Encoding: identity\r\n"
                      "Connection: close\r\nAuthorization: Bearer t\r\n\r\n",
              "lecture simple, reponse lue octet par octet", err);
    }
    {
        Scripted s({rawAnswer("201 Created", "Content-Length: 2\r\n", "ok")});
        http::Http1Client c("A", s.connector());
        http::Request req = get("https://example.com:8443/up");
        req.method = "POST";
        req.body = "hello";
        uint64_t done = 0, total = 0;
        CHECK(c.send(req, resp, err, nullptr, [&](uint64_t d, uint64_t t) { done = d, total = t; }) &&
                  resp.status == 201 && s.requests[0].find("Host: example.com:8443\r\n") != std::string::npos &&
                  s.requests[0].find("Content-Length: 5\r\n") != std::string::npos &&
                  s.requests[0].size() > 9 && s.requests[0].compare(s.requests[0].size() - 9, 9, "\r\n\r\nhello") == 0 &&
                  done == 5 && total == 5,
              "envoi : longueur annoncee, corps et avancement", err);
        const std::string big = randomBytes(300000, 11);
        req.body.clear();
        req.bodySize = big.size();
        req.bodyReader = [&, pos = size_t(0)](void* buf, size_t len) mutable -> long long {
            const size_t n = std::min<size_t>({len, big.size() - pos, 777});  // lectures courtes
            std::memcpy(buf, big.data() + pos, n);
            pos += n;
            return static_cast<long long>(n);
        };
        CHECK(c.send(req, resp, err) && s.requests[1].size() > big.size() &&
                  s.requests[1].compare(s.requests[1].size() - big.size(), big.size(), big) == 0,
              "gros envoi lu par petits bouts : corps intact", err);
        req.bodyReader = [](void*, size_t) -> long long { return -1; };
        CHECK(!c.send(req, resp, err) && !err.empty(), "fichier a envoyer illisible : arret (" + err + ")");
    }
    {
        const std::string chunked = rawAnswer("100 Continue", "", "") +
                                    rawAnswer("200 OK", "Transfer-Encoding: Chunked\r\n",
                                              "5;ext=\"x\"\r\nhello\r\n1\r\n \r\n5\r\nworld\r\n0\r\nX-Fin: 1\r\n\r\n");
        Scripted s({chunked});
        http::Http1Client c("A", s.connector());
        CHECK(c.send(get("https://example.com/"), resp, err) && resp.status == 200 && resp.body == "hello world",
              "reponse par morceaux (extensions, fin d'en-tetes), 100 Continue saute", err);
    }
    {
        Scripted s({rawAnswer("200 OK", "", "jusqu'a la fermeture")});
        http::Http1Client c("A", s.connector());
        CHECK(c.send(get("https://example.com/"), resp, err) && resp.body == "jusqu'a la fermeture",
              "reponse sans longueur : lue jusqu'a la fermeture", err);
        s.failAtEnd = true;
        CHECK(!c.send(get("https://example.com/"), resp, err), "connexion coupee au lieu d'etre fermee : erreur");
    }
    auto refused = [&](const std::string& answer, const std::string& what) {
        Scripted s({answer}, 4096);
        http::Http1Client c("A", s.connector());
        CHECK(!c.send(get("https://example.com/"), resp, err) && !err.empty(), what + " (" + err + ")");
    };
    refused(rawAnswer("200 OK", "Content-Length: 10\r\n", "court"), "reponse plus courte qu'annoncee : refusee");
    refused(rawAnswer("200 OK", "Transfer-Encoding: chunked\r\n", "zz\r\nhello\r\n0\r\n\r\n"), "taille de morceau fausse : refusee");
    refused(rawAnswer("200 OK", "Transfer-Encoding: chunked\r\n", "5\r\nhelloXX0\r\n\r\n"), "morceau mal termine : refuse");
    refused(rawAnswer("200 OK", "Transfer-Encoding: gzip, chunked\r\n", "0\r\n\r\n"), "codage inconnu : refuse");
    refused(rawAnswer("200 OK", "Content-Encoding: gzip\r\nContent-Length: 1\r\n", "x"), "reponse compressee : refusee");
    refused(rawAnswer("200 OK", "Content-Length: 1\r\nContent-Length: 2\r\n", "xx"), "longueurs contradictoires : refusees");
    refused(rawAnswer("200 OK", "X-Long: " + std::string(70000, 'a') + "\r\n", ""), "en-tete geant : refuse");
    refused(rawAnswer("200 OK", "Content-Length: 99999999\r\n", ""), "reponse annoncee trop grosse : refusee d'emblee");
    refused("SSH-2.0-pas du http\r\n\r\n", "ce n'est pas du HTTP : refuse");
    refused(rawAnswer("101 Switching Protocols", "", ""), "changement de protocole : refuse");
    refused(rawAnswer("200 OK", "Pas-de-deux-points\r\n", ""), "en-tete sans deux-points : refuse");

    {
        const std::string data = randomBytes(200000, 12);
        Scripted s({rawAnswer("200 OK", "Content-Length: " + std::to_string(data.size()) + "\r\n", data),
                    rawAnswer("404 Not Found", "Content-Length: 9\r\n", "not found")},
                   3000);
        http::Http1Client c("A", s.connector());
        std::string sunk;
        auto sink = [&](const void* d, size_t n) {
            sunk.append(static_cast<const char*>(d), n);
            return true;
        };
        CHECK(c.send(get("https://example.com/"), resp, err, sink) && sunk == data && resp.body.empty(),
              "telechargement vers le Sink", err);
        sunk.clear();
        CHECK(c.send(get("https://example.com/"), resp, err, sink) && resp.status == 404 && resp.body == "not found" &&
                  sunk.empty(),
              "reponse d'erreur : gardee en memoire, pas envoyee au Sink", err);
        Scripted s2({rawAnswer("200 OK", "Content-Length: 5\r\n", "hello")});
        http::Http1Client c2("A", s2.connector());
        CHECK(!c2.send(get("https://example.com/"), resp, err, [](const void*, size_t) { return false; }),
              "Sink qui arrete : transfert annule (" + err + ")");
    }
    {
        Scripted s({rawAnswer("302 Found", "Location: /ici\r\nContent-Length: 0\r\n", ""),
                    rawAnswer("307 Temporary Redirect", "Location: https://autre.example/la?x=1\r\n", ""),
                    rawAnswer("200 OK", "Content-Length: 3\r\n", "fin")});
        http::Http1Client c("A", s.connector());
        http::Request req = get("https://example.com/depart");
        req.headers = {{"Authorization", "Bearer secret"}, {"X-Autre", "1"}};
        CHECK(c.send(req, resp, err) && resp.body == "fin" && s.targets.size() == 3 &&
                  s.targets[2] == "autre.example:443" && s.requests[1].find("GET /ici ") == 0 &&
                  s.requests[1].find("Authorization: Bearer secret") != std::string::npos &&
                  s.requests[2].find("GET /la?x=1 ") == 0 && s.requests[2].find("Authorization") == std::string::npos &&
                  s.requests[2].find("X-Autre: 1") != std::string::npos,
              "redirections suivies, autorisation jamais transmise a un autre hote", err);
    }
    {
        Scripted s({rawAnswer("302 Found", "Location: http://example.com/en-clair\r\n", "")});
        http::Http1Client c("A", s.connector());
        CHECK(!c.send(get("https://example.com/"), resp, err) && s.targets.size() == 1,
              "redirection vers une adresse non chiffree : refusee (" + err + ")");
        Scripted loop({rawAnswer("301 Moved", "Location: /encore\r\nContent-Length: 0\r\n", "")});
        http::Http1Client c2("A", loop.connector());
        CHECK(!c2.send(get("https://example.com/"), resp, err) &&
                  loop.targets.size() == static_cast<size_t>(http::Http1Client::kMaxRedirects) + 1,
              "redirections en boucle : arret (" + err + ")");
        Scripted put({rawAnswer("308 Resume Incomplete", "Range: bytes=0-9\r\nLocation: https://ailleurs.example/\r\nContent-Length: 0\r\n", "")});
        http::Http1Client c3("A", put.connector());
        http::Request req = get("https://example.com/upload");
        req.method = "PUT";
        req.body = "0123456789";
        CHECK(c3.send(req, resp, err) && resp.status == 308 && resp.header("range") == "bytes=0-9" &&
                  put.targets.size() == 1,
              "envoi : jamais redirige (le 308 de Google revient tel quel)", err);
    }
    {
        Scripted s({rawAnswer("200 OK", "Content-Length: 0\r\n", "")});
        http::Http1Client c("A", s.connector());
        http::Request req = get("https://example.com/");
        req.headers = {{"X-Test", "a\r\nX-Glisse: 1"}};
        const bool injected = c.send(req, resp, err);
        req.headers = {{"Host", "ailleurs.example"}};
        const bool host = c.send(req, resp, err);
        req.headers.clear();
        req.method = "GET /x";
        const bool method = c.send(req, resp, err);
        CHECK(!injected && !host && !method && s.targets.empty(),
              "en-tete piege, Host impose ou methode fausse : refuses avant toute connexion");
        s.refuse = true;
        CHECK(!c.send(get("https://example.com/"), resp, err) && err == "No Internet connection",
              "pas de connexion : l'erreur du transport est rendue");
    }
}

// ---------------------------------------------------------------- Connexion et Drive

void testGoogle(const Check& check, bool wire) {
    const std::string via = wire ? " (client HTTP/1.1 de la Switch)" : "";
    std::cout << "Google Drive : connexion a Google" << via << std::endl;
    FakeGoogle g;
    pc::testing::WireServer server(g);
    http::Http1Client h1("MistyFile-test", server.connector());
    http::Client& net = wire ? static_cast<http::Client&>(h1) : g;
    std::string err;
    google::DeviceCode code;
    CHECK(!google::requestDeviceCode(net, google::ClientId{}, code, err) && err.find("GOOGLE_CLOUD.md") != std::string::npos,
          "sans identifiant Google Cloud : explique quoi faire (" + err + ")");
    CHECK(!google::requestDeviceCode(net, google::ClientId{"999-x.apps.googleusercontent.com", "s"}, code, err) &&
              err.find("google_client.txt") != std::string::npos,
          "identifiant refuse par Google : message clair (" + err + ")");
    g.slowDownOnce = true;
    CHECK(google::requestDeviceCode(net, kClient, code, err) && code.userCode == "ABCD-EFGH" &&
              code.url == "https://www.google.com/device" && code.interval == 1,
          "code obtenu", err);
    google::Tokens tokens;
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Pending, "en attente de l'accord");
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::SlowDown,
          "Google demande de ralentir");
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Granted &&
              !tokens.access.empty() && !tokens.refresh.empty(),
          "accord donne : jetons recus", err);
    g.slowDownOnce = false;
    g.pendingPolls = 0;

    g.answer = FakeGoogle::Answer::Deny;
    google::requestDeviceCode(net, kClient, code, err);
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Denied,
          "connexion refusee sur la page de Google (" + err + ")");
    g.answer = FakeGoogle::Answer::Expire;
    google::requestDeviceCode(net, kClient, code, err);
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Expired,
          "code expire (" + err + ")");
    g.answer = FakeGoogle::Answer::NoDriveScope;
    google::requestDeviceCode(net, kClient, code, err);
    const size_t revokedBefore = g.revoked.size();
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Denied &&
              g.revoked.size() == revokedBefore + 1 && g.revoked.back() == g.lastRefresh,
          "case Google Drive decochee : refuse, autorisation rendue aussitot (" + err + ")");
    g.answer = FakeGoogle::Answer::Grant;
    g.verificationUrl = "https://evil.example/device";
    CHECK(google::requestDeviceCode(net, kClient, code, err) && code.url == "https://www.google.com/device",
          "page autre que Google : remplacee par google.com/device");
    g.verificationUrl = "https://www.google.com/device";
    g.noAnswer = 1;
    CHECK(google::pollDeviceCode(net, kClient, code.deviceCode, tokens, err) == google::Poll::Offline,
          "pas de reseau pendant l'attente : on redemande ensuite");

    std::cout << "Google Drive : acces au Drive" << via << std::endl;
    g.refreshTokens.insert("1//test");
    google::Drive drive(net, kClient, "1//test");
    std::string email;
    CHECK(drive.accountEmail(email, err) && email == g.email && g.refreshes == 1, "jeton d'acces obtenu, compte lu", err);
    g.accessTokens.clear();  // jeton d'accès expiré plus tôt que prévu
    CHECK(drive.accountEmail(email, err) && g.refreshes == 2, "jeton d'acces refuse : renouvele une fois, sans rien demander");
    g.busy = 1;
    CHECK(drive.accountEmail(email, err), "Google surcharge (503) : nouvel essai reussi");
    g.noAnswer = 1;
    CHECK(drive.accountEmail(email, err), "coupure reseau : nouvel essai reussi");

    // Liste paginée, identifiants douteux ignorés.
    g.pageSize = 2;
    for (int i = 0; i < 5; ++i) g.add({"", "f" + std::to_string(i), "", "text/plain", "", "", {{"mf", "test"}}, "x"});
    g.add({"bad id!", "piege", "", "text/plain", "", "", {{"mf", "test"}}, "x"});
    std::vector<google::File> list;
    CHECK(drive.list("appProperties has { key='mf' and value='test' }", list, err) && list.size() == 5,
          "liste en plusieurs pages, identifiant douteux ignore (" + std::to_string(list.size()) + ")", err);
    g.pageSize = 1000;

    // Envoi simple (multipart), puis par morceaux avec coupure, puis session perdue.
    google::File folder, file;
    CHECK(drive.createFolder("Dossier", "", "desc", {{"mf", "dir"}}, folder, err) && folder.folder, "dossier cree", err);
    const std::string small = randomBytes(100000, 5);
    CHECK(drive.upload("", "petit.zip", folder.id, "application/zip", {{"mf", "t"}, {"hash", "ab"}}, readString(small),
                       small.size(), file, err) &&
              g.files[file.id].content == small && g.files[file.id].props["hash"] == "ab" &&
              g.files[file.id].parent == folder.id && file.size == small.size(),
          "petit fichier envoye en une requete, proprietes comprises", err);
    const std::string big = randomBytes(20u * 1024 * 1024 + 12345, 6);
    uint64_t lastDone = 0, lastTotal = 0;
    const int chunksBefore = g.chunks;
    CHECK(drive.upload("", "gros.zip", folder.id, "application/zip", {{"mf", "t"}}, readString(big), big.size(), file,
                       err, [&](uint64_t done, uint64_t total) {
                           lastDone = done;
                           lastTotal = total;
                       }) &&
              g.files[file.id].content == big && g.chunks - chunksBefore == 2 && lastDone == big.size() &&
              lastTotal == big.size(),
          "gros fichier : envoye en morceaux de 16 Mo, avancement jusqu'au bout", err);
    g.cutUpload = 1;
    CHECK(drive.upload("", "gros1.zip", folder.id, "application/zip", {}, readString(big), big.size(), file, err) &&
              g.files[file.id].content == big,
          "coupure au milieu d'un morceau : Google dit ce qu'il a recu, l'envoi reprend de la", err);
    g.expireSession = 1;
    CHECK(drive.upload("", "gros2.zip", folder.id, "application/zip", {}, readString(big), big.size(), file, err) &&
              g.files[file.id].content == big,
          "session d'envoi perdue : nouvelle session, envoi complet", err);
    g.badLocation = true;
    CHECK(!drive.upload("", "gros3.zip", folder.id, "application/zip", {}, readString(big), big.size(), file, err),
          "adresse d'envoi hors de googleapis.com : refusee (" + err + ")");
    g.badLocation = false;

    // Téléchargement coupé : tout recommence proprement.
    std::string received;
    int restarts = 0;
    g.cutDownload = 1;
    const std::string bigId = file.id;
    CHECK(drive.download(
              bigId, [&](const void* d, size_t n) { received.append(static_cast<const char*>(d), n); return true; },
              [&] {
                  restarts++;
                  received.clear();
                  return true;
              },
              err) &&
              received == big && restarts == 1,
          "telechargement coupe : repris depuis le debut, contenu identique", err);

    // Renommer, corbeille, suppression.
    google::File renamed;
    const std::string desc = "nouvelle";
    CHECK(drive.update(folder.id, "Renomme", &desc, {{"extra", "1"}}, renamed, err) && renamed.name == "Renomme" &&
              renamed.description == "nouvelle" && renamed.props["mf"] == "dir" && renamed.props["extra"] == "1",
          "renomme, description et proprietes changees (les autres gardees)", err);
    CHECK(drive.trash(folder.id, err) && g.files[folder.id].trashed && g.files[bigId].trashed,
          "dossier mis a la corbeille avec son contenu");
    CHECK(drive.list("appProperties has { key='mf' and value='t' }", list, err) && list.empty(),
          "la corbeille n'apparait pas dans les listes");
    CHECK(drive.remove(bigId, err) && !g.files.count(bigId) && drive.remove(bigId, err),
          "suppression definitive (deja supprime : sans erreur)");
    CHECK(!drive.get("inexistant", renamed, err) && err.find("not found") != std::string::npos,
          "fichier introuvable : message clair (" + err + ")");

    // Autorisation retirée sur le compte Google.
    g.refreshTokens.clear();
    g.accessTokens.clear();
    CHECK(!drive.accountEmail(email, err) && drive.revoked(), "autorisation retiree : il faut se reconnecter (" + err + ")");
    if (wire) CHECK(server.malformed == 0 && server.connections > 0, "requetes HTTP/1.1 bien ecrites (" + std::to_string(server.connections) + " connexions)");
}

// ---------------------------------------------------------------- Rangement sur le Drive

agent::Location sdLoc(const std::string& path) {
    agent::Location loc;
    loc.kind = agent::Location::Kind::Sd;
    loc.path = path;
    return loc;
}

void testStore(const Check& check, bool wire) {
    std::cout << "Google Drive : rangement des saves" << (wire ? " (client HTTP/1.1 de la Switch)" : "") << std::endl;
    agent::Location off;
    off.kind = agent::Location::Kind::Official;
    off.titleId = "0100000000ABCD00";
    off.userId = "00112233445566778899AABBCCDDEEFF";
    agent::Location offLower = off;
    offLower.titleId = "0100000000abcd00";
    offLower.userId = "00112233445566778899aabbccddeeff";
    const std::string key = cloud::gameKey(sdLoc("sdmc:/switch/dusklight/saves"));
    CHECK(cloud::validKey(key) && key == cloud::gameKey(sdLoc("sdmc:/switch/Dusklight/saves")) &&
              cloud::gameKey(off) == cloud::gameKey(offLower) && cloud::gameKey(off) != key,
          "cle d'un jeu : la meme partout, majuscules comprises");

    cloud::GameMeta meta;
    meta.name = "Dusk: \"light\"/2";
    meta.loc = sdLoc("sdmc:/switch/dusklight/saves");
    cloud::GameMeta back;
    CHECK(cloud::metaFromJson(cloud::metaToJson(meta), back) && back.name == meta.name && back.loc.path == meta.loc.path,
          "fiche du jeu ecrite puis relue");
    CHECK(!cloud::metaFromJson("{\"mistyfile\":1,\"name\":\"x\",\"kind\":\"sd\",\"path\":\"sdmc:/../x\"}", back) &&
              !cloud::metaFromJson("{\"mistyfile\":1,\"kind\":\"official\",\"titleId\":\"zz\",\"userId\":\"1\"}", back) &&
              !cloud::metaFromJson("pas du json", back),
          "fiche douteuse refusee (chemin qui remonte, identifiants faux)");
    CHECK(cloud::fileName("Dusk: \"light\"/2") == "Dusk_ _light__2" && cloud::fileName(" .. ") == "Game",
          "noms de fichiers sans caracteres genants");

    FakeGoogle g;
    pc::testing::WireServer server(g);
    http::Http1Client h1("MistyFile-test", server.connector());
    http::Client& net = wire ? static_cast<http::Client&>(h1) : g;
    g.refreshTokens.insert("1//store");
    google::Drive drive(net, kClient, "1//store");
    cloud::Store store(drive);
    cloud::Snapshot snap;
    std::string err;
    CHECK(store.scan(snap, err) && snap.rootId.empty() && snap.games.empty(), "Drive vide", err);

    auto put = [&](const std::string& content, const std::string& hashChar) {
        cloud::SaveFile info;
        info.hash = std::string(64, hashChar[0]);
        info.zipSize = content.size();
        info.files = 2;
        info.bytes = 1234;
        info.date = "08/12/2026 12:00";
        info.from = "pc";
        info.device = "PC de test";
        return store.putSave(snap, key, meta, info, readString(content), err);
    };
    const std::string c1 = "contenu 1";
    CHECK(snap.keepFor(key) == cloud::kDefaultDriveKeep && snap.keepFor("") == cloud::kDefaultDriveKeep,
          "copies sur le Drive : 10 par defaut");
    CHECK(put(c1, "a") && g.count("root") == 1 && g.count("game") == 1 && g.count("save") == 1,
          "premier envoi : dossier MistyFile, dossier du jeu, save", err);
    CHECK(g.count("platform") == 1 && g.find("platform")[0].name == "switch" &&
              g.find("platform")[0].parent == g.find("root")[0].id && g.find("game")[0].parent == g.find("platform")[0].id,
          "rangement MistyFile/switch/<jeu>");
    {
        // Un autre appareil a lu le Drive vide avant ce premier envoi : il reprend les dossiers
        // MistyFile et switch créés entre-temps au lieu d'en créer d'autres.
        cloud::Snapshot stale;
        cloud::GameMeta otherMeta = meta;
        otherMeta.name = "Autre jeu";
        otherMeta.loc = sdLoc("sdmc:/switch/autrejeu/saves");
        const std::string otherKey = cloud::gameKey(otherMeta.loc);
        cloud::SaveFile info;
        info.hash = std::string(64, '3');
        info.zipSize = 5;
        info.files = 1;
        info.bytes = 5;
        info.from = "switch";
        CHECK(store.putSave(stale, otherKey, otherMeta, info, readString("autre"), err) && g.count("root") == 1 &&
                  g.count("platform") == 1 && g.find("game", otherKey).size() == 1 &&
                  g.find("game", otherKey)[0].parent == g.find("platform")[0].id,
              "envoi d'un appareil au Drive deja lu : dossiers MistyFile et switch repris, pas en double", err);
        std::lock_guard<std::mutex> lock(g.m);
        for (auto& [id, f] : g.files) {
            auto k = f.props.find("key");
            if (k != f.props.end() && k->second == otherKey) f.trashed = true;
        }
    }
    {
        const std::string oldKey = cloud::gameKey(sdLoc("sdmc:/switch/ancien/saves"));
        const std::string old = g.add({"", "Ancien", g.find("root")[0].id, kFolderMime, "", "", {{"mf", "game"}, {"key", oldKey}}, ""});
        cloud::Snapshot tidySnap;
        CHECK(store.scan(tidySnap, err) && (store.tidy(tidySnap), true) && g.files[old].parent == g.find("platform")[0].id &&
                  g.count("platform") == 1,
              "dossier de jeu d'avant la 0.7 range dans MistyFile/switch");
        g.files[old].trashed = true;
    }
    const auto folders = g.find("game");
    CHECK(!folders.empty() && folders[0].name == cloud::fileName(meta.name) &&
              cloud::metaFromJson(folders[0].description, back) && back.name == meta.name,
          "dossier du jeu nomme comme le jeu, fiche dans sa description");
    cloud::Snapshot fresh;
    CHECK(store.scan(fresh, err) && fresh.find(key) && fresh.find(key)->hasSave &&
              fresh.find(key)->save.hash == std::string(64, 'a') && fresh.find(key)->save.files == 2 &&
              fresh.find(key)->save.bytes == 1234 && fresh.find(key)->save.device == "PC de test" &&
              fresh.find(key)->hasMeta,
          "relu en une seule liste : empreinte, fichiers, taille, appareil", err);
    CHECK(!store.setKeep(snap, "", -1, err) && !store.setKeep(snap, "", cloud::kMaxDriveKeep + 1, err) &&
              !store.setKeep(snap, key, -2, err) && !store.setKeep(snap, std::string(64, '9'), 3, err) &&
              !store.setKeep(snap, "../x", 3, err),
          "copies sur le Drive : valeurs et jeux inconnus refuses");
    CHECK(store.setKeep(snap, "", 2, err) && g.find("root")[0].props["keep"] == "2" && snap.keepFor(key) == 2,
          "copies sur le Drive : reglage general enregistre sur le dossier MistyFile", err);
    CHECK(put("contenu 2", "b") && g.count("save") == 1 && g.count("old") == 1,
          "deuxieme envoi : l'ancienne save devient une ancienne version");
    const auto olds = g.find("old");
    CHECK(!olds.empty() && olds[0].name.find(cloud::fileName(meta.name) + " (2026-") == 0 && olds[0].content == c1,
          "ancienne version nommee avec sa date (" + (olds.empty() ? std::string() : olds[0].name) + ")");
    CHECK(put("contenu 3", "c") && put("contenu 4", "d") && g.count("save") == 1 && g.count("old") == 2,
          "au-dela du nombre de copies, la plus ancienne est supprimee");
    {
        // Réglage changé par un autre appareil : relu juste avant l'envoi.
        cloud::Snapshot other;
        CHECK(store.scan(other, err) && other.keep == 2 && other.find(key) && other.find(key)->keep == -1 &&
                  store.setKeep(other, "", 1, err) && store.setKeep(other, key, 3, err) &&
                  g.find("game")[0].props["keep"] == "3",
              "copies sur le Drive : reglages lus et changes par un autre appareil", err);
        CHECK(store.setKeep(other, key, -1, err) && put("contenu 4b", "f") && snap.keep == 1 &&
                  g.count("old") == 1,
              "copies sur le Drive : le nouveau reglage de l'autre appareil s'applique a l'envoi suivant");
        CHECK(store.setKeep(other, key, 0, err) && store.scan(other, err) && other.keepFor(key) == 0 &&
                  other.keepFor("") == 1,
              "copies sur le Drive : nombre propre au jeu prioritaire", err);
        const std::string rootId = g.find("root")[0].id;
        auto setRootKeep = [&](const char* value) {
            std::lock_guard<std::mutex> lock(g.m);
            g.files[rootId].props["keep"] = value;
        };
        setRootKeep("500");
        cloud::Snapshot bad;
        CHECK(store.scan(bad, err) && bad.keep == -1, "copies sur le Drive : valeur douteuse ignoree");
        setRootKeep("1");
    }
    CHECK(put("contenu 5", "e") && g.count("save") == 1 && g.count("old") == 0, "copies desactivees : aucune gardee");

    // Un autre appareil envoie entre la lecture du Drive et l'envoi : rien n'est écrasé.
    const std::string folderId = g.find("game")[0].id;
    g.add({"", "autre.zip", folderId, "application/zip", "", "",
           {{"mf", "save"}, {"key", key}, {"hash", std::string(64, 'f')}, {"from", "pc"}, {"dev", "Autre PC"}, {"files", "1"}, {"bytes", "5"}}, "autre"});
    const int uploadsBefore = g.uploads;
    CHECK(!put("contenu 6", "6") && err.find("another device") != std::string::npos && g.uploads == uploadsBefore,
          "envoi simultane d'un autre appareil : rien n'est envoye (" + err + ")");
    CHECK(snap.find(key) && snap.find(key)->save.hash == std::string(64, 'f'),
          "l'etat montre aussitot la save de l'autre appareil");
    CHECK(put("contenu 7", "7") && store.scan(fresh, err) && fresh.find(key)->save.hash == std::string(64, '7'),
          "apres relecture, l'envoi passe");

    // Deux dossiers pour le même jeu (créés en même temps) : le plus ancien compte.
    g.add({"", "Doublon", g.find("root")[0].id, kFolderMime, cloud::metaToJson(meta), "", {{"mf", "game"}, {"key", key}}, ""});
    CHECK(store.scan(fresh, err) && fresh.find(key)->folderId == folderId, "dossier en double : le plus ancien compte");

    // Dossier renommé à la main : retrouvé, puis renommé comme le jeu au prochain envoi.
    {
        std::lock_guard<std::mutex> lock(g.m);
        g.files[folderId].name = "Renomme a la main";
    }
    CHECK(store.scan(snap, err) && snap.find(key)->folderId == folderId, "dossier renomme : retrouve par sa cle");
    CHECK(put("contenu 8", "8") && g.files[folderId].name == cloud::fileName(meta.name),
          "au prochain envoi, le dossier reprend le nom du jeu");

    // Fiche abîmée : le jeu est vu, mais sans fiche.
    const std::string key2 = cloud::gameKey(sdLoc("sdmc:/switch/abime/saves"));
    const std::string bad = g.add({"", "Abime", "", kFolderMime, "pas du json", "", {{"mf", "game"}, {"key", key2}}, ""});
    g.add({"", "Abime.zip", bad, "application/zip", "", "", {{"mf", "save"}, {"key", key2}, {"hash", std::string(64, '1')}, {"files", "1"}, {"bytes", "1"}}, "z"});
    g.add({"", "sans-cle.zip", "", "application/zip", "", "", {{"mf", "save"}, {"key", "pas-une-cle"}}, "z"});
    CHECK(store.scan(fresh, err) && fresh.find(key2) && !fresh.find(key2)->hasMeta && fresh.find(key2)->hasSave &&
              fresh.games.size() == 2,
          "fiche abimee : signalee ; fichier a la cle douteuse ignore");

    // Image du jeu : une seule par jeu, remplacée sur place quand elle change.
    {
        const uint8_t red[4 * 4] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
        const uint8_t blue[4 * 4] = {0, 0, 255, 255, 0, 0, 255, 128, 0, 0, 255, 255, 0, 0, 255, 0};
        std::string png1, png2, got;
        CHECK(png::encode(2, 2, red, png1) && png::encode(2, 2, blue, png2) && png1 != png2, "images de test en PNG");
        CHECK(store.scan(snap, err) && store.putIcon(snap, key, meta, png1, err) && g.count("icon") == 1 &&
                  g.find("icon")[0].parent == folderId && g.find("icon")[0].mime == "image/png",
              "image envoyee dans le dossier du jeu", err);
        CHECK(store.scan(fresh, err) && fresh.find(key)->hasIcon && fresh.find(key)->icon.hash == cloud::iconHash(png1) &&
                  cloud::iconVersion(fresh.find(key)->icon.hash) != 0 && store.getIcon(fresh.find(key)->icon, got, err) &&
                  got == png1,
              "image relue : meme contenu, version non nulle", err);
        const int before = g.uploads;
        CHECK(store.putIcon(snap, key, meta, png1, err) && g.uploads == before, "meme image : rien n'est renvoye");
        const std::string iconId = g.find("icon")[0].id;
        CHECK(store.putIcon(snap, key, meta, png2, err) && g.count("icon") == 1 && g.find("icon")[0].id == iconId &&
                  store.scan(fresh, err) && fresh.find(key)->icon.hash == cloud::iconHash(png2) &&
                  cloud::iconVersion(cloud::iconHash(png2)) != cloud::iconVersion(cloud::iconHash(png1)) &&
                  store.getIcon(fresh.find(key)->icon, got, err) && got == png2,
              "image changee : remplacee sur place, nouvelle version", err);
        {
            std::lock_guard<std::mutex> lock(g.m);
            g.files[iconId].content[10] ^= 1;
        }
        CHECK(!store.getIcon(fresh.find(key)->icon, got, err) && err == tr("Damaged image on Google Drive"),
              "image modifiee sur le Drive : refusee (" + err + ")");
        CHECK(!store.putIcon(snap, key, meta, std::string(cloud::kMaxIconFile + 1, 'x'), err) &&
                  err == tr("Image too large"),
              "image trop grosse : pas envoyee");
        // Deux images (envoyées en même temps) : la plus récente compte.
        g.add({"", "icon.png", folderId, "image/png", "", "", {{"mf", "icon"}, {"key", key}, {"hash", cloud::iconHash(png1)}}, png1});
        CHECK(store.scan(fresh, err) && fresh.find(key)->icon.hash == cloud::iconHash(png1), "image en double : la plus recente compte");
    }

    // Corbeille : dossier et saves, même rangées ailleurs.
    g.add({"", "egare.zip", "", "application/zip", "", "", {{"mf", "old"}, {"key", key}, {"hash", std::string(64, '2')}, {"files", "1"}, {"bytes", "1"}}, "z"});
    CHECK(store.scan(snap, err) && store.trashGame(snap, key, err) && !snap.find(key) && store.scan(fresh, err) &&
              !fresh.find(key) && g.files[folderId].trashed,
          "jeu mis a la corbeille du Drive, saves rangees ailleurs comprises", err);
    if (wire) CHECK(server.malformed == 0 && server.connections > 0, "requetes HTTP/1.1 bien ecrites (" + std::to_string(server.connections) + " connexions)");
}

// ---------------------------------------------------------------- Mode Drive de l'app PC

// L'interface du PC, simulée : le test fait tourner la boucle de l'interface lui-même.
struct Ui {
    pc::Controller& ctl;
    pc::CloudModel* cm = nullptr;

    void pump() {
        ctl.tick();
        cm->tick();
    }
    bool waitFor(const std::function<bool()>& done, int timeoutMs = 20000) {
        const auto end = Clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            pump();
            if (done()) return true;
            if (Clock::now() > end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    // Tous les travaux finis (vérifié plusieurs fois de suite : les résultats arrivent par messages).
    bool settle(int timeoutMs = 60000) {
        int calm = 0;
        return waitFor(
            [&] {
                bool pending = cm->active();
                for (const auto& g : cm->games()) pending = pending || g.pending > 0;
                calm = pending ? 0 : calm + 1;
                return calm >= 5;
            },
            timeoutMs);
    }
    const model::GameInfo* game(const std::string& id) const {
        for (const auto& g : cm->games()) {
            if (g.id == id) return &g;
        }
        return nullptr;
    }
    const model::GameInfo* named(const std::string& name) const {
        for (const auto& g : cm->games()) {
            if (g.name == name) return &g;
        }
        return nullptr;
    }
    Verdict verdict(const std::string& id) const {
        const auto* g = game(id);
        return g ? g->verdict : Verdict::Error;
    }
    std::string driveHash(const std::string& id) const {
        const auto* g = game(id);
        return g ? g->lastHash : "?";
    }
};

// Liste du mode Google Drive telle qu'enregistrée (drive_games.json).
cloud::GameList savedList(const fs::path& dataDir) {
    cloud::GameList list;
    cloud::listFromJson(readFile(dataDir / cloud::kListFile), list);
    return list;
}

// Dossier des copies de sécurité d'un jeu ("<nom>_<id>"), "" s'il n'y en a pas.
fs::path backupDirOf(const fs::path& root, const std::string& id) {
    std::error_code ec;
    for (const auto& item : fs::directory_iterator(root, ec)) {
        const std::string name = pc::pathToUtf8(item.path().filename());
        if (name.size() > id.size() + 1 && name.compare(name.size() - id.size() - 1, std::string::npos, "_" + id) == 0) {
            return item.path();
        }
    }
    return {};
}

// Un autre appareil (autre PC, ou plus tard la Switch) qui partage le même Drive.
struct OtherDevice {
    google::Drive drive;
    cloud::Store store;
    explicit OtherDevice(FakeGoogle& g) : drive(g, kClient, kOtherRefresh), store(drive) {}

    bool push(const agent::Location& loc, const std::string& name, const fs::path& dir, std::string& err,
              const std::string& fakeHash = "") {
        std::string zip, hash;
        uint64_t files = 0, bytes = 0;
        if (!zipDir(dir, zip, hash, files, bytes, err)) return false;
        cloud::Snapshot snap;
        if (!store.scan(snap, err)) return false;
        cloud::GameMeta meta;
        meta.name = name;
        meta.loc = loc;
        cloud::SaveFile info;
        info.hash = fakeHash.empty() ? hash : fakeHash;
        info.zipSize = zip.size();
        info.files = files;
        info.bytes = bytes;
        info.date = "08/12/2026 12:00";
        info.from = "pc";
        info.device = "Autre PC";
        return store.putSave(snap, cloud::gameKey(loc), meta, info, readString(zip), err);
    }
};

void testModel(const fs::path& work, uint16_t portBase, const Check& check) {
    std::cout << "Google Drive : mode Drive de l'app PC" << std::endl;
    auto g = std::make_shared<FakeGoogle>();
    g->refreshTokens.insert(kOtherRefresh);
    std::string err;
    pc::Controller ctl;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.ports = proto::Ports::fromBase(portBase);
    co.dataDir = work / "model-data";
    CHECK(ctl.start(co, err), "controleur du PC demarre", err);

    pc::CloudOptions o;
    o.dataDir = work / "model-data";
    o.tempDir = work / "model-temp";
    o.http = g;
    o.client = kClient;
    writeFile(o.tempDir / "mistyfile-up-0123456789abcdef.zip", "reste d'une session coupee");
    writeFile(o.tempDir / "autre.zip", "pas a nous");
    auto cm = std::make_unique<pc::CloudModel>(ctl);
    CHECK(cm->start(o, err), "mode Drive demarre", err);
    CHECK(!fs::exists(o.tempDir / "mistyfile-up-0123456789abcdef.zip") && fs::exists(o.tempDir / "autre.zip"),
          "fichiers de passage d'une session coupee supprimes (seulement les siens)");
    fs::remove(o.tempDir / "autre.zip");
    Ui ui{ctl, cm.get()};
    CHECK(cm->hasClient() && cm->account().state == AccountState::SignedOut && !cm->online(), "pas encore connecte");

    // --- Connexion par code
    const fs::path ini = o.dataDir / "google.ini";
    cm->signIn();
    CHECK(ui.waitFor([&] { return cm->account().state == AccountState::Waiting; }, 10000) &&
              cm->account().userCode == "ABCD-EFGH" && cm->account().url == "https://www.google.com/device",
          "code affiche, avec la page de Google ou le saisir");
    CHECK(ui.waitFor([&] { return cm->online(); }, 15000) && cm->account().email == g->email,
          "connecte apres l'accord sur la page de Google : " + cm->account().email);
    std::string issued;
    {
        std::lock_guard<std::mutex> lock(g->m);
        issued = g->lastRefresh;
    }
    const std::string stored = readFile(ini);
    CHECK(stored.find("refresh=dpapi:") != std::string::npos && stored.find(issued) == std::string::npos &&
              stored.find("email=" + g->email) != std::string::npos,
          "compte garde dans google.ini, jeton chiffre par Windows (DPAPI), jamais en clair");
    ui.settle();

    // --- Un jeu du PC envoyé sur le Drive
    const fs::path duskPc = work / "model-pc" / "dusk";
    writeFile(duskPc / "slot0.sav", randomBytes(300000, 11));
    writeFile(duskPc / "config" / "options.ini", "volume=7\n");
    const agent::Location duskLoc = sdLoc("sdmc:/switch/dusklight/saves");
    model::NewGame ng;
    ng.name = "Dusklight";
    ng.sdPath = duskLoc.path;
    ng.pcDir = pc::pathToUtf8(duskPc);
    const std::string dusk = cm->addGame(ng, err);
    CHECK(!dusk.empty(), "jeu ajoute", err);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::OnlyPc, "statut : seulement sur le PC");
    cm->sync(dusk, SyncMode::Smart);
    ui.settle();
    const std::string sent = treeHash(duskPc);
    CHECK(ui.verdict(dusk) == Verdict::UpToDate && ui.game(dusk)->lastFrom == "pc" && ui.driveHash(dusk) == sent,
          "« Synchroniser » : save envoyee sur Google Drive, statut a jour");
    {
        const cloud::GameList saved = savedList(o.dataDir);
        const cloud::ListGame* sg = saved.find(dusk);
        CHECK(sg && sg->hash == sent && sg->from == "pc" && sg->pcDir == pc::pathToUtf8(duskPc) && ctl.config().games.empty() &&
                  readFile(o.dataDir / "config.ini").find("drive") == std::string::npos,
              "liste du mode Drive a part (drive_games.json) : rien dans celle du mode local (config.ini)");
    }
    {
        const auto saves = g->find("save", cloud::gameKey(duskLoc));
        std::string h;
        CHECK(saves.size() == 1 && saves[0].props.at("hash") == sent && unzipTo(saves[0].content, work / "model-check", h, err) &&
                  h == sent && sameTree(work / "model-check", duskPc) && saves[0].props.at("dev") == ctl.settings().pcName,
              "sur le Drive : un zip identique a la save du PC, avec le nom du PC");
    }

    writeFile(duskPc / "slot0.sav", randomBytes(300000, 12));
    cm->check(dusk);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::PcNewer, "save du PC modifiee : plus recente sur le PC");
    cm->sync(dusk, SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::UpToDate && g->count("save") == 1 && g->count("old") == 1,
          "renvoyee ; l'ancienne gardee comme ancienne version sur le Drive");

    // --- Un autre appareil envoie : le PC reçoit
    OtherDevice other(*g);
    const fs::path otherDusk = work / "model-other" / "dusk";
    writeFile(otherDusk / "slot0.sav", randomBytes(250000, 21));
    writeFile(otherDusk / "slot1.sav", "deuxieme emplacement");
    CHECK(other.push(duskLoc, "Dusklight", otherDusk, err), "un autre PC envoie sa save", err);
    cm->check(dusk);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::SwitchNewer, "statut : plus recente sur Google Drive");
    cm->sync(dusk, SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::UpToDate && ui.game(dusk)->lastFrom == "drive" && sameTree(duskPc, otherDusk),
          "« Synchroniser » : save recue de Google Drive, identique");
    CHECK(!fs::exists(work / "model-pc" / "dusk.mistyfile-drive") && !backupDirOf(cm->backupRoot(), dusk).empty() &&
              !emptyDir(backupDirOf(cm->backupRoot(), dusk)) && cm->backupRoot().parent_path() == ctl.backupRoot(),
          "dossier de reception supprime ; ancienne save du PC gardee en copie de securite (dossier du mode Drive)");

    // --- Les deux listes restent séparées : un jeu du mode local est seulement copié
    const fs::path lunaPc = work / "model-pc" / "luna";
    writeFile(lunaPc / "luna.sav", randomBytes(4000, 51));
    model::NewGame localGame;
    localGame.name = "Luna (local)";
    localGame.sdPath = "sdmc:/switch/luna/saves";
    localGame.pcDir = pc::pathToUtf8(lunaPc);
    const std::string lunaLocal = ctl.addGame(localGame, err);
    CHECK(!lunaLocal.empty(), "jeu ajoute au mode local", err);
    model::NewGame copy = localGame;  // même emplacement et même dossier, dans la liste du mode Drive
    copy.name = "Luna (Drive)";
    const std::string lunaDrive = cm->addGame(copy, err);
    ui.settle();
    cm->sync(lunaDrive, SyncMode::Smart);
    ui.settle();
    const pc::GameConfig* lunaCfg = nullptr;
    for (const auto& lg : ctl.config().games) {
        if (lg.id == lunaLocal) lunaCfg = &lg;
    }
    CHECK(!lunaDrive.empty() && lunaDrive != lunaLocal && ui.verdict(lunaDrive) == Verdict::UpToDate &&
              lunaCfg && lunaCfg->name == "Luna (local)" && lunaCfg->lastHash.empty() && lunaCfg->lastSync.empty() &&
              ctl.config().games.size() == 1 && readFile(o.dataDir / "config.ini").find("drive_") == std::string::npos,
          "copie dans la liste du mode Drive, synchronisee : le jeu du mode local n'a pas change (nom, reference)");
    CHECK(cm->updateGame(lunaDrive, "sd", {"sdmc:/switch/autre/saves"}, err) == false &&
              cm->addGame(copy, err).empty(),
          "mode Drive : emplacement sur la Switch fixe ; meme emplacement refuse en double");
    ctl.removeGame(lunaLocal);
    ui.pump();
    CHECK(ctl.config().games.empty() && ui.game(lunaDrive) && savedList(o.dataDir).find(lunaDrive),
          "jeu retire du mode local : toujours dans la liste du mode Drive");
    cm->removeGame(lunaDrive);
    ui.pump();
    CHECK(!savedList(o.dataDir).find(lunaDrive) && fs::exists(lunaPc / "luna.sav"),
          "jeu retire du mode Drive : sa liste seule change, la save reste sur le PC");

    // --- Réglages de synchro propres au mode Drive
    {
        model::Settings s = cm->settings();
        s.confirmOverwrite = false;
        CHECK(cm->setSettings(s, err) && !cm->settings().confirmOverwrite && ctl.settings().confirmOverwrite &&
                  !savedList(o.dataDir).options.confirmOverwrite,
              "« Demander avant de remplacer » : propre au mode Drive, celui du mode local ne change pas", err);
        s.confirmOverwrite = true;
        cm->setSettings(s, err);
    }

    // --- Conflit
    writeFile(duskPc / "slot0.sav", randomBytes(250000, 31));
    writeFile(otherDusk / "slot0.sav", randomBytes(250000, 32));
    CHECK(other.push(duskLoc, "Dusklight", otherDusk, err), "l'autre PC renvoie", err);
    const std::string mine = treeHash(duskPc);
    cm->check(dusk);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::Conflict, "les deux ont change : conflit");
    cm->sync(dusk, SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::Conflict && treeHash(duskPc) == mine && !ui.game(dusk)->lastOk,
          "conflit : « Synchroniser » ne remplace rien");
    cm->sync(dusk, SyncMode::Push);
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::UpToDate && g->find("save", cloud::gameKey(duskLoc))[0].props.at("hash") == mine,
          "conflit regle en envoyant la save du PC");

    // --- Jeu envoyé par un autre appareil : installé sur ce PC
    const agent::Location autreLoc = sdLoc("sdmc:/switch/autre/saves");
    const fs::path otherAutre = work / "model-other" / "autre";
    writeFile(otherAutre / "save.dat", randomBytes(5000, 41));
    CHECK(other.push(autreLoc, "Autre jeu", otherAutre, err), "l'autre PC envoie un autre jeu", err);
    cm->checkAll();
    ui.settle();
    const model::GameInfo* extra = ui.named("Autre jeu");
    CHECK(extra && extra->verdict == Verdict::NotConfigured && extra->swExists && extra->sdPath == autreLoc.path,
          "jeu d'un autre appareil : affiche, a installer");
    const std::string autre = extra ? extra->id : "";
    const fs::path autrePc = work / "model-pc" / "autre";
    CHECK(cm->updateGame(autre, "name", {"x"}, err) == false, "jeu pas encore installe : seul le dossier PC se choisit");
    CHECK(cm->updateGame(autre, "pc", {pc::pathToUtf8(autrePc)}, err), "dossier PC choisi : jeu ajoute a ce PC", err);
    ui.settle();
    CHECK(ui.verdict(autre) == Verdict::OnlySwitch && ui.driveHash(autre).empty(), "statut : seulement sur Google Drive");
    cm->sync(autre, SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(autre) == Verdict::UpToDate && sameTree(autrePc, otherAutre), "jeu recupere sur ce PC");

    // --- Contenus piégés venus du Drive : rien n'est écrit sur le PC
    auto install = [&](const std::string& name, const agent::Location& loc, const fs::path& src, const fs::path& pcDir,
                       const std::string& fakeHash) {
        std::string why;
        if (!other.push(loc, name, src, why, fakeHash)) return std::string("envoi : ") + why;
        cm->checkAll();
        ui.settle();
        const model::GameInfo* gi = ui.named(name);
        if (!gi) return std::string("jeu absent");
        const std::string id = gi->id;
        if (!cm->updateGame(id, "pc", {pc::pathToUtf8(pcDir)}, why)) return "ajout : " + why;
        ui.settle();
        cm->sync(id, SyncMode::Smart);
        ui.settle();
        const model::GameInfo* after = ui.game(id);
        return after && !after->lastOk ? after->lastMessage : std::string("accepte");
    };
    const fs::path trap = work / "model-other" / "piege";
    writeFile(trap / "save.dat", "ok");
    writeFile(trap / "run.exe", "MZ");
    const fs::path trapPc = work / "model-pc" / "piege";
    std::string why = install("Piege", sdLoc("sdmc:/switch/piege/saves"), trap, trapPc, "");
    CHECK(why != "accepte" && emptyDir(trapPc) && !fs::exists(work / "model-pc" / "piege.mistyfile-drive"),
          "save avec un programme : refusee, rien d'ecrit sur le PC (" + why + ")");
    const fs::path liar = work / "model-other" / "menteur";
    writeFile(liar / "save.dat", "contenu");
    const fs::path liarPc = work / "model-pc" / "menteur";
    why = install("Menteur", sdLoc("sdmc:/switch/menteur/saves"), liar, liarPc, std::string(64, 'a'));
    CHECK(why != "accepte" && emptyDir(liarPc), "empreinte qui ne correspond pas : refusee (" + why + ")");

    // --- Fiche abîmée, puis jeu mis à la corbeille depuis le PC
    {
        const std::string key = cloud::gameKey(sdLoc("sdmc:/switch/abime/saves"));
        const std::string folder =
            g->add({"", "Abime", "", kFolderMime, "pas du json", "", {{"mf", "game"}, {"key", key}}, ""});
        g->add({"", "Abime.zip", folder, "application/zip", "", "", {{"mf", "save"}, {"key", key}, {"hash", std::string(64, '1')}, {"files", "1"}, {"bytes", "1"}}, "z"});
    }
    const fs::path gone = work / "model-other" / "corbeille";
    writeFile(gone / "save.dat", "a jeter");
    CHECK(other.push(sdLoc("sdmc:/switch/corbeille/saves"), "A jeter", gone, err), "un jeu a jeter", err);
    cm->checkAll();
    ui.settle();
    const model::GameInfo* damaged = ui.named("Abime");
    CHECK(damaged && damaged->verdict == Verdict::Error && cm->updateGame(damaged->id, "pc", {pc::pathToUtf8(work / "x")}, err) == false,
          "fiche abimee sur le Drive : signalee, rien d'installe (" + err + ")");
    const model::GameInfo* toTrash = ui.named("A jeter");
    const std::string trashId = toTrash ? toTrash->id : "";
    cm->removeGame(trashId);
    ui.settle();
    CHECK(!ui.named("A jeter") && g->find("game", cloud::gameKey(sdLoc("sdmc:/switch/corbeille/saves"))).empty() &&
              g->count("game", true) > g->count("game"),
          "« Supprimer de Google Drive » : dossier du jeu mis a la corbeille");

    // --- Redémarrage : le compte est retrouvé
    cm->stop();
    cm = std::make_unique<pc::CloudModel>(ctl);
    ui.cm = cm.get();
    CHECK(cm->start(o, err) && cm->online() && cm->account().email == g->email,
          "au redemarrage, le compte est relu (DPAPI)", err);
    cm->checkAll();
    ui.settle();
    CHECK(ui.verdict(dusk) == Verdict::UpToDate && ui.verdict(autre) == Verdict::UpToDate, "etat retrouve apres redemarrage");

    // --- Autorisation retirée sur le compte Google : déconnexion propre
    {
        std::lock_guard<std::mutex> lock(g->m);
        g->refreshTokens = {kOtherRefresh};
        g->accessTokens.clear();
    }
    cm->checkAll();
    ui.settle();
    CHECK(cm->account().state == AccountState::SignedOut && !cm->account().error.empty() && !fs::exists(ini),
          "acces retire sur le compte Google : deconnecte, google.ini efface (" + cm->account().error + ")");

    // --- Connexion annulée, puis relancée aussitôt : seule la nouvelle compte
    g->pendingPolls = 3;
    cm->signIn();
    CHECK(ui.waitFor([&] { return cm->account().state == AccountState::Waiting; }, 10000), "nouvelle connexion : code affiche");
    cm->cancelSignIn();
    CHECK(cm->account().state == AccountState::SignedOut, "connexion annulee");
    g->pendingPolls = 1;
    cm->signIn();
    CHECK(ui.waitFor([&] { return cm->online(); }, 20000) && fs::exists(ini), "connexion relancee aussitot : connecte");
    ui.settle();
    std::string current;
    {
        std::lock_guard<std::mutex> lock(g->m);
        current = g->lastRefresh;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // l'ancienne attente ne doit plus rien faire
    ui.pump();
    CHECK(cm->online() && std::find(g->revoked.begin(), g->revoked.end(), current) == g->revoked.end(),
          "l'ancienne attente s'est arretee sans toucher au nouveau compte");

    // --- Déconnexion
    cm->signOut();
    ui.settle();
    bool cleared = !savedList(o.dataDir).games.empty();
    for (const auto& game : savedList(o.dataDir).games) cleared = cleared && game.hash.empty();
    CHECK(cm->account().state == AccountState::SignedOut && !fs::exists(ini) &&
              std::find(g->revoked.begin(), g->revoked.end(), current) != g->revoked.end() && cleared,
          "deconnexion : autorisation annulee chez Google, google.ini efface, references oubliees");
    CHECK(emptyDir(o.tempDir), "aucun fichier de passage laisse");

    // --- Liste abîmée : mise de côté, jamais écrasée
    cm->stop();
    writeFile(o.dataDir / cloud::kListFile, "{ pas du json");
    cm = std::make_unique<pc::CloudModel>(ctl);
    ui.cm = cm.get();
    CHECK(cm->start(o, err) && cm->games().empty() && readFile(o.dataDir / (std::string(cloud::kListFile) + ".damaged")) == "{ pas du json",
          "drive_games.json illisible : mis de cote (.damaged), liste vide", err);

    cm->stop();
    ctl.stop();
}

}  // namespace

// Jeux 3DS et DS du mode Google Drive de l'app PC, à côté des jeux Switch.
void testN3dsDrive(const fs::path& work, uint16_t portBase, const Check& check) {
    std::cout << "Google Drive : jeux 3DS et DS" << std::endl;
    std::string err;
    agent::Location ctr;
    ctr.kind = agent::Location::Kind::Ctr;
    ctr.titleId = "0004000000ABCD00";
    agent::Location ctrLower = ctr;
    ctrLower.titleId = "0004000000abcd00";
    agent::Location nds;
    nds.kind = agent::Location::Kind::Nds;
    nds.path = "sdmc:/roms/nds/saves/Aventure DS.sav";
    const std::string ctrKey = cloud::gameKey(ctr), ndsKey = cloud::gameKey(nds);
    CHECK(ctrKey.size() == 68 && ctrKey.compare(0, 4, "3ds-") == 0 && ndsKey.compare(0, 4, "nds-") == 0 &&
              cloud::validKey(ctrKey) && cloud::validKey(ndsKey) && cloud::gameKey(ctrLower) == ctrKey &&
              cloud::platformOfKey(ctrKey) == Platform::Ctr && cloud::platformOfKey(ndsKey) == Platform::Nds &&
              cloud::platformOfKey(std::string(64, 'a')) == Platform::Switch && !cloud::validKey("3ds-") &&
              !cloud::validKey("gba-" + std::string(64, 'a')) && !cloud::validKey("3ds-" + std::string(64, 'Z')),
          "cles des jeux 3DS et DS : a part de celles de la Switch");
    agent::Location card = ctr;
    card.card = true;
    CHECK(cloud::validKey(cloud::gameKey(card)) && cloud::gameKey(card) != ctrKey && cloud::platformOfKey(cloud::gameKey(card)) == Platform::Ctr,
          "cle d'une cartouche : a part de celle du jeu installe");
    cloud::GameMeta meta, back;
    meta.name = "Aventure 3DS";
    meta.loc = card;
    CHECK(cloud::metaFromJson(cloud::metaToJson(meta), back) && back.loc.card && back.loc.titleId == ctr.titleId,
          "fiche d'une cartouche ecrite puis relue");
    meta.loc = ctr;
    CHECK(cloud::metaFromJson(cloud::metaToJson(meta), back) && !back.loc.card, "fiche d'un jeu installe : pas une cartouche");
    meta.name = "Aventure DS";
    meta.loc = nds;
    CHECK(cloud::metaFromJson(cloud::metaToJson(meta), back) && back.loc.kind == nds.kind && back.loc.path == nds.path,
          "fiche d'un jeu DS ecrite puis relue");

    auto g = std::make_shared<FakeGoogle>();
    g->refreshTokens.insert(kOtherRefresh);
    pc::Controller ctl, dsCtl;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.ports = proto::Ports::fromBase(portBase);
    co.dataDir = work / "n3ds-data";
    CHECK(ctl.start(co, err), "partie Switch demarree", err);
    pc::ControllerOptions dsOptions = co;
    dsOptions.console = Console::N3ds;
    dsOptions.ports = proto::Ports::fromBase(static_cast<uint16_t>(portBase + 5));
    dsOptions.dataDir = co.dataDir / "3ds";
    dsOptions.setLanguage = false;
    CHECK(dsCtl.start(dsOptions, err), "partie 3DS demarree", err);

    pc::CloudOptions o;
    o.dataDir = co.dataDir;
    o.tempDir = work / "n3ds-temp";
    o.http = g;
    o.client = kClient;
    auto cm = std::make_unique<pc::CloudModel>(ctl);
    cm->addLocal(dsCtl);
    CHECK(cm->start(o, err), "mode Drive demarre", err);
    Ui ui{ctl, cm.get()};
    cm->signIn();
    CHECK(ui.waitFor([&] { return cm->online(); }, 20000), "connecte");
    ui.settle();

    // --- Un jeu Switch, puis la partie 3DS : chacune ne montre que les siens
    const fs::path pcDir = work / "n3ds-pc";
    writeFile(pcDir / "switch" / "slot0.sav", randomBytes(4000, 61));
    model::NewGame ng;
    ng.name = "Jeu Switch";
    ng.sdPath = "sdmc:/switch/jeu/saves";
    ng.pcDir = pc::pathToUtf8(pcDir / "switch");
    const std::string sw = cm->addGame(ng, err);
    ui.settle();
    cm->sync(sw, SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(sw) == Verdict::UpToDate, "jeu Switch envoye", err);

    cm->setConsole(Console::N3ds);
    ui.pump();
    CHECK(cm->games().empty(), "partie 3DS : le jeu Switch n'y est pas");
    writeFile(pcDir / "ctr" / "main", randomBytes(9000, 62));
    model::NewGame cg;
    cg.platform = Platform::Ctr;
    cg.titleId = ctr.titleId;
    cg.titleName = cg.name = "Aventure 3DS";
    cg.pcDir = pc::pathToUtf8(pcDir / "ctr");
    const std::string ctrId = cm->addGame(cg, err);
    CHECK(!ctrId.empty(), "jeu 3DS ajoute", err);
    const fs::path dsFile = pcDir / "ds" / "Aventure.sav";
    writeFile(dsFile, randomBytes(65536, 63));
    writeFile(pcDir / "ds" / "Voisin.sav", "un autre jeu");
    model::NewGame dg;
    dg.platform = Platform::Nds;
    dg.name = "Aventure DS";
    dg.sdPath = nds.path;
    dg.pcDir = pc::pathToUtf8(dsFile);
    const std::string dsId = cm->addGame(dg, err);
    CHECK(!dsId.empty(), "jeu DS ajoute", err);
    ui.settle();
    cm->syncAll(SyncMode::Smart);
    ui.settle();
    CHECK(ui.verdict(ctrId) == Verdict::UpToDate && ui.verdict(dsId) == Verdict::UpToDate && cm->games().size() == 2,
          "jeux 3DS et DS envoyes sur Google Drive");
    {
        std::map<std::string, std::string> folders;  // dossier de console -> identifiant
        for (const auto& f : g->find("platform")) folders[f.name] = f.id;
        const auto ctrFolder = g->find("game", ctrKey), ndsFolder = g->find("game", ndsKey);
        CHECK(folders.size() == 3 && ctrFolder.size() == 1 && ctrFolder[0].parent == folders["3ds"] && ndsFolder.size() == 1 &&
                  ndsFolder[0].parent == folders["nds"],
              "rangement MistyFile/3ds/<jeu> et MistyFile/nds/<jeu>, a cote de MistyFile/switch");
        const auto save = g->find("save", ndsKey);
        std::string h;
        CHECK(save.size() == 1 && unzipTo(save[0].content, work / "n3ds-check", h, err) &&
                  readFile(work / "n3ds-check" / agent::kSingleFile) == readFile(dsFile) && h == save[0].props.at("hash"),
              "save DS sur le Drive : un zip avec ce seul fichier", err);
    }

    // --- Une app de console ne voit que ses jeux
    google::Drive drive(*g, kClient, kOtherRefresh);
    {
        cloud::Snapshot swSnap, dsSnap;
        cloud::Store swStore(drive), dsStore(drive, {Console::N3ds});
        CHECK(swStore.scan(swSnap, err) && swSnap.games.size() == 1 && !swSnap.find(ctrKey) && dsStore.scan(dsSnap, err) &&
                  dsSnap.games.size() == 2 && dsSnap.find(ctrKey) && dsSnap.find(ndsKey),
              "app Switch : jeux Switch seulement ; app 3DS : jeux 3DS et DS seulement", err);

        // La 3DS envoie une nouvelle save du jeu DS : le PC la reçoit dans son fichier à lui.
        const fs::path other = work / "n3ds-other";
        writeFile(other / agent::kSingleFile, randomBytes(65536, 64));
        std::string zip, hash;
        uint64_t files = 0, bytes = 0;
        cloud::SaveFile info;
        CHECK(zipDir(other, zip, hash, files, bytes, err), "save DS de la 3DS", err);
        info.hash = hash;
        info.zipSize = zip.size();
        info.files = files;
        info.bytes = bytes;
        info.date = "13/12/2026 12:00";
        info.from = "3ds";
        info.device = "3DS de test";
        CHECK(dsStore.putSave(dsSnap, ndsKey, meta, info, readString(zip), err), "la 3DS envoie sa save DS", err);
        cm->check(dsId);
        ui.settle();
        CHECK(ui.verdict(dsId) == Verdict::SwitchNewer, "plus recente sur Google Drive");
        cm->sync(dsId, SyncMode::Smart);
        ui.settle();
        CHECK(ui.verdict(dsId) == Verdict::UpToDate && readFile(dsFile) == randomBytes(65536, 64) &&
                  readFile(pcDir / "ds" / "Voisin.sav") == "un autre jeu",
              "save DS recue dans son fichier, la save voisine ne bouge pas");

        // Archive piégée pour un jeu DS : plusieurs fichiers.
        writeFile(other / "intrus.sav", "autre chose");
        CHECK(zipDir(other, zip, hash, files, bytes, err), "archive piegee", err);
        info.hash = hash;
        info.zipSize = zip.size();
        info.files = files;
        info.bytes = bytes;
        CHECK(dsStore.scan(dsSnap, err) && dsStore.putSave(dsSnap, ndsKey, meta, info, readString(zip), err), "archive piegee envoyee", err);
        const std::string before = readFile(dsFile);
        cm->check(dsId);
        ui.settle();
        cm->sync(dsId, SyncMode::Pull);
        ui.settle();
        CHECK(!ui.game(dsId)->lastOk && readFile(dsFile) == before && !fs::exists(pcDir / "ds" / "intrus.sav"),
              "save DS avec un fichier en trop : refusee, rien n'est ecrit (" + ui.game(dsId)->lastMessage + ")");
    }

    // --- Réglages de synchro propres à chaque partie
    {
        model::Settings s = cm->settings();
        s.confirmOverwrite = false;
        CHECK(cm->setSettings(s, err) && !cm->settings().confirmOverwrite, "« Demander avant de remplacer » coupe dans la partie 3DS", err);
        cm->setConsole(Console::Switch);
        ui.pump();
        const cloud::GameList saved = savedList(o.dataDir);
        CHECK(cm->settings().confirmOverwrite && saved.options.confirmOverwrite && !saved.optionsN3ds.confirmOverwrite &&
                  cm->games().size() == 1 && ui.verdict(sw) == Verdict::UpToDate && saved.games.size() == 3,
              "partie Switch : son reglage et sa liste n'ont pas change");
    }
    cm->stop();
    cm.reset();
    dsCtl.stop();
    ctl.stop();
}

void testCloud(const fs::path& work, uint16_t ctlPortBase, const Check& check) {
    testJson(check);
    testZip(work, check);
    testHttp1(check);
    testGoogle(check, false);
    testGoogle(check, true);
    testStore(check, false);
    testStore(check, true);
    testModel(work, ctlPortBase, check);
    testN3dsDrive(work, static_cast<uint16_t>(ctlPortBase + 10), check);
}

}  // namespace sb::selftest
