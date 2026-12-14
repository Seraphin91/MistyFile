// Fausse Switch en ligne de commande : se connecte à l'app PC comme la vraie (association
// avec code compris) et lui répond avec le contenu d'un dossier (voir fake_backend.hpp).
// Son identité et ses clés sont gardées dans <dossier>/fake-switch.txt.
//
//   mistyfile-fake-switch --root C:\test\switch [--ip 127.0.0.1] [--loop] [--port-base 47820]
//   mistyfile-fake-switch --console 3ds --root C:\test\3ds ...   (fausse 3DS, ports de la 3DS)

#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>

#include "agent.hpp"
#include "crypto.hpp"
#include "fake_backend.hpp"
#include "fs_tree.hpp"
#include "net.hpp"
#include "pc_util.hpp"
#include "protocol.hpp"
#include "secure.hpp"

using namespace sb;
namespace fs = std::filesystem;

namespace {

// Identité de la fausse Switch et PC associés (identifiant -> clé), comme sur la vraie.
struct Keys {
    fs::path file;
    secure::Identity me{"", "Fausse Switch"};
    std::map<std::string, crypto::Key> pcs;

    void load() {
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream fields(line);
            std::string kind, a, b;
            std::getline(fields, kind, '\t');
            std::getline(fields, a, '\t');
            std::getline(fields, b, '\t');
            crypto::Key key{};
            if (kind == "id" && secure::isValidId(a)) me.id = a;
            if (kind == "pc" && secure::isValidId(a) && crypto::fromHex(b, key.data(), key.size())) pcs[a] = key;
        }
        if (me.id.empty()) {
            me.id = secure::newId();
            save();
        }
    }
    void save() const {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "id\t" << me.id << "\n";
        for (const auto& [id, key] : pcs) out << "pc\t" << id << "\t" << crypto::toHex(key.data(), key.size()) << "\n";
    }
    secure::KeyLookup lookup() const {
        return [this](const std::string& id, crypto::Key& key) {
            auto it = pcs.find(id);
            if (it == pcs.end()) return false;
            key = it->second;
            return true;
        };
    }
};

// Association avec le PC : il affiche un code à 6 chiffres, qu'on tape ici (3 essais).
bool pair(Keys& keys, const std::string& ip, const proto::Ports& ports) {
    std::string err;
    auto conn = net::TcpStream::connectTo(ip, ports.control, err);
    secure::Pairing pairing;
    if (!conn || !pairing.startClient(*conn, keys.me, err)) {
        std::cout << "  Association impossible : " << err << std::endl;
        return false;
    }
    std::cout << "Association avec " << pairing.peer().name << std::endl;
    for (;;) {
        std::cout << "  Code affiche sur le PC (vide pour annuler) : " << std::flush;
        std::string typed;
        if (!std::getline(std::cin, typed) || typed.empty()) {
            std::cout << "  Association annulee" << std::endl;
            return false;
        }
        const int r = pairing.finishClient(*conn, typed, err);
        if (r == 1) break;
        std::cout << "  " << err << std::endl;
        if (r < 0) return false;
    }
    keys.pcs[pairing.peer().id] = pairing.key();
    keys.save();
    std::cout << "  PC associe" << std::endl;
    return true;
}

int session(pc::FakeBackend& backend, Keys& keys, const std::string& ipArg, const proto::Ports& ports) {
    std::string ip = ipArg;
    std::string name;
    std::string err;
    if (ip.empty()) {
        std::cout << "Recherche du PC..." << std::endl;
        if (!net::discoverServer({"255.255.255.255"}, ports.discovery, proto::kDiscoveryRequest,
                                 proto::kDiscoveryReplyPrefix, 3000, ip, name, err)) {
            std::cout << "  " << err << std::endl;
            return 1;
        }
        std::cout << "  PC trouve : " << name << " (" << ip << ")" << std::endl;
    }
    std::unique_ptr<net::TcpStream> conn;
    secure::Identity server;
    for (int attempt = 0; attempt < 2; ++attempt) {
        conn = net::TcpStream::connectTo(ip, ports.tcp, err);
        if (!conn) {
            std::cout << "  " << err << std::endl;
            return 1;
        }
        const secure::Result r = secure::openSession(*conn, keys.me, keys.lookup(), server, err);
        if (r == secure::Result::Ok) break;
        conn.reset();
        if ((r != secure::Result::NotPaired && r != secure::Result::WrongKey) || attempt > 0) {
            std::cout << "  " << (err.empty() ? "Pas de reponse" : err) << std::endl;
            return 1;
        }
        keys.pcs.erase(server.id);
        if (!pair(keys, ip, ports)) return 1;
    }
    std::cout << "Connecte a " << server.name << " (" << ip << "), liaison chiffree" << std::endl;

    agent::Hooks hooks;
    hooks.log = [](const std::string& text) { std::cout << "  " << text << std::endl; };
    hooks.progress = [](const std::string& label) { return pc::consoleProgress(label); };
    while (true) {
        proto::Request req;
        if (!proto::recvRequest(*conn, req)) {
            std::cout << "Connexion fermee" << std::endl;
            return 0;
        }
        if (req.op != proto::Op::Ping) std::cout << "> " << proto::opName(req.op) << std::endl;
        if (!agent::handleRequest(*conn, backend, req, hooks)) {
            std::cout << (req.op == proto::Op::Bye ? "Le PC a ferme la connexion" : "Connexion perdue") << std::endl;
            return 0;
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    pc::setupConsole();
    const auto args = pc::utf8Args(argc, argv);
    std::string root;
    std::string ip;
    bool loop = false;
    proto::Ports ports;
    Console console = Console::Switch;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--root" && i + 1 < args.size()) root = args[++i];
        else if (args[i] == "--ip" && i + 1 < args.size()) ip = args[++i];
        else if (args[i] == "--loop") loop = true;
        else if (args[i] == "--console" && i + 1 < args.size()) {
            console = consoleFromKey(args[++i]);
            ports = proto::Ports::forConsole(console);
        }
        else if (args[i] == "--port-base" && i + 1 < args.size()) ports = proto::Ports::fromBase(static_cast<uint16_t>(std::stoi(args[++i])));
    }
    if (root.empty()) {
        std::cout << "Usage : mistyfile-fake-switch [--console 3ds] --root <dossier> [--ip <adresse du PC>] [--loop] [--port-base <port>]" << std::endl;
        return 2;
    }
    std::string err;
    if (!net::init(err)) {
        std::cout << err << std::endl;
        return 1;
    }
    const fs::path rootDir = pc::normalizeDir(pc::pathFromUtf8(root));
    pc::FakeBackend backend(rootDir, console);
    Keys keys;
    if (console == Console::N3ds) keys.me.name = "Fausse 3DS";
    keys.file = rootDir / "fake-switch.txt";
    keys.load();
    if (keys.me.id.empty()) {
        std::cout << "Alea du systeme indisponible" << std::endl;
        return 1;
    }
    int rc;
    do {
        rc = session(backend, keys, ip, ports);
        if (loop) std::this_thread::sleep_for(std::chrono::seconds(1));
    } while (loop);
    net::cleanup();
    return rc;
}
