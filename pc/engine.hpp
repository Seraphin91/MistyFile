#pragma once

// Moteur réseau de l'app PC.
//  - Un thread attend la Switch (TCP) puis exécute, un par un, les travaux
//    demandés par l'interface (vérifier, envoyer, récupérer...).
//  - Un thread répond aux recherches de la Switch sur le réseau local (UDP).
// Rien ne tourne quand l'app est fermée.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net.hpp"
#include "protocol.hpp"
#include "secure.hpp"
#include "tree.hpp"

namespace sb::pc {

class Engine;
using UiTask = std::function<void()>;

// Ce qu'un travail peut faire, sur le thread réseau.
class JobContext {
public:
    bool connected() const { return conn_ != nullptr; }
    net::TcpStream* stream() { return conn_; }

    // Envoie une requête et lit la réponse. false si la Switch n'est pas là ou si la
    // connexion est perdue (err rempli). Une réponse "refusée" renvoie true : voir out.
    bool call(proto::Op op, const std::vector<std::string>& args, proto::Response& out, std::string& err);
    // Pareil, pour une réponse suivie d'un bloc d'octets (image). blob est vide si la réponse est un refus.
    bool callBlob(proto::Op op, const std::vector<std::string>& args, proto::Response& out, std::string& blob,
                  std::string& err);

    // La connexion n'est plus utilisable (le moteur la fermera après le travail).
    void markLost() { lost_ = true; }
    bool lost() const { return lost_; }

    Progress progress(const std::string& label);
    void ui(UiTask task);  // exécuté plus tard sur le thread de l'interface
    void log(const std::string& text);

private:
    friend class Engine;
    JobContext(Engine& engine, net::TcpStream* conn) : engine_(engine), conn_(conn) {}

    Engine& engine_;
    net::TcpStream* conn_;
    bool lost_ = false;
};

using Job = std::function<void(JobContext&)>;

struct EngineStatus {
    bool listening = false;
    bool connected = false;
    std::string peerName;
    std::string peerIp;
    std::string peerId;
    uint64_t connectionId = 0;  // augmente à chaque nouvelle connexion
    bool busy = false;
    std::string activity;
    uint64_t done = 0;
    uint64_t total = 0;
    size_t queued = 0;
};

// Qui a le droit de se connecter (voir secure.hpp).
struct EngineSecurity {
    std::string pcId;
    std::function<bool(const std::string& switchId, crypto::Key& key)> keyFor;
    std::function<void(const std::string& switchId, const std::string& name)> seen;  // connexion acceptée
};

class Engine {
public:
    Engine() = default;
    ~Engine() { stop(); }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // bindIp : "0.0.0.0" (réseau local) ou "127.0.0.1" (tests sur ce PC).
    bool start(const std::string& bindIp, const proto::Ports& ports, const std::string& pcName, std::string& err);
    void stop();

    // Avant start() : sans clé d'association, aucune Switch n'est acceptée.
    void setSecurity(EngineSecurity security) { security_ = std::move(security); }
    void setConsoleName(const char* name) { consoleName_ = name; }  // dans les textes de ses threads (littéral)
    void setPcName(const std::string& name);
    std::string pcName() const;  // n'importe quel thread
    void post(const std::string& label, Job job);
    void cancelQueued();
    // Coupe la connexion de cette Switch (après le transfert en cours). N'importe quel thread.
    void kick(const std::string& switchId);

    EngineStatus status() const;

    // À appeler à chaque image, sur le thread de l'interface.
    void runUiTasks();
    std::vector<std::string> takeLog();

    void log(const std::string& text);

private:
    friend class JobContext;
    struct Item {
        std::string label;
        Job job;
    };

    void networkLoop();
    void acceptOne();
    void dropConnection(const std::string& why);
    void setProgress(const std::string& label, uint64_t done, uint64_t total);

    std::string bindIp_;
    proto::Ports ports_;
    const char* consoleName_ = nullptr;
    net::TcpServer server_;
    std::unique_ptr<net::TcpStream> conn_;  // modifié seulement par le thread réseau, sous mutex_

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Item> queue_;
    std::vector<UiTask> uiTasks_;
    std::vector<std::string> log_;
    EngineStatus status_;
    std::string pcName_;
    EngineSecurity security_;
    std::string lastRefusal_;
    std::string kickId_;  // sous mutex_

    std::atomic<bool> stop_{false};
    std::thread network_;
    std::thread discovery_;
};

}  // namespace sb::pc
