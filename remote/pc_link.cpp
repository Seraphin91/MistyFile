#include "pc_link.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <sstream>

#include "crypto.hpp"
#include "i18n.hpp"

namespace sb::remote::link {

std::string trim(const std::string& text) {
    const size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = text.find_last_not_of(" \t\r\n");
    return text.substr(a, b - a + 1);
}

// Image gardée d'un jeu : "icon_<id>.rgba" ("" si l'id ne convient pas à un nom de fichier).
std::string iconFile(const std::string& id) {
    if (id.empty() || id.size() > 32) return "";
    for (unsigned char c : id) {
        if (!std::isalnum(c)) return "";
    }
    return "icon_" + id + ".rgba";
}

std::string nowHms() {
    const std::time_t now = std::time(nullptr);
    const std::tm* local = std::localtime(&now);
    char buf[16] = {};
    if (local) std::strftime(buf, sizeof(buf), "%H:%M:%S", local);
    return buf;
}

namespace {

// Une valeur par champ, séparés par des tabulations.
std::string field(std::string text) {
    for (auto& c : text) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

}  // namespace

std::string quoted(const std::string& name) { return name.empty() ? std::string(tr("the PC")) : trf("\"{0}\"", name); }

std::vector<KnownPc> parsePcs(const std::string& text) {
    std::vector<KnownPc> pcs;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> parts;
        std::istringstream fields(line);
        std::string part;
        while (std::getline(fields, part, '\t')) parts.push_back(part);
        if (parts.size() < 4) continue;
        KnownPc pc;
        pc.id = parts[0];
        pc.ip = parts[2];
        pc.name = parts[3];
        if (!secure::isValidId(pc.id) || !crypto::fromHex(parts[1], pc.key.data(), pc.key.size())) continue;
        pcs.push_back(pc);
    }
    return pcs;
}

std::string formatPcs(const std::vector<KnownPc>& pcs) {
    std::string text = "# PCs paired with MistyFile (ID, key, last IP, name).\n";
    for (const auto& pc : pcs) {
        text += pc.id + "\t" + crypto::toHex(pc.key.data(), pc.key.size()) + "\t" + field(pc.ip) + "\t" +
                field(pc.name) + "\n";
    }
    return text;
}

std::string ipPrefill(const std::string& lastIp, const std::vector<std::string>& broadcastTargets) {
    if (!lastIp.empty()) return lastIp;
    // Début de l'adresse du réseau local de la console : il reste le dernier nombre à taper.
    for (const auto& target : broadcastTargets) {
        if (target == "255.255.255.255") continue;
        const size_t dot = target.rfind('.');
        if (dot != std::string::npos) return target.substr(0, dot + 1);
    }
    return "192.168.";
}

Snapshot::~Snapshot() {
    for (auto& pc : pcs) crypto::wipe(pc.key.data(), pc.key.size());
}

namespace {

std::string whyNoAnswer(const std::string& ip, net::ConnectFail why, const std::string& err, const Options& o) {
    if (!o.explain) return trf("The PC at {0} is not responding. Is the PC app open?", ip);
    std::string ignored;
    if (o.switchPort != 0 && net::TcpStream::connectTo(ip, o.switchPort, ignored, 1500)) {
        return trf("MistyFile is open on the PC ({0}), but that version does not handle the 3DS. Close it, then open the latest version.", ip);
    }
    if (why == net::ConnectFail::Refused) return trf("The PC was found ({0}), but MistyFile is not open on it.", ip);
    if (why == net::ConnectFail::Other) return err;
    return trf("No answer from {0}. Check that MistyFile is open on the PC, that this is the address shown in its settings, and that the console uses the same Internet box (not a guest Wi-Fi).", ip);
}

}  // namespace

Outcome attempt(const Plan& plan, const Snapshot& snap) {
    Outcome out;
    const secure::KeyLookup keyFor = [&snap](const std::string& id, crypto::Key& key) {
        for (const auto& pc : snap.pcs) {
            if (pc.id == id) {
                key = pc.key;
                return true;
            }
        }
        return false;
    };
    auto known = [&snap](const std::string& id) {
        return std::any_of(snap.pcs.begin(), snap.pcs.end(), [&](const KnownPc& pc) { return pc.id == id; });
    };
    const auto& ports = snap.options.ports;
    bool twice = snap.options.explain && plan.manual;  // sans réponse : second essai, avec une autre socket
    // true : résultat définitif (connecté, code à taper, refus...) ; false : essayer ailleurs.
    auto tryIp = [&](const std::string& ip) -> bool {
        std::string err;
        if (!net::isLocalAddress(ip)) {
            out.error = trf("{0} is not a local network address: MistyFile only connects to devices on your home network.", ip);
            return false;
        }
        net::ConnectFail why = net::ConnectFail::None;
        auto agent = net::TcpStream::connectTo(ip, ports.tcp, err, snap.options.connectTimeoutMs, &why);
        if (!agent && twice && why == net::ConnectFail::Timeout) {
            agent = net::TcpStream::connectTo(ip, ports.tcp, err, snap.options.connectTimeoutMs, &why);  // Wi-Fi endormi
        }
        if (!agent) {
            out.error = whyNoAnswer(ip, why, err, snap.options);
            return false;
        }
        secure::Identity server;
        secure::Result r = secure::openSession(*agent, snap.me, keyFor, server, err);
        out.ip = ip;
        out.server = server;
        if (r == secure::Result::NotPaired || r == secure::Result::WrongKey) {
            if (!plan.allowPairing) {
                if (known(server.id)) {
                    out.kind = Outcome::Kind::Forgotten;  // ce PC a déconnecté cette Switch
                    return true;
                }
                out.error = trf("{0} ({1}) is not paired with this Switch.", quoted(server.name), ip);
                return false;
            }
            // Première connexion à ce PC : il affiche un code, qu'on tapera ici.
            agent.reset();
            auto conn = net::TcpStream::connectTo(ip, ports.control, err, 4000);
            auto pairing = std::make_unique<secure::Pairing>();
            if (!conn || !pairing->startClient(*conn, snap.me, err)) {
                out.error = trf("Pairing failed: {0}", err);
                return true;
            }
            out.server = pairing->peer();
            out.control = std::move(conn);
            out.pairing = std::move(pairing);
            out.kind = Outcome::Kind::NeedCode;
            return true;
        }
        if (r == secure::Result::Refused) {
            out.error = err;
            return true;
        }
        if (r != secure::Result::Ok) {
            out.error = trf("Unable to connect to {0}: {1}", ip, err);
            return false;
        }
        auto control = net::TcpStream::connectTo(ip, ports.control, err, snap.options.connectTimeoutMs);
        secure::Identity server2;
        if (!control || secure::openSession(*control, snap.me, keyFor, server2, err) != secure::Result::Ok ||
            server2.id != server.id) {
            out.error = err.empty() ? std::string(tr("The PC refused the control channel"))
                                    : trf("The PC refused the control channel: {0}", err);
            return false;
        }
        out.agent = std::move(agent);
        out.control = std::move(control);
        out.kind = Outcome::Kind::Connected;
        return true;
    };

    for (const auto& ip : plan.ips) {
        if (tryIp(ip)) return out;
    }
    if (plan.discover) {
        std::string ip, name, err;
        if (net::discoverServer(snap.broadcast, ports.discovery, proto::kDiscoveryRequest,
                                proto::kDiscoveryReplyPrefix, snap.options.discoveryMs, ip, name, err)) {
            if (std::find(plan.ips.begin(), plan.ips.end(), ip) == plan.ips.end()) {
                out.log.push_back(trf("PC found on the network: {0} ({1})", name, ip));
                if (tryIp(ip)) return out;
            } else if (snap.options.explain) {
                // Il répond à la recherche mais pas à la connexion : dernier essai, maintenant que les
                // deux appareils se sont parlé.
                twice = false;
                if (tryIp(ip)) return out;
                out.error = trf("MistyFile is open on the PC ({0}), but the connection does not go through.", ip);
            }
        } else if (plan.ips.empty() || out.error.empty()) {
            out.error = tr("PC not found on the network. Is the PC app open?");
        }
    }
    out.kind = Outcome::Kind::Failed;
    out.agent.reset();
    out.control.reset();
    out.pairing.reset();
    return out;
}

}  // namespace sb::remote::link
