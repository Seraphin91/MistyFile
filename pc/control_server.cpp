#include "control_server.hpp"

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <thread>

#include "i18n.hpp"

namespace sb::pc {
namespace {

using proto::Op;
using proto::Response;

constexpr int kInvokeTimeoutMs = 8000;

Response busyReply() { return Response::failure(tr("The PC is not responding (interface busy)")); }

// Chemin du PC envoyé par la Switch : seulement sur un disque de ce PC (C:\...). Les chemins
// réseau (\\serveur\partage) et spéciaux (\\?\, \\.\) sont refusés : Windows enverrait
// l'identité de l'utilisateur au serveur nommé.
bool isLocalPcPath(const std::string& path) {
#ifdef _WIN32
    if (path.size() < 3 || !std::isalpha(static_cast<unsigned char>(path[0])) || path[1] != ':' ||
        (path[2] != '\\' && path[2] != '/')) {
        return false;
    }
    for (size_t i = 2; i < path.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(path[i]);
        if (c < 0x20 || c == ':') return false;  // ":" : flux cachés d'un fichier
    }
    return true;
#else
    return !path.empty() && path[0] == '/' && path.compare(0, 2, "//") != 0 && path.find('\0') == std::string::npos;
#endif
}

Response notLocal() {
    return Response::failure(tr("From the Switch, only folders on this PC's own drives can be chosen"),
                             proto::Status::Refused);
}

}  // namespace

bool ControlServer::start(Controller& controller, const std::string& bindIp, uint16_t port, const std::string& pcName,
                          std::string& err) {
    controller_ = &controller;
    pcName_ = pcName;
    if (!server_.listen(bindIp, port, err)) return false;
    stop_ = false;
    thread_ = std::thread([this] { loop(); });
    return true;
}

void ControlServer::stop() {
    stop_ = true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (current_) current_->abort();
    }
    if (thread_.joinable()) thread_.join();
    server_.close();
}

void ControlServer::loop() {
    const i18n::ConsoleScope scope(controller_->consoleName());
    std::unique_ptr<net::TcpStream> next;  // connexion déjà acceptée (et présentée) par serve()
    secure::ClientHello nextHello;
    while (!stop_) {
        std::string err;
        std::unique_ptr<net::TcpStream> conn;
        secure::ClientHello hello;
        const secure::Identity me = controller_->identity();
        if (next) {
            conn = std::move(next);
            hello = nextHello;
        } else {
            conn = server_.accept(err, 200);
            if (!conn) continue;
            if (!secure::readClientHello(*conn, me, hello, err)) continue;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            current_ = conn.get();
        }
        if (hello.kind == secure::Kind::Pair) {
            pair(*conn, hello, me);
        } else {
            crypto::Key key{};
            bool ok = controller_->pairingKey(hello.client.id, key);
            if (!ok) {
                secure::refuse(*conn, me, secure::Status::NotPaired, tr("this Switch is not paired with this PC"));
            } else {
                ok = secure::acceptSession(*conn, hello, me, key, err);
                if (!ok) controller_->logAsync(trf("Remote control refused ({0}): {1}", conn->peerAddress(), err));
            }
            crypto::wipe(key.data(), key.size());
            if (ok) next = serve(*conn, hello, nextHello);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            current_ = nullptr;
        }
    }
}

void ControlServer::pair(net::TcpStream& conn, const secure::ClientHello& hello, const secure::Identity& me) {
    std::string refusal;
    auto request = controller_->requestPairing(hello.client.id, hello.client.name, conn.peerAddress(), &refusal);
    if (!request) {
        secure::refuse(conn, me, secure::Status::Refused, refusal);
        return;
    }
    secure::Pairing pairing;
    std::string err, why;
    bool ok = false;
    if (!pairing.startServer(conn, hello, me, request->code, request->triesLeft.load(), err)) {
        controller_->finishPairing(request, false, {}, err);
        return;
    }
    // Le code est affiché sur le PC ; on attend que l'utilisateur le tape sur la Switch.
    for (;;) {
        if (stop_) {
            why = tr("MistyFile is closing");
            pairing.fail(conn, tr("MistyFile was closed on the PC."));
            break;
        }
        if (request->decision.load() == 0) {
            why = tr("refused on the PC");
            pairing.fail(conn, tr("Pairing refused on the PC."));
            break;
        }
        if (std::chrono::steady_clock::now() >= request->expires) {
            why = tr("code expired");
            pairing.fail(conn, tr("The code has expired. Connect again to get a new one."));
            break;
        }
        const int r = pairing.pollServer(conn, 200, err);
        if (r == 0) continue;
        if (r < 0) {
            why = err;
            break;
        }
        if (r == 1) {
            ok = true;
            break;
        }
        long long lockedFor = 0;
        const int left = controller_->pairingCodeWrong(request, &lockedFor);
        if (left <= 0) {
            why = tr("three wrong codes");
            pairing.fail(conn, trf("Three wrong codes. Wait {0} s, then connect again to get a new code on the PC.",
                                   lockedFor));
            break;
        }
        if (!pairing.retry(conn, left, err)) {
            why = err;
            break;
        }
    }
    // La clé est enregistrée avant de prévenir la Switch, qui va aussitôt se connecter.
    controller_->finishPairing(request, ok, pairing.key(), why);
    if (ok) pairing.confirm(conn);
}

std::unique_ptr<net::TcpStream> ControlServer::serve(net::TcpStream& conn, const secure::ClientHello& client,
                                                     secure::ClientHello& nextHello) {
    const std::string& switchId = client.client.id;
    int idle = 0;
    while (!stop_) {
        if (!conn.waitReadable(200)) {
            // Déconnectée depuis les paramètres du PC : on coupe.
            crypto::Key key{};
            const bool paired = ++idle % 5 != 0 || controller_->pairingKey(switchId, key);
            crypto::wipe(key.data(), key.size());
            if (!paired) return nullptr;
            // Une nouvelle connexion en attente ?
            std::string err;
            auto other = server_.accept(err, 0);
            if (!other) continue;
            const secure::Identity me = controller_->identity();
            secure::ClientHello hello;
            if (!secure::readClientHello(*other, me, hello, err)) continue;
            if (hello.client.id == switchId) {
                // La même Switch revient (sortie de veille...) : l'ancienne liaison est morte.
                nextHello = hello;
                return other;
            }
            secure::refuse(*other, me, secure::Status::Refused,
                           trf("The PC is already in use by \"{0}\". Close MistyFile on that Switch, then try again.",
                               client.client.name));
            continue;
        }
        proto::Request req;
        if (!proto::recvRequest(conn, req)) return nullptr;  // la Switch a fermé
        if (!handle(conn, req)) return nullptr;
    }
    return nullptr;
}

bool ControlServer::handle(net::TcpStream& conn, const proto::Request& req) {
    Controller& c = *controller_;
    const auto& a = req.args;
    auto reply = [&](const Response& r) { return proto::sendResponse(conn, r); };
    // Exécute fn sur le thread de l'interface ; fn remplit *out.
    auto run = [&](std::function<void(Response&)> fn) {
        auto out = std::make_shared<Response>(Response::success());
        if (!c.invoke([out, fn] { fn(*out); }, kInvokeTimeoutMs)) return reply(busyReply());
        return reply(*out);
    };

    switch (req.op) {
        case Op::Ping:
            return reply(Response::success());

        case Op::CtlState: {
            const uint64_t known = a.empty() ? 0 : std::strtoull(a[0].c_str(), nullptr, 10);
            uint64_t revision = 0;
            const auto rows = c.publishedState(revision);
            if (!rows) return reply(busyReply());
            Response r = Response::success();
            if (known != 0 && known == revision) r.message = "same";
            else r.rows = *rows;
            return reply(r);
        }

        case Op::CtlSync: {
            model::SyncMode mode;
            if (a.size() != 2 || !model::parseMode(a[1], mode)) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0];
            return run([&c, id, mode](Response&) { c.sync(id, mode); });
        }

        case Op::CtlSyncAll: {
            model::SyncMode mode;
            if (a.size() != 1 || !model::parseMode(a[0], mode)) return reply(Response::failure(tr("Invalid request")));
            return run([&c, mode](Response&) { c.syncAll(mode); });
        }

        case Op::CtlCheck: {
            if (a.size() != 1) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0];
            return run([&c, id](Response&) { c.check(id); });
        }

        case Op::CtlCheckAll:
            return run([&c](Response&) { c.checkAll(); });

        case Op::CtlAddGame: {
            model::NewGame game;
            if (!model::fromArgs(a, game)) return reply(Response::failure(tr("Invalid request")));
            if (!game.pcDir.empty() && !isLocalPcPath(game.pcDir)) return reply(notLocal());
            return run([&c, game](Response& r) {
                std::string err;
                const std::string id = c.addGame(game, err);
                if (id.empty()) r = Response::failure(err, proto::Status::Refused);
                else r.message = id;
            });
        }

        case Op::CtlUpdateGame: {
            if (a.size() < 3) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0];
            const std::string key = a[1];
            const std::vector<std::string> values(a.begin() + 2, a.end());
            if (key == "pc" && values.size() == 1 && !values[0].empty() && !isLocalPcPath(values[0])) {
                return reply(notLocal());
            }
            return run([&c, id, key, values](Response& r) {
                std::string err;
                if (!c.updateGame(id, key, values, err)) r = Response::failure(err, proto::Status::Refused);
            });
        }

        case Op::CtlRemoveGame: {
            if (a.size() != 1) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0];
            return run([&c, id](Response&) { c.removeGame(id); });
        }

        case Op::CtlListPcDir: {
            if (a.empty() || a.size() > 2) return reply(Response::failure(tr("Invalid request")));
            if (!a[0].empty() && !isLocalPcPath(a[0])) return reply(notLocal());
            Response r = Response::success();
            std::string err;
            const PcFiles files = a.size() < 2 ? PcFiles::None : a[1] == "images" ? PcFiles::Images : a[1] == "saves" ? PcFiles::Saves : PcFiles::None;
            if (!Controller::listPcRows(a[0], files, r.rows, err)) r = Response::failure(err, proto::Status::Refused);
            return reply(r);
        }

        case Op::CtlGetIcon: {
            if (a.size() != 1) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0];
            auto image = std::make_shared<ui::IconImage>();
            auto found = std::make_shared<bool>(false);
            if (!c.invoke(
                    [&c, id, image, found] {
                        if (const ui::IconImage* icon = c.icon(id)) {
                            *image = *icon;
                            *found = true;
                        }
                    },
                    kInvokeTimeoutMs)) {
                return reply(busyReply());
            }
            if (!*found) return reply(Response::failure(tr("No icon"), proto::Status::Refused));
            Response r = Response::success();
            r.rows.push_back({std::to_string(image->width), std::to_string(image->height),
                              std::to_string(image->version)});
            return reply(r) &&
                   proto::sendBlob(conn, std::string(reinterpret_cast<const char*>(image->rgba.data()), image->rgba.size()));
        }

        case Op::CtlSetIcon: {
            if (a.size() != 3) return reply(Response::failure(tr("Invalid request")));
            const std::string id = a[0], source = a[1], value = a[2];
            if (source == "file" && !isLocalPcPath(value)) return reply(notLocal());
            return run([&c, id, source, value](Response&) { c.setIcon(id, source, value); });
        }

        case Op::CtlSetSettings: {
            model::Settings s;
            if (!model::fromRow(a, s)) return reply(Response::failure(tr("Invalid request")));
            return run([&c, s](Response& r) {
                std::string err;
                if (!c.setSettings(s, err)) r = Response::failure(err, proto::Status::Refused);
            });
        }

        default:
            return reply(Response::failure(tr("Unknown request")));
    }
}

}  // namespace sb::pc
